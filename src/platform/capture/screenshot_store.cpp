#include "platform/capture/screenshot_store.h"

#include "base/messages.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/storage/index_writer.h"
#include "platform/storage/store_state.h"
#include "platform/capture/clipboard_marker.h"
#include "platform/capture/folder_watch.h"
#include "platform/imaging/image_decode.h"
#include "base/log.h"
#include "platform/storage/store_format.h"
#include "base/win_util.h"

#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string_view>
#include <utility>

namespace gw {
namespace {

constexpr size_t kMaxEntries = 100;
constexpr int kThumbnailMax = 320;
// 重建解码预算：只在重建路径生效，超限停止解码但仍保留条目
constexpr std::uint64_t kRebuildPixelBudget = 64ull * 1024ull * 1024ull;
constexpr std::uint64_t kRebuildByteBudget = 512ull * 1024ull * 1024ull;
constexpr wchar_t kPendingDeleteHeader[] = L"glasswing.screenshots.pending-delete/1";

std::uint64_t NowUnixMs() {
    FILETIME file_time{};
    GetSystemTimePreciseAsFileTime(&file_time);
    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    return value.QuadPart / 10000ull - 11644473600000ull;
}

std::uint64_t FileTimeToUnixMs(const FILETIME& time) {
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    return value.QuadPart / 10000ull - 11644473600000ull;
}

std::wstring FileNameForHash(std::uint64_t hash) {
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"shot_%016llx.png", static_cast<unsigned long long>(hash));
    return buffer;
}

std::wstring ResolveScreenshotsFolder() {
    PWSTR raw = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Screenshots, KF_FLAG_DEFAULT, nullptr, &raw)) &&
        raw != nullptr) {
        path = raw;
    }
    if (raw != nullptr) {
        CoTaskMemFree(raw);
    }
    return path;
}

