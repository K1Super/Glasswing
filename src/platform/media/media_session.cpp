#include "platform/media/media_session.h"

#include "base/messages.h"
#include "platform/media/async_wait.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/imaging/image_decode.h"
#include "base/log.h"
#include "base/win_util.h"

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gw {
namespace {

using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionManager;
using winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionPlaybackStatus;

constexpr uint64_t kPollIntervalMs = 900;
// 命令下发后的一小段窗口内不再排队轮询查询，保证命令始终最先执行
constexpr uint64_t kCommandGuardMs = 700;
constexpr uint64_t kRetryIntervalMs = 30000;
// 会话管理器请求超时后的短退避：避免每轮 900ms 轮询都重新等待 3 秒
constexpr uint64_t kManagerRetryIntervalMs = 5000;
constexpr int kArtworkMaxDimension = 320;

enum class CommandKind { Toggle, Next, Previous, Seek };

struct Shared {
    std::mutex mutex;
    // 后台只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    bool alive{true};
    std::shared_ptr<const MediaSnapshot> current;
    uint64_t revision{0};
};

struct Worker {
    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    bool winrt_ready{false};
    bool failure_logged{false};
    uint64_t retry_at{0};
    std::wstring artwork_signature;
    // 封面缓存所属会话：跨会话即使标题与歌手相同也必须重新取图
    std::wstring artwork_session;
    ImageRef artwork;
    // 封面加载失败后的重试时刻：签名相同也允许到期重试一次
    uint64_t artwork_retry_at{0};
};

bool EnsureWinrt(Worker& worker) {
    if (worker.winrt_ready) {
        return true;
    }
    try {
        // AsyncJob 线程已初始化 MTA；重复初始化返回 S_FALSE 并被 WinRT 视为成功。
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        worker.winrt_ready = true;
        return true;
    } catch (...) {
        return false;
    }
}

GlobalSystemMediaTransportControlsSession PickSession(Worker& worker) {
    if (!worker.manager) {
        auto request = GlobalSystemMediaTransportControlsSessionManager::RequestAsync();
        GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
        // 会话管理器请求同样受预算约束：服务繁忙时不得拖住媒体工作线程
        if (!media::AwaitWithBudget(request, &manager)) {
            // 超时后短退避：后续轮询先跳过，避免每 900ms 都重新等待 3 秒
            worker.retry_at = GetTickCount64() + kManagerRetryIntervalMs;
            return nullptr;
        }
        worker.manager = manager;
    }
    if (!worker.manager) {
        return nullptr;
    }
    GlobalSystemMediaTransportControlsSession first{nullptr};
    for (const auto& candidate : worker.manager.GetSessions()) {
        if (!first) {
            first = candidate;
        }
        try {
            const auto info = candidate.GetPlaybackInfo();
            if (info && info.PlaybackStatus() ==
                            GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing) {
                return candidate;
            }
        } catch (...) {
            // 单个会话失效不影响其余候选
        }
    }
    return first;
}

std::wstring HStringToWide(const winrt::hstring& value) {
    return std::wstring(value.c_str(), value.size());
}

// 传输态读取：只解析播放状态、可用控制与时间轴，不触碰元数据与封面。
// 命令之后先发布这一份，按钮与播放态在下一次轮询之前就能回正。
void ReadTransportState(
    const winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSession& session,
    MediaSnapshot& snapshot) {
    try {
        const auto info = session.GetPlaybackInfo();
        if (info) {
            snapshot.playing =
                info.PlaybackStatus() ==
                GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing;
            const auto controls = info.Controls();
            if (controls) {
                snapshot.can_toggle = controls.IsPlayPauseToggleEnabled();
                snapshot.can_previous = controls.IsPreviousEnabled();
                snapshot.can_next = controls.IsNextEnabled();
                snapshot.can_seek = controls.IsPlaybackPositionEnabled();
            }
            if (const auto rate = info.PlaybackRate(); rate && rate.Value() > 0.0) {
                snapshot.playback_rate = rate.Value();
            }
        }
    } catch (...) {
        // 播放信息短暂不可用：保留上一次解析出的控制状态
    }
    try {
        const auto timeline = session.GetTimelineProperties();
        if (timeline) {
            const auto start = timeline.StartTime();
            const auto end = timeline.EndTime();
            const auto position = timeline.Position();
            const auto updated = timeline.LastUpdatedTime();
            const auto duration =
                std::chrono::duration_cast<std::chrono::microseconds>(end - start).count();
            // duration 是 EndTime-StartTime 的相对时长，position 必须同基准换算，
            // 否则 StartTime 非零的会话进度会整体偏移
            double seconds =
                static_cast<double>(
                    std::chrono::duration_cast<std::chrono::microseconds>(position - start)
                        .count()) /
                1000000.0;
            snapshot.duration_seconds = static_cast<double>(duration) / 1000000.0;
            if (snapshot.playing) {
                const auto elapsed = winrt::clock::now() - updated;
                const double elapsed_seconds =
                    std::chrono::duration_cast<std::chrono::microseconds>(elapsed).count() /
                    1000000.0;
                seconds += elapsed_seconds * snapshot.playback_rate;
            }
            snapshot.position_seconds =
                std::clamp(seconds, 0.0, std::max(0.0, snapshot.duration_seconds));
        }
    } catch (...) {
        // 时间轴不可用：进度条保持上一次位置，不影响播放控制
    }
}

// 轻量快照：传输态立即返回，元数据与封面沿用上一次的解析结果，
// 避免命令后的第一帧被属性读取与封面解码拖慢。
MediaSnapshot QueryTransport(Worker& worker, const MediaSnapshot* previous) {
    MediaSnapshot snapshot;
    if (previous != nullptr) {
        snapshot.title = previous->title;
        snapshot.artist = previous->artist;
        snapshot.source_app = previous->source_app;
        snapshot.artwork = previous->artwork;
        snapshot.playback_rate = previous->playback_rate;
    }
    try {
        const auto session = PickSession(worker);
        if (!session) {
            return snapshot;
        }
        snapshot.available = true;
        snapshot.source_app = HStringToWide(session.SourceAppUserModelId());
        ReadTransportState(session, snapshot);
        snapshot.captured_ms = GetTickCount64();
        if (snapshot.title.empty()) {
            snapshot.title = L"未知曲目";
        }
        return snapshot;
    } catch (...) {
        return MediaSnapshot{};
    }
}

ImageRef LoadArtwork(
    const winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionMediaProperties&
        properties) {
    try {
        const auto reference = properties.Thumbnail();
        if (!reference) {
            return nullptr;
        }
        auto open = reference.OpenReadAsync();
        winrt::Windows::Storage::Streams::IRandomAccessStreamWithContentType stream{nullptr};
        if (!media::AwaitWithBudget(open, &stream) || !stream) {
            return nullptr;
        }
        const uint64_t size = stream.Size();
        if (size == 0 || size > 64ull * 1024ull * 1024ull) {
            return nullptr;
        }
        winrt::Windows::Storage::Streams::DataReader reader(stream);
        auto load = reader.LoadAsync(static_cast<uint32_t>(size));
        std::uint32_t loaded = 0;
        if (!media::AwaitWithBudget(load, &loaded) || loaded < size) {
            return nullptr;
        }
        const auto buffer = reader.ReadBuffer(static_cast<uint32_t>(size));
        std::vector<std::uint8_t> bytes(buffer.data(), buffer.data() + buffer.Length());
        return image::DecodeBytes(bytes, kArtworkMaxDimension);
    } catch (...) {
        return nullptr;
    }
}

MediaSnapshot QuerySnapshot(Worker& worker) {
    MediaSnapshot snapshot;
    try {
        const auto session = PickSession(worker);
        if (!session) {
            return snapshot;
        }
        snapshot.available = true;
        snapshot.source_app = HStringToWide(session.SourceAppUserModelId());
        ReadTransportState(session, snapshot);
        std::wstring signature;
        try {
            auto request = session.TryGetMediaPropertiesAsync();
            winrt::Windows::Media::Control::
                GlobalSystemMediaTransportControlsSessionMediaProperties properties{nullptr};
            if (media::AwaitWithBudget(request, &properties) && properties) {
                snapshot.title = HStringToWide(properties.Title());
                snapshot.artist = HStringToWide(properties.Artist());
                signature = snapshot.title + L"\x1f" + snapshot.artist;
                const bool signature_changed = signature != worker.artwork_signature;
                const bool session_changed = snapshot.source_app != worker.artwork_session;
                const bool retry_due =
                    worker.artwork == nullptr && GetTickCount64() >= worker.artwork_retry_at;
                if (signature_changed || session_changed || retry_due) {
                    worker.artwork_signature = signature;
                    worker.artwork_session = snapshot.source_app;
                    worker.artwork = LoadArtwork(properties);
                    // 失败后进入冷却重试窗口，避免同一曲目永久缺失封面或每次轮询都重试
                    worker.artwork_retry_at =
                        worker.artwork ? 0 : GetTickCount64() + 5000;
                }
                snapshot.artwork = worker.artwork;
            }
        } catch (...) {
            // 元数据读取失败不丢弃已取得的会话状态
        }
        if (snapshot.title.empty()) {
            snapshot.title = L"未知曲目";
        }
        snapshot.captured_ms = GetTickCount64();
        return snapshot;
    } catch (const winrt::hresult_error& error) {
        worker.manager = nullptr;
        worker.retry_at = GetTickCount64() + kRetryIntervalMs;
        if (!worker.failure_logged) {
            worker.failure_logged = true;
            Log::Warn("媒体会话查询失败: " +
                      WideToUtf8(std::wstring(error.message().c_str())));
        }
        return MediaSnapshot{};
    } catch (...) {
        worker.manager = nullptr;
        worker.retry_at = GetTickCount64() + kRetryIntervalMs;
        if (!worker.failure_logged) {
            worker.failure_logged = true;
            Log::Warn("媒体会话查询出现未知异常");
        }
        return MediaSnapshot{};
    }
}

bool SameContent(const MediaSnapshot& left, const MediaSnapshot& right) {
    if (left.available != right.available || left.playing != right.playing ||
        left.can_previous != right.can_previous || left.can_toggle != right.can_toggle ||
        left.can_next != right.can_next || left.can_seek != right.can_seek ||
        left.title != right.title || left.artist != right.artist ||
        left.source_app != right.source_app) {
        return false;
    }
    const uint64_t left_art = left.artwork ? left.artwork->id : 0;
    const uint64_t right_art = right.artwork ? right.artwork->id : 0;
    if (left_art != right_art) {
        return false;
    }
    // 变速播放必须重新发布：界面按快照中的速率外推进度，旧速率会持续偏离
    if (std::abs(left.playback_rate - right.playback_rate) > 0.001) {
        return false;
    }
    return std::abs(left.duration_seconds - right.duration_seconds) < 0.5;
}

void Publish(const std::shared_ptr<Shared>& shared,
             const MediaSnapshot& snapshot,
             bool force) {
    std::shared_ptr<NotifyTarget> target;
    {
        std::lock_guard<std::mutex> lock(shared->mutex);
        if (!shared->alive) {
            return;
        }
        const bool changed = shared->current == nullptr || !SameContent(*shared->current, snapshot);
        const bool seeked =
            shared->current != nullptr &&
            std::abs(shared->current->position_seconds - snapshot.position_seconds) > 4.0;
        if (!force && !changed && !seeked) {
            return;
        }
        auto published = std::make_shared<MediaSnapshot>(snapshot);
        shared->current = published;
        ++shared->revision;
        target = shared->target;
    }
    if (target != nullptr) {
        target->Post(msg::kMediaSnapshot, 0, 0, target->generation());
    }
}

std::shared_ptr<const MediaSnapshot> CurrentSnapshot(const std::shared_ptr<Shared>& shared) {
    std::lock_guard<std::mutex> lock(shared->mutex);
    return shared->current;
}

bool RunCommand(Worker& worker, CommandKind kind, double seconds) {
    try {
        const auto session = PickSession(worker);
        if (!session) {
            return false;
        }
        switch (kind) {
            case CommandKind::Toggle: {
                auto operation = session.TryTogglePlayPauseAsync();
                bool acknowledged = false;
                if (!media::AwaitWithBudget(operation, &acknowledged)) {
                    return false;
                }
                break;
            }
            case CommandKind::Next: {
                auto operation = session.TrySkipNextAsync();
                bool acknowledged = false;
                if (!media::AwaitWithBudget(operation, &acknowledged)) {
                    return false;
                }
                break;
            }
            case CommandKind::Previous: {
                auto operation = session.TrySkipPreviousAsync();
                bool acknowledged = false;
                if (!media::AwaitWithBudget(operation, &acknowledged)) {
                    return false;
                }
                break;
            }
            case CommandKind::Seek: {
                const int64_t ticks = static_cast<int64_t>(std::llround(seconds * 10000000.0));
                auto operation = session.TryChangePlaybackPositionAsync(ticks);
                bool acknowledged = false;
                if (!media::AwaitWithBudget(operation, &acknowledged)) {
                    return false;
                }
                break;
            }
        }
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace

struct MediaSession::Impl {
    std::shared_ptr<Shared> shared{std::make_shared<Shared>()};
    std::shared_ptr<Worker> worker{std::make_shared<Worker>()};
    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};
    std::mutex submit_mutex;
    uint64_t last_submit{0};
    uint64_t last_command{0};
    bool stopped{false};
};

MediaSession::MediaSession() : impl_(std::make_unique<Impl>()) {}

MediaSession::~MediaSession() {
    Stop();
}

void MediaSession::Stop() {
    if (!impl_ || impl_->stopped) {
        return;
    }
    RequestStop();
    WaitStopped(2000);
}

void MediaSession::RequestStop() {
    if (!impl_ || impl_->stopped) {
        return;
    }
    impl_->stopped = true;
    {
        std::lock_guard<std::mutex> lock(impl_->shared->mutex);
        impl_->shared->alive = false;
        impl_->shared->target->Revoke();
    }
    if (impl_->job) {
        impl_->job->RequestStop();
    }
}

void MediaSession::WaitStopped(unsigned timeout_ms) {
    if (impl_ && impl_->job) {
        impl_->job->JoinFor(timeout_ms);
    }
}

void MediaSession::SetNotifyWindow(HWND window) {
    if (!impl_) {
        return;
    }
    std::lock_guard<std::mutex> lock(impl_->shared->mutex);
    impl_->shared->target->Bind(window, NotifyTarget::NextGeneration());
}

MediaSnapshotRef MediaSession::Current() {
    if (!impl_) {
        return {};
    }
    std::lock_guard<std::mutex> lock(impl_->shared->mutex);
    MediaSnapshotRef ref;
    ref.snapshot = impl_->shared->current;
    ref.revision = impl_->shared->revision;
    return ref;
}

void MediaSession::Refresh(bool force) {
    if (!impl_ || impl_->stopped) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->submit_mutex);
        const uint64_t now = GetTickCount64();
        if (!force && now - impl_->last_submit < kPollIntervalMs) {
            return;
        }
        // 刚下发过播放命令：轮询让位给命令，避免一次完整查询挤在命令前面
        if (!force && now - impl_->last_command < kCommandGuardMs) {
            return;
        }
        impl_->last_submit = now;
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    impl_->job->SubmitRefresh([shared, worker]() {
        if (GetTickCount64() >= worker->retry_at && EnsureWinrt(*worker)) {
            const MediaSnapshot snapshot = QuerySnapshot(*worker);
            Publish(shared, snapshot, false);
        }
    });
}

bool MediaSession::TogglePlayPause() {
    if (!impl_ || impl_->stopped) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->submit_mutex);
        impl_->last_command = GetTickCount64();
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    return impl_->job->SubmitCommand([shared, worker]() {
        if (!EnsureWinrt(*worker)) {
            return;
        }
        if (RunCommand(*worker, CommandKind::Toggle, 0.0)) {
            // 先发布传输态快照：按钮与播放状态立即回正，
            // 元数据与封面随后补齐，第一帧反馈不再等待属性读取。
            const auto previous = CurrentSnapshot(shared);
            Publish(shared, QueryTransport(*worker, previous.get()), true);
            Publish(shared, QuerySnapshot(*worker), true);
        }
    });
}

bool MediaSession::SkipNext() {
    if (!impl_ || impl_->stopped) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->submit_mutex);
        impl_->last_command = GetTickCount64();
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    return impl_->job->SubmitCommand([shared, worker]() {
        if (!EnsureWinrt(*worker)) {
            return;
        }
        if (RunCommand(*worker, CommandKind::Next, 0.0)) {
            const auto previous = CurrentSnapshot(shared);
            Publish(shared, QueryTransport(*worker, previous.get()), true);
            Publish(shared, QuerySnapshot(*worker), true);
        }
    });
}

bool MediaSession::SkipPrevious() {
    if (!impl_ || impl_->stopped) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->submit_mutex);
        impl_->last_command = GetTickCount64();
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    return impl_->job->SubmitCommand([shared, worker]() {
        if (!EnsureWinrt(*worker)) {
            return;
        }
        if (RunCommand(*worker, CommandKind::Previous, 0.0)) {
            const auto previous = CurrentSnapshot(shared);
            Publish(shared, QueryTransport(*worker, previous.get()), true);
            Publish(shared, QuerySnapshot(*worker), true);
        }
    });
}

bool MediaSession::Seek(double seconds) {
    if (!impl_ || impl_->stopped) {
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(impl_->submit_mutex);
        impl_->last_command = GetTickCount64();
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    return impl_->job->SubmitCommand([shared, worker, seconds]() {
        if (!EnsureWinrt(*worker)) {
            return;
        }
        if (RunCommand(*worker, CommandKind::Seek, seconds)) {
            const auto previous = CurrentSnapshot(shared);
            Publish(shared, QueryTransport(*worker, previous.get()), true);
            Publish(shared, QuerySnapshot(*worker), true);
        }
    });
}

}  // namespace gw
