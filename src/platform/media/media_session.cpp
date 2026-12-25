#include "platform/media/media_session.h"

#include "base/messages.h"
#include "platform/media/async_wait.h"
#include "platform/media/media_snapshot_policy.h"
#include "platform/media/media_subscription_policy.h"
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
#include <atomic>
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

// 媒体状态没有周期刷新：所有采集都由系统会话事件、播放命令或显示边沿触发。
// 下面三个延迟只服务失败恢复，由工作线程声明、界面线程布防一次性定时器；
// 每类失败都带重试预算，用尽后等下一次事件，绝不退化成周期采集。
constexpr uint64_t kAttachRetryDelayMs = 2000;
constexpr uint64_t kAttachRetryMaxDelayMs = 30000;
constexpr uint64_t kArtworkRetryDelayMs = 5000;
constexpr uint64_t kMetadataRetryDelayMs = 2000;
constexpr uint32_t kMaxDegradedRetries = 3;
// 订阅失败后的重试冷却：到期后只补挂缺失事件，避免故障期反复注册
constexpr uint64_t kSubscriptionRetryCooldownMs = 15000;
// 元数据与封面各自持有独立预算：封面不得把首帧发布拖到同一个截止时刻
constexpr uint32_t kMetadataBudgetMs = 1200;
constexpr uint32_t kArtworkBudgetMs = 800;
constexpr int kArtworkMaxDimension = 320;

enum class CommandKind { Toggle, Next, Previous, Seek };

struct Shared {
    std::mutex mutex;
    // 后台只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    bool alive{true};
    std::shared_ptr<const MediaSnapshot> current;
    uint64_t revision{0};
    // 有待执行的完整刷新：刷新槽只保留最新一次提交，
    // 该意图位保证被传输态刷新覆盖时仍按完整采集处理
    std::atomic<bool> full_refresh_pending{false};
};

struct Worker {
    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    bool winrt_ready{false};
    bool failure_logged{false};
    // 会话管理器请求连续失败次数：自愈延迟按次数递增，成功后归零
    uint32_t attach_failures{0};
    std::wstring artwork_signature;
    // 封面缓存所属会话：跨会话即使标题与歌手相同也必须重新取图
    std::wstring artwork_session;
    ImageRef artwork;
    // 封面加载失败后的重试时刻：签名相同也允许到期重试，但重试次数有上限
    uint64_t artwork_retry_at{0};
    // 封面与元数据的失败预算：曲目身份变化时清零，用尽后只等下一次事件
    uint32_t artwork_attempts{0};
    uint32_t metadata_attempts{0};
    // 会话事件订阅：管理器与当前会话各自记录已挂载的处理器，
    // 重试时只补挂缺失项，绝不在事件源上重复注册
    bool manager_sessions_bound{false};
    bool manager_current_bound{false};
    winrt::event_token manager_sessions_token{};
    winrt::event_token manager_current_token{};
    GlobalSystemMediaTransportControlsSession subscribed_session{nullptr};
    bool session_playback_bound{false};
    bool session_properties_bound{false};
    bool session_timeline_bound{false};
    winrt::event_token session_playback_token{};
    winrt::event_token session_properties_token{};
    winrt::event_token session_timeline_token{};
    // 订阅失败后的重试冷却：到期前不尝试注册，到期后补挂缺失项
    uint64_t subscription_retry_at{0};
    bool subscription_failure_logged{false};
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
            return nullptr;
        }
        worker.manager = manager;
        worker.attach_failures = 0;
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

// 事件回调来自 WinRT 线程池：只经通知目标投递固定信号，
// 目标撤销后投递全部失败，不触碰队列、宿主与已销毁对象。
void PostMediaEvent(const std::shared_ptr<NotifyTarget>& target, MediaEventKind kind) {
    if (target == nullptr) {
        return;
    }
    const WPARAM wparam = kind == MediaEventKind::Transport
                              ? static_cast<WPARAM>(kMediaEventWparamTransport)
                              : static_cast<WPARAM>(0);
    target->Post(msg::kMediaEvent, wparam, 0, target->generation());
}