bool IsDirectory(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

// 剪贴板负载是库内私有文件：同卷优先硬链接（零拷贝），失败再复制
bool PinClipboardFile(const std::wstring& source, const std::wstring& destination) {
    if (source.empty() || destination.empty()) {
        return false;
    }
    if (GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    if (CreateHardLinkW(destination.c_str(), source.c_str(), nullptr) != FALSE) {
        return true;
    }
    return CopyFileW(source.c_str(), destination.c_str(), TRUE) != FALSE;
}

// 截图目录里的原图归用户所有：复制或转码为 PNG，绝不与用户文件共享同一份内容
bool PinFolderFile(const std::wstring& source, const std::wstring& destination) {
    if (source.empty() || destination.empty()) {
        return false;
    }
    if (GetFileAttributesW(destination.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    const size_t dot = source.find_last_of(L'.');
    std::wstring extension =
        dot == std::wstring::npos ? std::wstring() : source.substr(dot + 1);
    if (!extension.empty()) {
        CharLowerBuffW(extension.data(), static_cast<DWORD>(extension.size()));
    }
    if (extension == L"png") {
        return CopyFileW(source.c_str(), destination.c_str(), TRUE) != FALSE;
    }
    return image::ConvertFileToPng(source, destination);
}

bool WriteClipboardDib(const std::vector<std::uint8_t>& dib) {
    if (dib.empty()) {
        return false;
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (OpenClipboard(nullptr) == FALSE) {
            Sleep(20);
            continue;
        }
        EmptyClipboard();
        clipboard::MarkOwnCopy();
        bool written = false;
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, dib.size());
        if (memory != nullptr) {
            void* target = GlobalLock(memory);
            if (target != nullptr) {
                std::memcpy(target, dib.data(), dib.size());
                GlobalUnlock(memory);
                written = SetClipboardData(CF_DIB, memory) != nullptr;
            }
            if (!written) {
                GlobalFree(memory);
            }
        }
        CloseClipboard();
        // 已经清空过剪贴板：不再重试，避免反复破坏用户内容
        return written;
    }
    return false;
}

std::wstring PendingDeletePath(const std::wstring& root) {
    return root + L"\\pending_delete.txt";
}

std::map<std::wstring, std::uint64_t> ReadPendingDelete(const std::wstring& root) {
    std::map<std::wstring, std::uint64_t> tracked;
    const auto read = store::ReadLines(PendingDeletePath(root));
    if (read.status != store::ReadStatus::Ok || read.lines.empty() ||
        read.lines.front() != kPendingDeleteHeader) {
        return tracked;
    }
    for (size_t i = 1; i < read.lines.size(); ++i) {
        const size_t tab = read.lines[i].find(L'\t');
        if (tab == std::wstring::npos) {
            continue;
        }
        const std::wstring name = read.lines[i].substr(0, tab);
        if (!store::IsSafeFileName(name)) {
            continue;
        }
        try {
            tracked[name] = std::stoull(read.lines[i].substr(tab + 1));
        } catch (...) {
            continue;
        }
    }
    return tracked;
}

bool WritePendingDelete(const std::wstring& root,
                        const std::map<std::wstring, std::uint64_t>& tracked) {
    std::vector<std::wstring> lines;
    lines.reserve(tracked.size() + 1);
    lines.emplace_back(kPendingDeleteHeader);
    for (const auto& item : tracked) {
        lines.push_back(item.first + L"\t" + std::to_wstring(item.second));
    }
    return store::WriteLines(PendingDeletePath(root), lines);
}

}  // namespace

struct ScreenshotStore::Impl {
    struct PendingEntry {
        ScreenshotMeta meta;
        ImageRef thumbnail;
        std::uint64_t generation{0};
    };

    struct ReadyImage {
        std::uint64_t id{0};
        ImageRef image;
    };

    struct PendingSignal {
        CaptureNotice notice;
        std::uint64_t generation{0};
        bool live{true};
    };

    struct RebuildEntry {
        ScreenshotMeta meta;
        ImageRef thumbnail;
    };

    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};
    // 索引单一写入者：版本比较、写盘与只读切换都在 IndexWriter 内完成
    std::unique_ptr<IndexWriter> writer;
    std::mutex mutex;
    std::vector<PendingEntry> pending;
    std::vector<ReadyImage> thumbs;
    std::vector<PendingSignal> pending_signals;
    std::vector<ScreenshotCopyResult> copies;
    std::wstring root;
    std::vector<RebuildEntry> rebuilt;
    bool rebuild_ready{false};
    // 固定文件与回收删除互斥：先登记名称再落盘，回收看到名称就不会删除。
    std::mutex pin_mutex;
    std::set<std::wstring> pinned_names;
    // 索引基线已知（成功加载或文件重建完成）：未知时绝不写索引，
    // 否则空索引会让下一次启动把全部存量截图当作孤儿回收。
    std::atomic<bool> index_base_ready{false};
    std::atomic<bool> index_ok{false};
    std::atomic<std::uint64_t> reclaimed{0};
    std::atomic<bool> alive{true};
    // 后台结果只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    // 清空后递增：丢弃清空之前提交、尚未合并的入库结果
    std::atomic<std::uint64_t> generation{0};
    HANDLE stop_event{nullptr};
    WorkerThread watcher;
    bool watcher_started{false};

    void Post() const {
        if (alive.load()) {
            target->Post(msg::kScreenshotsChanged, 0, 0, target->generation());
        }
    }
};

ScreenshotStore::ScreenshotStore(std::wstring watch_folder)
    : impl_(std::make_shared<Impl>()), watch_folder_(std::move(watch_folder)) {
    if (watch_folder_.empty()) {
        watch_folder_ = ResolveScreenshotsFolder();
    }
}

ScreenshotStore::~ScreenshotStore() {
    Stop();
}

std::uint64_t ScreenshotStore::Generation() const {
    return impl_->generation.load();
}

std::uint64_t ScreenshotStore::reclaimed_files() const {
    return impl_->reclaimed.load();
}

bool ScreenshotStore::Start(HWND notify, const std::wstring& root) {
    if (started_.load()) {
        return true;
    }
    root_ = root + L"\\screenshots";
    index_path_ = root_ + L"\\index.txt";
    impl_->root = root_;
    impl_->target->Bind(notify, NotifyTarget::NextGeneration());
    if (!EnsureDirectory(root_)) {
        Log::Warn("截图目录创建失败");
        return false;
    }

    const store::StoreLoad load = LoadIndex();
    if (load.status == store::ReadStatus::Unreadable || !load.writable) {
        // 索引只是暂时不可读或不可写：保留文件与旧索引，本次运行不启用截图库。
        // 绝不能以空 entries_ 继续清理或写盘，否则一次占用就会销毁全部历史截图
        Log::Warn("截图索引不可读或不可写，本次运行跳过截图库以保护已有数据");
        return false;
    }
    index_ready_ = true;
    started_.store(true);
    impl_->writer = std::make_unique<IndexWriter>(index_path_, CreateFileIndexBackend());
    impl_->index_ok.store(load.status == store::ReadStatus::Ok);
    impl_->index_base_ready.store(load.status == store::ReadStatus::Ok);
    if (load.status == store::ReadStatus::Ok) {
        Prune();
        ScheduleReclaim();
    } else {
        // 索引缺失、为空或损坏：文件才是用户资产，先按文件名与文件头异步重建，绝不清理
        RebuildFromFilesAsync();
    }

    const std::wstring folder = watch_folder_;
    if (IsDirectory(folder)) {
        impl_->stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (impl_->stop_event != nullptr) {
            auto impl = impl_;
            const std::wstring root_copy = root_;
            auto adopt = [impl, root_copy](const std::wstring& path) {
                if (!impl->alive.load() || impl->job->readonly()) {
                    return;
                }
                // 事件时间与代际都在监听线程收到目录事件时立即快照，不受后台排队影响；
                // 清空截图后旧代际任务会被 ApplyPendingResults 丢弃，不会复活条目或补发提示
                const std::uint64_t event_ms = NowUnixMs();
                const std::uint64_t generation = impl->generation.load();
                if (!impl->job->SubmitCommand(
                        [impl, root_copy, path, event_ms, generation]() {
                            if (impl->job->readonly()) {
                                return;
                            }
                            AdoptFolderScreenshot(impl, root_copy, path, true, event_ms,
                                                  generation);
                        })) {
                    Log::Warn("截图入库任务被丢弃（队列已满）");
                }
            };
            // 监听线程只用 WorkerThread 托管：超时分离后令牌进入只读终态
            impl_->watcher_started = impl_->watcher.Start(
                [impl, folder, adopt](std::shared_ptr<WorkerToken>) {
                    folder_watch::Watch(
                        impl->stop_event, folder,
                        [](std::wstring_view name) { return IsScreenshotImageFile(name); },
                        adopt);
                });
            if (!impl_->watcher_started) {
                Log::Warn("截图目录监听线程启动失败");
            }
        } else {
            Log::Warn("截图目录监听事件创建失败");
        }
        // 启动补扫：目录监听只能看到运行期间的新文件，
        // 应用启动前就已存在的截图必须在此纳入，否则会永远缺失。
        int adopted = 0;
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((folder + L"\\*").c_str(), &data);
        if (find != INVALID_HANDLE_VALUE) {
            do {
                if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                    continue;
                }
                const std::wstring name = data.cFileName;
                if (!IsScreenshotImageFile(name) || adopted >= 60) {
                    continue;
                }
                ++adopted;
                auto impl = impl_;
                const std::wstring root_copy = root_;
                const std::wstring path = folder + L"\\" + name;
                const std::uint64_t generation = impl_->generation.load();
                if (!impl->job->SubmitCommand([impl, root_copy, path, generation]() {
                        AdoptFolderScreenshot(impl, root_copy, path, false, 0, generation);
                    })) {
                    break;
                }
            } while (FindNextFileW(find, &data));
            FindClose(find);
        }
    } else {
        // 截图目录尚未创建时仍可依赖剪贴板通道，不创建或改动用户目录
        Log::Info("截图文件夹不可用，仅监听剪贴板截图");
    }
    Log::Info("截图库已启动 entries=" + std::to_string(entries_.size()));
    return true;
}

void ScreenshotStore::Stop() {
    RequestStop();
    WaitStopped(2000);
}

void ScreenshotStore::RequestStop() {
    started_.store(false);
    impl_->alive.store(false);
    // 先撤销通知目标：停止后不再向旧窗口投递
    impl_->target->Revoke();
    if (impl_->stop_event != nullptr) {
        SetEvent(impl_->stop_event);
    }
    if (impl_->job) {
        impl_->job->RequestStop();
    }
}

void ScreenshotStore::WaitStopped(unsigned timeout_ms) {
    const std::uint64_t deadline = GetTickCount64() + timeout_ms;
    if (impl_->watcher_started) {
        if (impl_->watcher.JoinFor(timeout_ms) == WorkerThread::JoinResult::Joined) {
            if (impl_->stop_event != nullptr) {
                CloseHandle(impl_->stop_event);
                impl_->stop_event = nullptr;
            }
        } else {
            // 线程仍在读取目录：分离后由共享状态自行收尾。
            // 停止事件句柄仍被该线程使用，只能置空、不能关闭
            impl_->stop_event = nullptr;
            Log::Warn("截图目录监听线程未在预算内退出，已分离");
        }
        impl_->watcher_started = false;
    } else if (impl_->stop_event != nullptr) {
        CloseHandle(impl_->stop_event);
        impl_->stop_event = nullptr;
    }
    const std::uint64_t now = GetTickCount64();
    const unsigned remaining = now >= deadline ? 1u : static_cast<unsigned>(deadline - now);
    if (impl_->job) {
        impl_->job->JoinFor(remaining);
    }
    // 退出前把已固定但尚未合并的入库结果并入索引，避免最后一次截图只留下孤儿文件。
    // 索引未就绪时禁止写盘，否则会覆盖仍可恢复的旧索引
    if (index_ready_ && impl_->writer) {
        if (!impl_->job->readonly()) {
            ApplyPendingResults();
        }
        FlushIndexNow();
    }
}