// 失败自愈：工作线程只声明“需要再查一次”与建议延迟，界面线程据此布防一次性定时器。
// 稳态成功路径不提出请求，因此媒体状态不存在周期刷新。
void PostRequery(const std::shared_ptr<NotifyTarget>& target, uint64_t delay_ms) {
    if (target == nullptr) {
        return;
    }
    target->Post(msg::kMediaRecover, static_cast<WPARAM>(delay_ms), 0, target->generation());
}

void ReleaseSessionSubscription(Worker& worker) {
    if (worker.subscribed_session) {
        try {
            if (worker.session_playback_bound) {
                worker.subscribed_session.PlaybackInfoChanged(worker.session_playback_token);
            }
            if (worker.session_properties_bound) {
                worker.subscribed_session.MediaPropertiesChanged(worker.session_properties_token);
            }
            if (worker.session_timeline_bound) {
                worker.subscribed_session.TimelinePropertiesChanged(worker.session_timeline_token);
            }
        } catch (...) {
            // 会话已失效：令牌随对象销毁自然失效
        }
    }
    worker.subscribed_session = nullptr;
    worker.session_playback_bound = false;
    worker.session_properties_bound = false;
    worker.session_timeline_bound = false;
    worker.session_playback_token = {};
    worker.session_properties_token = {};
    worker.session_timeline_token = {};
}

void ReleaseSubscriptions(Worker& worker) {
    ReleaseSessionSubscription(worker);
    if (worker.manager) {
        try {
            if (worker.manager_sessions_bound) {
                worker.manager.SessionsChanged(worker.manager_sessions_token);
            }
            if (worker.manager_current_bound) {
                worker.manager.CurrentSessionChanged(worker.manager_current_token);
            }
        } catch (...) {
            // 管理器已失效：令牌随对象销毁自然失效
        }
    }
    worker.manager_sessions_bound = false;
    worker.manager_current_bound = false;
    worker.manager_sessions_token = {};
    worker.manager_current_token = {};
}

// 订阅失败按冷却重试：故障期间不反复注册，服务恢复后最迟在冷却到期时自动恢复事件驱动。
void NoteSubscriptionFailure(Worker& worker, uint64_t now) {
    worker.subscription_retry_at = now + kSubscriptionRetryCooldownMs;
    if (worker.subscription_failure_logged) {
        return;
    }
    worker.subscription_failure_logged = true;
    Log::Warn("媒体会话事件订阅失败，按冷却重试");
}

// 管理器级事件订阅：会话出现与当前会话变化。
// 与“此刻是否已有会话”无关：管理器一旦可用就必须挂载，
// 否则冷启动时首个会话只能等轮询发现，事件驱动对最常见场景失效。
void EnsureManagerSubscriptions(Worker& worker,
                                const std::shared_ptr<NotifyTarget>& target) {
    if (!worker.manager ||
        (worker.manager_sessions_bound && worker.manager_current_bound)) {
        return;
    }
    const uint64_t now = GetTickCount64();
    // 冷却期内不尝试注册：故障服务上反复挂载会堆叠处理器；
    // 冷却到期后只补挂缺失项，已挂载的事件不受影响。
    if (!SubscriptionRetryDue(now, worker.subscription_retry_at)) {
        return;
    }
    try {
        if (!worker.manager_sessions_bound) {
            worker.manager_sessions_token = worker.manager.SessionsChanged(
                [target](auto const&, auto const&) {
                    PostMediaEvent(target, MediaEventKind::Full);
                });
            worker.manager_sessions_bound = true;
        }
        if (!worker.manager_current_bound) {
            worker.manager_current_token = worker.manager.CurrentSessionChanged(
                [target](auto const&, auto const&) {
                    PostMediaEvent(target, MediaEventKind::Full);
                });
            worker.manager_current_bound = true;
        }
    } catch (...) {
        NoteSubscriptionFailure(worker, now);
    }
}