store::StoreLoad ScreenshotStore::LoadIndex() {
    store::StoreLoad load =
        store::LoadStore(root_, index_path_, [](const std::vector<std::wstring>& lines) {
            return !lines.empty() && lines.front() == kScreenshotIndexHeader;
        });
    if (load.status != store::ReadStatus::Ok) {
        return load;
    }
    for (size_t i = 1; i < load.lines.size(); ++i) {
        ScreenshotMeta meta;
        if (!ParseScreenshotIndexLine(load.lines[i], &meta)) {
            continue;
        }
        if (!store::IsSafeFileName(meta.file_name)) {
            continue;
        }
        if (GetFileAttributesW((root_ + L"\\" + meta.file_name).c_str()) ==
            INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        next_id_ = std::max(next_id_, meta.id + 1);
        ScreenshotEntry entry;
        entry.meta = std::move(meta);
        entries_.push_back(std::move(entry));
    }
    return load;
}

void ScreenshotStore::RebuildFromFilesAsync() {
    if (!impl_->job || impl_->job->readonly()) {
        return;
    }
    auto impl = impl_;
    const std::wstring root = root_;
    if (!impl->job->SubmitCommand([impl, root]() { RebuildOnWorker(impl, root); })) {
        Log::Warn("截图索引重建任务被丢弃（队列已满）");
    }
}

void ScreenshotStore::RebuildOnWorker(const std::shared_ptr<Impl>& impl,
                                      const std::wstring& root) {
    if (impl->job->readonly()) {
        return;
    }
    std::vector<Impl::RebuildEntry> rebuilt;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((root + L"\\shot_*.png").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        std::set<std::uint64_t> seen;
        std::uint64_t decoded_pixels = 0;
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            ScreenshotMeta meta;
            if (!ParseHashFromFileName(data.cFileName, &meta.pixel_hash)) {
                continue;
            }
            if (!seen.insert(meta.pixel_hash).second) {
                continue;
            }
            const std::wstring full = root + L"\\" + data.cFileName;
            int width = 0;
            int height = 0;
            ImageRef thumbnail;
            const bool header_ok = image::ReadFileSize(full, &width, &height);
            const std::uint64_t file_pixels =
                header_ok ? static_cast<std::uint64_t>(std::max(0, width)) *
                                static_cast<std::uint64_t>(std::max(0, height))
                          : 0;
            const bool budget_left =
                decoded_pixels + file_pixels <= kRebuildPixelBudget &&
                (decoded_pixels + file_pixels) * 4ull <= kRebuildByteBudget;
            if (budget_left) {
                // 头部读取失败时仍尝试解码：只要文件可解码就保留，避免误判为孤儿
                thumbnail = image::DecodeFile(full, kThumbnailMax);
                if (header_ok) {
                    decoded_pixels += file_pixels;
                } else if (thumbnail) {
                    decoded_pixels += static_cast<std::uint64_t>(thumbnail->width) *
                                      static_cast<std::uint64_t>(thumbnail->height);
                }
            }
            if (!header_ok) {
                if (!thumbnail) {
                    Log::Warn("重建索引时无法读取截图: " + WideToUtf8(full));
                    continue;
                }
                width = thumbnail->width;
                height = thumbnail->height;
            }
            meta.width = width;
            meta.height = height;
            meta.file_name = data.cFileName;
            // 原索引已丢失，来源不可考；按系统截图呈现，不臆造为文件夹来源
            meta.source = ScreenshotSource::Clipboard;
            meta.captured_ms = FileTimeToUnixMs(data.ftLastWriteTime);
            rebuilt.push_back(Impl::RebuildEntry{std::move(meta), std::move(thumbnail)});
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->rebuilt = std::move(rebuilt);
        impl->rebuild_ready = true;
    }
    impl->Post();
}

ScreenshotEntry* ScreenshotStore::Find(std::uint64_t id) {
    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [id](const ScreenshotEntry& entry) {
                                        return entry.meta.id == id;
                                    });
    return found == entries_.end() ? nullptr : &*found;
}

std::wstring ScreenshotStore::FilePath(std::uint64_t id) const {
    for (const auto& entry : entries_) {
        if (entry.meta.id == id && store::IsSafeFileName(entry.meta.file_name)) {
            return root_ + L"\\" + entry.meta.file_name;
        }
    }
    return {};
}

bool ScreenshotStore::ObserveClipboardImage(const ClipboardImageObservation& observation) {
    if (!started_.load() || !impl_->alive.load()) {
        return false;
    }
    if (observation.payload_path.empty() || observation.thumbnail == nullptr ||
        observation.pixel_hash == 0) {
        return false;
    }
    if (!observation.screenshot_candidate) {
        Log::Info("剪贴板图片未识别为截图: producer=" + WideToUtf8(observation.producer_exe) +
                  " class=" + WideToUtf8(observation.owner_class) + " size=" +
                  std::to_string(observation.width) + "x" +
                  std::to_string(observation.height));
        return false;
    }
    Log::Info("截图来自剪贴板: producer=" + WideToUtf8(observation.producer_exe) +
              " class=" + WideToUtf8(observation.owner_class) + " size=" +
              std::to_string(observation.width) + "x" +
              std::to_string(observation.height));

    const std::uint64_t captured_ms =
        observation.captured_ms != 0 ? observation.captured_ms : NowUnixMs();
    const std::uint64_t generation = observation.screenshot_generation;
    // 先登记截图通知，不等待固定文件：通知表达截图事实，固定失败也不撤回
    CaptureNotice notice;
    notice.kind = CaptureKind::Screenshot;
    notice.captured_ms = captured_ms;
    notice.width = observation.width;
    notice.height = observation.height;
    notice.dedupe_hash = observation.pixel_hash;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pending_signals.push_back(Impl::PendingSignal{notice, generation, true});
    }
    impl_->Post();

    // 观察者运行在剪贴板工作线程：必须在此刻同步固定文件，之后剪贴板条目可被安全淘汰
    const std::wstring file_name = FileNameForHash(observation.pixel_hash);
    {
        // 与回收删除互斥：先登记名称再落盘；回收若先完成检查，
        // 固定会在目标缺失时重新复制，仍然安全。
        std::lock_guard<std::mutex> pin_lock(impl_->pin_mutex);
        impl_->pinned_names.insert(file_name);
        if (!PinClipboardFile(observation.payload_path, root_ + L"\\" + file_name)) {
            impl_->pinned_names.erase(file_name);
            Log::Warn("截图固定失败: " + WideToUtf8(observation.payload_path));
            return true;
        }
    }
    ScreenshotMeta meta;
    meta.captured_ms = captured_ms;
    meta.pixel_hash = observation.pixel_hash;
    meta.width = observation.width;
    meta.height = observation.height;
    meta.source = ScreenshotSource::Clipboard;
    meta.file_name = file_name;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pending.push_back(Impl::PendingEntry{meta, observation.thumbnail, generation});
    }
    // 再次投递确保界面排水时文件已经存在；通知只入队一次，重复消息不会重复提示
    impl_->Post();
    return true;
}