// 会话级事件订阅：播放态、媒体属性与时间轴。会话身份变化时先退订旧会话再挂新会话。
// 时间轴只承载换位/拖动这类低频变化，因此可以进入订阅面替代周期刷新；
// 进度本身仍由本地外推，不订阅任何周期进度通知。
void EnsureSessionSubscriptions(Worker& worker,
                                const GlobalSystemMediaTransportControlsSession& session,
                                const std::shared_ptr<NotifyTarget>& target) {
    if (!session || worker.subscribed_session == session) {
        return;
    }
    const uint64_t now = GetTickCount64();
    if (!SubscriptionRetryDue(now, worker.subscription_retry_at)) {
        return;
    }
    ReleaseSessionSubscription(worker);
    // 先登记会话再挂事件：部分失败时释放路径能依据会话对象移除已挂载的处理器
    worker.subscribed_session = session;
    try {
        worker.session_playback_token = session.PlaybackInfoChanged(
            [target](auto const&, auto const&) { PostMediaEvent(target, MediaEventKind::Full); });
        worker.session_playback_bound = true;
        worker.session_properties_token = session.MediaPropertiesChanged(
            [target](auto const&, auto const&) { PostMediaEvent(target, MediaEventKind::Full); });
        worker.session_properties_bound = true;
        // 时间轴变化承担外部 seek 的对齐：只回读传输态，不重读元数据与封面
        worker.session_timeline_token = session.TimelinePropertiesChanged(
            [target](auto const&, auto const&) {
                PostMediaEvent(target, MediaEventKind::Transport);
            });
        worker.session_timeline_bound = true;
    } catch (...) {
        ReleaseSessionSubscription(worker);
        NoteSubscriptionFailure(worker, now);
    }
}

// 传输态读取：只解析播放状态、可用控制与时间轴，不触碰元数据与封面。
// 播放命令之后先发布这一份，按钮与播放态不必等元数据回读就能回正。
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

// 封面加载：打开、读取与解码共享同一截止时刻，慢流不会按操作次数叠加超时。
ImageRef LoadArtwork(
    const winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionMediaProperties&
        properties) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(kArtworkBudgetMs);
    const auto remaining = [deadline]() {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        return left > std::chrono::milliseconds(0) ? left : std::chrono::milliseconds(0);
    };
    try {
        const auto reference = properties.Thumbnail();
        if (!reference) {
            return nullptr;
        }
        auto open = reference.OpenReadAsync();
        winrt::Windows::Storage::Streams::IRandomAccessStreamWithContentType stream{nullptr};
        if (!media::AwaitWithBudgetFor(open, remaining(),
                                       std::chrono::milliseconds(media::kAsyncSliceMs), &stream) ||
            !stream) {
            return nullptr;
        }
        const uint64_t size = stream.Size();
        if (size == 0 || size > 64ull * 1024ull * 1024ull) {
            return nullptr;
        }
        winrt::Windows::Storage::Streams::DataReader reader(stream);
        auto load = reader.LoadAsync(static_cast<uint32_t>(size));
        std::uint32_t loaded = 0;
        if (!media::AwaitWithBudgetFor(load, remaining(),
                                       std::chrono::milliseconds(media::kAsyncSliceMs), &loaded) ||
            loaded < size) {
            return nullptr;
        }
        const auto buffer = reader.ReadBuffer(static_cast<uint32_t>(size));
        std::vector<std::uint8_t> bytes(buffer.data(), buffer.data() + buffer.Length());
        return image::DecodeBytes(bytes, kArtworkMaxDimension);
    } catch (...) {
        return nullptr;
    }
}

// 元数据失败时要回读上一份在场快照，定义在采集核心之后
std::shared_ptr<const MediaSnapshot> CurrentSnapshot(const std::shared_ptr<Shared>& shared);

// 采集核心：会话、传输态与元数据（独立预算），封面留给后续段。
// 会话或曲目签名变化时旧封面不再进入缓存；元数据首帧仍沿用旧封面，
// 封面槽宽度保持不变，等封面段原地替换，避免换曲时先收起再展开。
struct Collection {
    MediaSnapshot snapshot;
    bool has_session{false};
    bool artwork_dirty{false};
    // 身份变化时被收回的旧封面：只服务元数据首帧，不回到缓存
    ImageRef held_artwork;
    GlobalSystemMediaTransportControlsSession session{nullptr};
    winrt::Windows::Media::Control::GlobalSystemMediaTransportControlsSessionMediaProperties
        properties{nullptr};
};

Collection Collect(const std::shared_ptr<Shared>& shared,
                   Worker& worker,
                   const std::shared_ptr<NotifyTarget>& target) {
    Collection result;
    try {
        const auto session = PickSession(worker);
        // 管理器级订阅先于会话判定：会话列表为空时也要挂上“会话出现”事件，
        // 首个播放器启动才能走事件驱动而不是等周期刷新
        if (worker.manager == nullptr) {
            // 没有事件源：按失败次数递增延迟自愈，成功后不再提出请求
            ++worker.attach_failures;
            const uint32_t shift = std::min<uint32_t>(worker.attach_failures - 1, 4);
            PostRequery(target, std::min<uint64_t>(kAttachRetryDelayMs << shift,
                                                   kAttachRetryMaxDelayMs));
            return result;
        }
        EnsureManagerSubscriptions(worker, target);
        if (!worker.manager_sessions_bound || !worker.manager_current_bound) {
            // 订阅未挂全：事件不会到来，按冷却再查一次
            PostRequery(target, kSubscriptionRetryCooldownMs);
        }
        if (!session) {
            return result;
        }
        EnsureSessionSubscriptions(worker, session, target);
        if (!worker.session_playback_bound || !worker.session_properties_bound ||
            !worker.session_timeline_bound) {
            // 会话级事件没挂全：同样不会有事件到来，按冷却再查一次
            PostRequery(target, kSubscriptionRetryCooldownMs);
        }
        result.has_session = true;
        result.session = session;
        result.snapshot.available = true;
        result.snapshot.source_app = HStringToWide(session.SourceAppUserModelId());
        ReadTransportState(session, result.snapshot);
        try {
            auto request = session.TryGetMediaPropertiesAsync();
            winrt::Windows::Media::Control::
                GlobalSystemMediaTransportControlsSessionMediaProperties properties{nullptr};
            if (media::AwaitWithBudgetFor(request, std::chrono::milliseconds(kMetadataBudgetMs),
                                          std::chrono::milliseconds(media::kAsyncSliceMs),
                                          &properties) &&
                properties) {
                result.properties = properties;
                worker.metadata_attempts = 0;
                result.snapshot.title = HStringToWide(properties.Title());
                result.snapshot.artist = HStringToWide(properties.Artist());
                const std::wstring signature =
                    result.snapshot.title + L"\x1f" + result.snapshot.artist;
                const bool signature_changed = signature != worker.artwork_signature;
                const bool session_changed = result.snapshot.source_app != worker.artwork_session;
                const bool retry_due =
                    worker.artwork == nullptr && worker.artwork_attempts < kMaxDegradedRetries &&
                    GetTickCount64() >= worker.artwork_retry_at;
                const MediaArtworkDecision artwork = PlanArtworkRefresh(
                    signature_changed, session_changed, worker.artwork != nullptr, retry_due);
                if (artwork.clear_cached) {
                    // 旧封面不属于当前曲目：立即退出缓存，但留在 held_artwork 里
                    // 承接本次元数据首帧，封面槽不因换曲先收起再展开
                    result.held_artwork = worker.artwork;
                    worker.artwork = nullptr;
                    worker.artwork_signature = signature;
                    worker.artwork_session = result.snapshot.source_app;
                    worker.artwork_retry_at = 0;
                    worker.artwork_attempts = 0;
                    // 身份变化同时重置元数据预算：预算按曲目计量，不能跨曲累加
                    worker.metadata_attempts = 0;
                }
                result.artwork_dirty = artwork.reload;
                result.snapshot.artwork =
                    artwork.clear_cached ? result.held_artwork : worker.artwork;
            }
        } catch (...) {
            // 元数据读取失败不丢弃已取得的会话状态
        }
        if (!result.properties && worker.metadata_attempts < kMaxDegradedRetries) {
            // 元数据没读到：事件不会替我们补一次，这里有界地请求一次延迟重查
            ++worker.metadata_attempts;
            PostRequery(target, kMetadataRetryDelayMs);
        }
        if (!result.properties) {
            // 读取超时不得降级已正确的曲目：会话一致时沿用上一份标题、歌手与封面，
            // 只有确实没有任何历史内容时才落成占位文案
            const auto previous = CurrentSnapshot(shared);
            const bool previous_available = previous != nullptr && previous->available;
            const bool same_source =
                previous_available && previous->source_app == result.snapshot.source_app;
            const bool previous_has_title = previous_available && !previous->title.empty() &&
                                            previous->title != L"未知曲目";
            if (CanCarryPreviousMedia(previous_available, same_source, previous_has_title)) {
                result.snapshot.title = previous->title;
                result.snapshot.artist = previous->artist;
                result.snapshot.artwork = previous->artwork;
            }
        }
        if (result.snapshot.title.empty()) {
            result.snapshot.title = L"未知曲目";
        }
        result.snapshot.captured_ms = GetTickCount64();
        return result;
    } catch (const winrt::hresult_error& error) {
        // 管理器可能已失效：订阅状态与对象一并作废，重建后重新挂载
        ReleaseSubscriptions(worker);
        worker.manager = nullptr;
        worker.subscription_retry_at = 0;
        ++worker.attach_failures;
        PostRequery(target, kAttachRetryDelayMs);
        if (!worker.failure_logged) {
            worker.failure_logged = true;
            Log::Warn("媒体会话查询失败: " +
                      WideToUtf8(std::wstring(error.message().c_str())));
        }
        return {};
    } catch (...) {
        ReleaseSubscriptions(worker);
        worker.manager = nullptr;
        worker.subscription_retry_at = 0;
        ++worker.attach_failures;
        PostRequery(target, kAttachRetryDelayMs);
        if (!worker.failure_logged) {
            worker.failure_logged = true;
            Log::Warn("媒体会话查询出现未知异常");
        }
        return {};
    }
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
        const bool changed =
            shared->current == nullptr || !MediaSnapshotSameContent(*shared->current, snapshot);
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

// 分段发布：元数据先发布，封面在首帧之后独立加载再发布。
// 封面段发布前回读传输态，避免几百毫秒前的播放态覆盖刚发生的暂停/播放。
void PublishCollection(const std::shared_ptr<Shared>& shared,
                       Worker& worker,
                       Collection& collection,
                       bool force) {
    if (!collection.has_session) {
        Publish(shared, MediaSnapshot{}, force);
        return;
    }
    Publish(shared, collection.snapshot, force);
    if (!collection.artwork_dirty || !collection.properties) {
        return;
    }
    const ImageRef artwork = LoadArtwork(collection.properties);
    worker.artwork = artwork;
    if (artwork) {
        worker.artwork_attempts = 0;
        worker.artwork_retry_at = 0;
    } else if (worker.artwork_attempts < kMaxDegradedRetries) {
        // 封面缺失：周期刷新已不存在，这里在预算内显式请求一次延迟重载
        ++worker.artwork_attempts;
        worker.artwork_retry_at = GetTickCount64() + kArtworkRetryDelayMs;
        PostRequery(shared->target, kArtworkRetryDelayMs);
    }
    collection.snapshot.artwork = artwork;
    // 封面可能耗时数百毫秒：发布前回读传输态，播放/暂停不因旧快照回退；
    // 位置已按回读瞬间重算，采样时刻必须同步前移，否则绘制层会再外推一次
    ReadTransportState(collection.session, collection.snapshot);
    collection.snapshot.captured_ms = GetTickCount64();
    Publish(shared, collection.snapshot, false);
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
    // 先入队订阅清理：停止信号发出后队列进入 drain，已入队任务仍会执行；
    // 清理只作用于 WinRT 对象，不触碰宿主与队列外部状态。
    auto worker = impl_->worker;
    impl_->job->SubmitRefresh([worker]() { ReleaseSubscriptions(*worker); });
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

void MediaSession::Refresh() {
    if (!impl_ || impl_->stopped) {
        return;
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    // 先置位再提交：即使这次完整刷新被随后的传输态刷新覆盖，意图位也会让后者升级
    shared->full_refresh_pending.store(true);
    impl_->job->SubmitRefresh([shared, worker]() {
        if (!EnsureWinrt(*worker)) {
            // WinRT 尚未就绪：交给界面线程按自愈延迟再查一次
            shared->full_refresh_pending.store(false);
            PostRequery(shared->target, kAttachRetryDelayMs);
            return;
        }
        shared->full_refresh_pending.store(false);
        Collection collection = Collect(shared, *worker, shared->target);
        PublishCollection(shared, *worker, collection, false);
    });
}

void MediaSession::RefreshTransport() {
    if (!impl_ || impl_->stopped) {
        return;
    }
    auto shared = impl_->shared;
    auto worker = impl_->worker;
    impl_->job->SubmitRefresh([shared, worker]() {
        if (!EnsureWinrt(*worker)) {
            return;
        }
        const auto current = CurrentSnapshot(shared);
        // 被顶掉的完整刷新在这里补回：意图位在提交时置位，谁先执行谁负责结算
        if (TransportRefreshNeedsFull(shared->full_refresh_pending.exchange(false),
                                      current != nullptr && current->available)) {
            Collection collection = Collect(shared, *worker, shared->target);
            PublishCollection(shared, *worker, collection, false);
            return;
        }
        try {
            const auto session = PickSession(*worker);
            if (!session) {
                return;
            }
            // 会话身份必须与在场快照一致：多会话并存时不能把另一个会话的
            // 传输态拼到当前标题与封面上，不一致就升级为完整采集
            if (HStringToWide(session.SourceAppUserModelId()) != current->source_app) {
                Collection collection = Collect(shared, *worker, shared->target);
                PublishCollection(shared, *worker, collection, false);
                return;
            }
            MediaSnapshot snapshot = *current;
            ReadTransportState(session, snapshot);
            snapshot.captured_ms = GetTickCount64();
            Publish(shared, snapshot, false);
        } catch (...) {
            // 单个会话失效不影响已发布的快照
        }
    });
}

bool MediaSession::TogglePlayPause() {
    if (!impl_ || impl_->stopped) {
        return false;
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
            Collection collection = Collect(shared, *worker, shared->target);
            PublishCollection(shared, *worker, collection, true);
        }
    });
}

bool MediaSession::SkipNext() {
    if (!impl_ || impl_->stopped) {
        return false;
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
            Collection collection = Collect(shared, *worker, shared->target);
            PublishCollection(shared, *worker, collection, true);
        }
    });
}

bool MediaSession::SkipPrevious() {
    if (!impl_ || impl_->stopped) {
        return false;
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
            Collection collection = Collect(shared, *worker, shared->target);
            PublishCollection(shared, *worker, collection, true);
        }
    });
}

bool MediaSession::Seek(double seconds) {
    if (!impl_ || impl_->stopped) {
        return false;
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
            Collection collection = Collect(shared, *worker, shared->target);
            PublishCollection(shared, *worker, collection, true);
        }
    });
}

}  // namespace gw