void ScreenshotStore::AdoptFolderScreenshot(const std::shared_ptr<Impl>& impl,
                                            std::wstring root,
                                            std::wstring path,
                                            bool live,
                                            std::uint64_t event_ms,
                                            std::uint64_t generation) {
    if (!impl->alive.load() || impl->job->readonly()) {
        return;
    }
    ImageRef thumbnail;
    for (int attempt = 0; attempt < 5 && !thumbnail; ++attempt) {
        // 停机分离后立即放弃解码与固定，避免在只读终态写盘
        if (impl->job->readonly()) {
            return;
        }
        thumbnail = image::DecodeFile(path, kThumbnailMax);
        if (!thumbnail) {
            // 截图工具可能仍在写入文件：短暂退避后重试，避免把半成品拒之门外
            Sleep(150);
        }
    }
    if (!thumbnail) {
        Log::Warn("截图文件解码失败: " + WideToUtf8(path));
        return;
    }
    if (impl->job->readonly()) {
        return;
    }
    const std::uint64_t hash = HashImagePixels(*thumbnail);
    const std::wstring file_name = FileNameForHash(hash);
    {
        std::lock_guard<std::mutex> pin_lock(impl->pin_mutex);
        impl->pinned_names.insert(file_name);
        if (!PinFolderFile(path, root + L"\\" + file_name)) {
            impl->pinned_names.erase(file_name);
            Log::Warn("截图复制失败: " + WideToUtf8(path));
            return;
        }
    }

    int width = thumbnail->width;
    int height = thumbnail->height;
    int notice_width = 0;
    int notice_height = 0;
    int original_width = 0;
    int original_height = 0;
    if (image::ReadFileSize(path, &original_width, &original_height)) {
        width = original_width;
        height = original_height;
        notice_width = original_width;
        notice_height = original_height;
    }

    ScreenshotMeta meta;
    meta.captured_ms = NowUnixMs();
    meta.pixel_hash = hash;
    meta.width = width;
    meta.height = height;
    meta.source = ScreenshotSource::Folder;
    meta.file_name = file_name;
    const bool fresh_write =
        live && event_ms != 0 &&
        IsFreshScreenshotWrite(FileLastWriteUnixMs(path), event_ms, kScreenshotFileFreshMs);
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->pending.push_back(Impl::PendingEntry{std::move(meta), thumbnail, generation});
        if (fresh_write) {
            CaptureNotice notice;
            notice.kind = CaptureKind::Screenshot;
            notice.captured_ms = event_ms;
            notice.width = notice_width;
            notice.height = notice_height;
            notice.dedupe_hash = hash;
            impl->pending_signals.push_back(Impl::PendingSignal{notice, generation, true});
        }
    }
    impl->Post();
}

bool ScreenshotStore::ApplyPendingResults() {
    std::vector<Impl::PendingEntry> pending;
    std::vector<Impl::ReadyImage> thumbs;
    std::vector<Impl::PendingSignal> signals;
    std::vector<Impl::RebuildEntry> rebuilt;
    bool rebuild_ready = false;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        if (impl_->rebuild_ready) {
            rebuilt.swap(impl_->rebuilt);
            impl_->rebuild_ready = false;
            rebuild_ready = true;
        }
        pending.swap(impl_->pending);
        thumbs.swap(impl_->thumbs);
        signals.swap(impl_->pending_signals);
    }

    bool changed = false;
    bool entries_changed = false;
    if (rebuild_ready) {
        for (auto& item : rebuilt) {
            if (item.meta.pixel_hash == 0 || !store::IsSafeFileName(item.meta.file_name)) {
                continue;
            }
            const bool duplicate = std::any_of(
                entries_.begin(), entries_.end(), [&item](const ScreenshotEntry& entry) {
                    return entry.meta.pixel_hash == item.meta.pixel_hash;
                });
            if (duplicate) {
                continue;
            }
            ScreenshotEntry entry;
            entry.meta = std::move(item.meta);
            entry.meta.id = next_id_++;
            entry.thumbnail = std::move(item.thumbnail);
            entry.thumbnail_loaded = entry.thumbnail != nullptr;
            entries_.push_back(std::move(entry));
            changed = true;
            entries_changed = true;
        }
        if (entries_changed) {
            std::stable_sort(entries_.begin(), entries_.end(),
                             [](const ScreenshotEntry& left, const ScreenshotEntry& right) {
                                 return left.meta.captured_ms > right.meta.captured_ms;
                             });
        }
        // 文件重建完成：此后索引才允许落盘
        impl_->index_base_ready.store(true);
    }

    const std::uint64_t current_generation = impl_->generation.load();
    std::stable_sort(signals.begin(), signals.end(),
                     [](const Impl::PendingSignal& left, const Impl::PendingSignal& right) {
                         return left.notice.captured_ms < right.notice.captured_ms;
                     });
    for (const Impl::PendingSignal& signal : signals) {
        if (signal.generation != current_generation || !signal.live ||
            signal.notice.dedupe_hash == 0) {
            continue;
        }
        if (ShouldAcceptScreenshotNotice(signal_history_, signal.notice.dedupe_hash,
                                         signal.notice.captured_ms,
                                         kScreenshotNoticeCoalesceMs)) {
            notices_.push_back(signal.notice);
        }
    }
    // 只有条目集合变化才需要重写索引；缩略图解码不得触发磁盘写入
    for (auto& item : pending) {
        if (item.meta.pixel_hash == 0 || !store::IsSafeFileName(item.meta.file_name)) {
            continue;
        }
        if (item.generation != current_generation) {
            // 清空之前提交的结果：可能已被清空后的同内容条目复用同名文件，
            // 这里只丢弃记录，不做删除；真正的孤儿由下次启动统一回收
            continue;
        }
        // 清空任务的异步删除可能刚好回收了同名文件：不再登记悬空条目
        if (GetFileAttributesW((root_ + L"\\" + item.meta.file_name).c_str()) ==
            INVALID_FILE_ATTRIBUTES) {
            continue;
        }
        ScreenshotEntry* existing = nullptr;
        for (auto& entry : entries_) {
            if (entry.meta.pixel_hash == item.meta.pixel_hash) {
                existing = &entry;
                break;
            }
        }
        if (existing != nullptr) {
            // 同一画面再次截图：刷新时间与来源并置顶，文件按哈希复用，不新增文件
            existing->meta.captured_ms = item.meta.captured_ms;
            existing->meta.source = item.meta.source;
            if (!existing->thumbnail && item.thumbnail) {
                existing->thumbnail = std::move(item.thumbnail);
                existing->thumbnail_loaded = true;
            }
            const auto position = entries_.begin() + (existing - entries_.data());
            ScreenshotEntry moved = std::move(*existing);
            entries_.erase(position);
            entries_.insert(entries_.begin(), std::move(moved));
            changed = true;
            entries_changed = true;
            continue;
        }
        ScreenshotEntry entry;
        entry.meta = item.meta;
        entry.meta.id = next_id_++;
        entry.thumbnail = std::move(item.thumbnail);
        entry.thumbnail_loaded = entry.thumbnail != nullptr;
        entries_.insert(entries_.begin(), std::move(entry));
        changed = true;
        entries_changed = true;
    }
    for (auto& thumb : thumbs) {
        ScreenshotEntry* entry = Find(thumb.id);
        if (entry == nullptr) {
            requested_thumbs_.erase(thumb.id);
            continue;
        }
        entry->thumbnail = std::move(thumb.image);
        entry->thumbnail_loaded = true;
        requested_thumbs_.erase(thumb.id);
        changed = true;
    }
    if (entries_changed) {
        Prune();
        SaveIndexAsync();
        // 行索引已变化：调用方需要撤销仍然指向旧行的按下目标
        ++structure_revision_;
    }
    if (changed) {
        ++revision_;
    }
    return changed;
}

void ScreenshotStore::RequestThumbnails() {
    if (!started_.load()) {
        return;
    }
    for (const auto& entry : entries_) {
        if (entry.thumbnail_loaded || entry.meta.id == 0 ||
            !store::IsSafeFileName(entry.meta.file_name)) {
            continue;
        }
        if (!requested_thumbs_.insert(entry.meta.id).second) {
            continue;
        }
        auto impl = impl_;
        const std::uint64_t id = entry.meta.id;
        const std::wstring path = root_ + L"\\" + entry.meta.file_name;
        const auto token = impl->job->token();
        if (!impl->job->SubmitCommand([impl, id, path, token]() {
                if (token->readonly.load()) {
                    return;
                }
                Impl::ReadyImage ready;
                ready.id = id;
                ready.image = image::DecodeFile(path, kThumbnailMax);
                {
                    std::lock_guard<std::mutex> lock(impl->mutex);
                    impl->thumbs.push_back(std::move(ready));
                }
                impl->Post();
            })) {
            // 队列已满：撤销占位，下一次请求继续
            requested_thumbs_.erase(id);
            return;
        }
    }
}

bool ScreenshotStore::Copy(std::uint64_t id) {
    for (const auto& entry : entries_) {
        if (entry.meta.id != id) {
            continue;
        }
        auto impl = impl_;
        const std::wstring path = root_ + L"\\" + entry.meta.file_name;
        if (!store::IsSafeFileName(entry.meta.file_name)) {
            return false;
        }
        return impl->job->SubmitCommand([impl, id, path]() {
            if (impl->job->readonly()) {
                return;
            }
            bool ok = false;
            std::vector<std::uint8_t> dib;
            if (image::PngFileToDibBytes(path, &dib) && !dib.empty()) {
                ok = WriteClipboardDib(dib);
            } else {
                Log::Warn("截图像素准备失败 id=" + std::to_string(id));
            }
            {
                std::lock_guard<std::mutex> lock(impl->mutex);
                impl->copies.push_back(ScreenshotCopyResult{id, ok});
                // 界面未及取走时只保留最近结果，避免长期运行下无限增长
                if (impl->copies.size() > 64) {
                    impl->copies.erase(impl->copies.begin());
                }
            }
            impl->Post();
        });
    }
    return false;
}

std::vector<ScreenshotCopyResult> ScreenshotStore::TakeCopyResults() {
    std::vector<ScreenshotCopyResult> results;
    if (!impl_) {
        return results;
    }
    std::lock_guard<std::mutex> lock(impl_->mutex);
    results.swap(impl_->copies);
    return results;
}

bool ScreenshotStore::Remove(std::uint64_t id) {
    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [id](const ScreenshotEntry& entry) {
                                        return entry.meta.id == id;
                                    });
    if (found == entries_.end()) {
        return false;
    }
    const std::wstring name = found->meta.file_name;
    requested_thumbs_.erase(id);
    entries_.erase(found);
    SaveIndexAsync();
    if (store::IsSafeFileName(name)) {
        DeleteFilesAsync({name});
    }
    ++revision_;
    ++structure_revision_;
    impl_->Post();
    return true;
}

std::vector<CaptureNotice> ScreenshotStore::TakeCaptureNotices() {
    std::vector<CaptureNotice> notices;
    notices.swap(notices_);
    return notices;
}

void ScreenshotStore::Clear() {
    // 清空后，之前提交但尚未合并的入库结果与待处理通知全部作废；
    // 代际递增与待处理通知清理放在同一互斥区，避免与后台通知入队交错
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->generation.fetch_add(1);
        impl_->pending_signals.clear();
    }
    notices_.clear();
    signal_history_.Clear();
    if (entries_.empty()) {
        return;
    }
    std::vector<std::wstring> names;
    names.reserve(entries_.size());
    for (const auto& entry : entries_) {
        if (store::IsSafeFileName(entry.meta.file_name)) {
            names.push_back(entry.meta.file_name);
        }
    }
    requested_thumbs_.clear();
    entries_.clear();
    // 索引先 durable，再由删除任务回收文件
    SaveIndexAsync();
    DeleteFilesAsync(std::move(names));
    ++revision_;
    ++structure_revision_;
    impl_->Post();
}

void ScreenshotStore::Prune() {
    std::vector<std::wstring> names;
    while (entries_.size() > kMaxEntries) {
        ScreenshotEntry& entry = entries_.back();
        if (store::IsSafeFileName(entry.meta.file_name)) {
            names.push_back(entry.meta.file_name);
        }
        requested_thumbs_.erase(entry.meta.id);
        entries_.pop_back();
    }
    if (!names.empty()) {
        SaveIndexAsync();
        DeleteFilesAsync(std::move(names));
    }
}

void ScreenshotStore::ScheduleReclaim() {
    if (!impl_->writer || !index_ready_) {
        return;
    }
    std::vector<std::wstring> referenced;
    referenced.reserve(entries_.size());
    for (const auto& entry : entries_) {
        if (store::IsSafeFileName(entry.meta.file_name)) {
            referenced.push_back(entry.meta.file_name);
        }
    }
    auto impl = impl_;
    const std::wstring root = root_;
    const std::uint64_t start_ms = NowUnixMs();
    if (!impl->job->SubmitCommand([impl, root, referenced = std::move(referenced), start_ms]() {
            ReclaimOnWorker(impl, root, referenced, start_ms);
        })) {
        Log::Warn("截图回收任务被丢弃（队列已满）");
    }
}

void ScreenshotStore::ReclaimOnWorker(const std::shared_ptr<Impl>& impl,
                                      const std::wstring& root,
                                      std::vector<std::wstring> referenced,
                                      std::uint64_t start_ms) {
    if (impl->job->readonly() || !impl->index_ok.load()) {
        // 索引未就绪或线程已分离：回收计数保持 0，绝不删除任何文件
        return;
    }
    std::map<std::wstring, std::uint64_t> tracked = ReadPendingDelete(root);
    const std::set<std::wstring> referenced_set(referenced.begin(), referenced.end());
    std::set<std::wstring> pinned_snapshot;
    {
        // 本会话已固定或正在固定的文件绝不能被当作孤儿回收
        std::lock_guard<std::mutex> pin_lock(impl->pin_mutex);
        pinned_snapshot = impl->pinned_names;
    }
    std::set<std::wstring> present;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((root + L"\\shot_*.png").c_str(), &data);
    if (find != INVALID_HANDLE_VALUE) {
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            if (store::IsSafeFileName(data.cFileName)) {
                present.insert(data.cFileName);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }

    std::map<std::wstring, std::uint64_t> next;
    std::vector<std::wstring> deletable;
    for (const auto& name : present) {
        if (referenced_set.find(name) != referenced_set.end() ||
            pinned_snapshot.find(name) != pinned_snapshot.end()) {
            // 已被索引引用或本会话固定：撤销待删登记
            continue;
        }
        const auto found = tracked.find(name);
        if (found == tracked.end()) {
            // 首次发现：只登记，本次启动绝不删除
            next[name] = start_ms;
            continue;
        }
        if (found->second < start_ms) {
            deletable.push_back(name);
        } else {
            next[name] = found->second;
        }
    }
    if (!WritePendingDelete(root, next)) {
        Log::Error("待删清单写入失败，推迟回收");
        impl->Post();
        return;
    }
    if (deletable.empty()) {
        impl->Post();
        return;
    }
    // 索引 durable 先于删除：索引未落盘时保留文件等待下一次启动
    if (impl->writer) {
        const auto flush = impl->writer->Flush(500);
        if (flush == IndexWriter::FlushResult::Abandoned) {
            Log::Error("索引未在预算内落盘，推迟回收");
            impl->Post();
            return;
        }
        if (flush == IndexWriter::FlushResult::ReadOnly || impl->job->readonly()) {
            return;
        }
    }
    std::uint64_t deleted = 0;
    {
        // 删除与固定文件互斥：固定的落盘过程不会与本循环交错，
        // 循环内再次核对名称，覆盖快照之后新固定的文件。
        std::lock_guard<std::mutex> pin_lock(impl->pin_mutex);
        for (const auto& name : deletable) {
            if (impl->job->readonly()) {
                break;
            }
            if (impl->pinned_names.find(name) != impl->pinned_names.end()) {
                continue;
            }
            if (store::SafeDelete(root, name)) {
                ++deleted;
                next.erase(name);
            }
        }
    }
    impl->reclaimed.fetch_add(deleted);
    if (deleted > 0) {
        WritePendingDelete(root, next);
    }
    impl->Post();
}

std::vector<std::wstring> ScreenshotStore::BuildIndexLines() const {
    std::vector<ScreenshotMeta> metas;
    metas.reserve(entries_.size());
    for (const auto& entry : entries_) {
        metas.push_back(entry.meta);
    }
    return SerializeScreenshotIndex(metas);
}

void ScreenshotStore::SaveIndexAsync() {
    if (!index_ready_ || !impl_->writer || impl_->job->readonly() ||
        !impl_->index_base_ready.load()) {
        return;
    }
    // 版本与快照在同一临界区取得：先取版本再序列化
    const std::uint64_t version = ++index_version_;
    std::vector<std::wstring> lines = BuildIndexLines();
    if (impl_->writer->Queue(version, std::move(lines)) !=
        IndexWriter::QueueResult::Accepted) {
        return;
    }
    auto impl = impl_;
    if (!impl->job->SubmitCommand([impl]() {
            if (impl->job->readonly()) {
                if (impl->writer) {
                    impl->writer->MarkReadOnly();
                }
                return;
            }
            const auto result = impl->writer ? impl->writer->Flush(500)
                                             : IndexWriter::FlushResult::Durable;
            if (result == IndexWriter::FlushResult::Durable) {
                impl->index_ok.store(true);
            } else if (result == IndexWriter::FlushResult::Abandoned) {
                // 失败经结果通道可见：下次保存或退出 Flush 会重试
                Log::Error("截图索引写入未在预算内完成");
            }
        })) {
        // 队列已满：快照已由 IndexWriter 保留，下一次保存或退出 Flush 会写入
        Log::Warn("截图索引写入任务被丢弃（队列已满）");
    }
}

void ScreenshotStore::FlushIndexNow() {
    if (!index_ready_ || !impl_->writer || !impl_->index_base_ready.load()) {
        return;
    }
    if (impl_->job->readonly()) {
        impl_->writer->MarkReadOnly();
        return;
    }
    // 退出路径的同步补写改为有界 Flush：禁止直接写索引文件
    impl_->writer->Queue(++index_version_, BuildIndexLines());
    const auto result = impl_->writer->Flush(IndexWriter::kDefaultFlushTimeoutMs);
    if (result == IndexWriter::FlushResult::Durable) {
        impl_->index_ok.store(true);
    } else if (result == IndexWriter::FlushResult::Abandoned) {
        Log::Error("退出时截图索引未在预算内落盘");
    }
}

void ScreenshotStore::DeleteFilesAsync(std::vector<std::wstring> names) {
    if (names.empty() || !impl_ || !impl_->job) {
        return;
    }
    auto impl = impl_;
    const auto token = impl->job->token();
    if (!impl->job->SubmitCommand([impl, names = std::move(names), token]() {
            if (token->readonly.load()) {
                return;
            }
            // 删除序：索引 durable 先于删除
            if (impl->writer) {
                const auto flush = impl->writer->Flush(500);
                if (flush == IndexWriter::FlushResult::Abandoned) {
                    Log::Error("索引未在预算内落盘，推迟文件删除");
                    return;
                }
                if (flush == IndexWriter::FlushResult::ReadOnly || token->readonly.load()) {
                    return;
                }
            }
            for (const auto& name : names) {
                if (token->readonly.load()) {
                    return;
                }
                store::SafeDelete(impl->root, name);
            }
        })) {
        // 队列已满或已停止：保留文件，交由下次启动两阶段回收
        Log::Warn("截图删除任务被丢弃（队列已满或已停止）");
    }
}

}  // namespace gw
