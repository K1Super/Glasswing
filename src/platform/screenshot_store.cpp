#include "platform/screenshot_store.h"

#include "app/messages.h"
#include "platform/async_job.h"
#include "platform/clipboard_marker.h"
#include "platform/folder_watch.h"
#include "platform/image_decode.h"
#include "platform/log.h"
#include "platform/store_format.h"
#include "platform/win_util.h"

#include <shlobj.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>
#include <utility>

namespace gw {
namespace {

constexpr size_t kMaxEntries = 100;
constexpr int kThumbnailMax = 320;
// 预览只需要覆盖面板内最大显示尺寸，1024 已足够 2 倍 DPI 清晰呈现
constexpr int kPreviewMax = 1024;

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

void BackupUnreadableIndex(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t suffix[64]{};
    swprintf_s(suffix, L".corrupt-%04u%02u%02u-%02u%02u%02u", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    const std::wstring backup = path + suffix;
    if (MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
        Log::Warn("截图索引无法解析，已备份: " + WideToUtf8(backup));
    } else {
        Log::Warn("截图索引无法解析且备份失败: " + WideToUtf8(path));
    }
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

struct MonitorProbe {
    int width{0};
    int height{0};
    bool matched{false};
    RECT union_rect{};
    bool has_union{false};
};

BOOL CALLBACK MonitorProbeProc(HMONITOR, HDC, LPRECT rect, LPARAM data) {
    auto* probe = reinterpret_cast<MonitorProbe*>(data);
    if (probe == nullptr || rect == nullptr) {
        return TRUE;
    }
    if (rect->right - rect->left == probe->width && rect->bottom - rect->top == probe->height) {
        probe->matched = true;
        return FALSE;
    }
    if (!probe->has_union) {
        probe->union_rect = *rect;
        probe->has_union = true;
    } else {
        RECT merged{};
        UnionRect(&merged, &probe->union_rect, rect);
        probe->union_rect = merged;
    }
    return TRUE;
}

// 全屏截图与显示器像素尺寸完全一致：只有这种情形才把 explorer 来源的图片视为系统截图。
// 同时接受单显示器尺寸与所有显示器并集尺寸，覆盖单屏与多屏整屏截取。
bool MatchesAnyMonitor(int width, int height) {
    if (width <= 0 || height <= 0) {
        return false;
    }
    MonitorProbe probe;
    probe.width = width;
    probe.height = height;
    EnumDisplayMonitors(nullptr, nullptr, MonitorProbeProc, reinterpret_cast<LPARAM>(&probe));
    if (probe.matched) {
        return true;
    }
    return probe.has_union && probe.union_rect.right - probe.union_rect.left == width &&
           probe.union_rect.bottom - probe.union_rect.top == height;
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

    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};
    std::mutex mutex;
    std::vector<PendingEntry> pending;
    std::vector<ReadyImage> thumbs;
    std::vector<ReadyImage> previews;
    std::vector<ScreenshotCopyResult> copies;
    std::wstring index_path;
    std::vector<std::wstring> pending_index;
    bool index_queued{false};
    std::atomic<bool> alive{true};
    std::atomic<HWND> notify{nullptr};
    // 清空后递增：丢弃清空之前提交、尚未合并的入库结果
    std::atomic<std::uint64_t> generation{0};
    HANDLE stop_event{nullptr};
    std::thread watcher;

    void Post() const {
        const HWND window = notify.load();
        if (window != nullptr && alive.load()) {
            PostMessageW(window, msg::kScreenshotsChanged, 0, 0);
        }
    }
};

ScreenshotStore::ScreenshotStore() : impl_(std::make_shared<Impl>()) {}

ScreenshotStore::~ScreenshotStore() {
    Stop();
}

bool ScreenshotStore::Start(HWND notify, const std::wstring& root) {
    if (started_.load()) {
        return true;
    }
    root_ = root + L"\\screenshots";
    index_path_ = root_ + L"\\index.txt";
    impl_->index_path = index_path_;
    impl_->notify.store(notify);
    if (!EnsureDirectory(root_)) {
        Log::Warn("截图目录创建失败");
        return false;
    }

    const IndexStatus index_status = LoadIndex();
    if (index_status == IndexStatus::Unreadable) {
        // 索引只是暂时不可读：保留文件与旧索引，本次运行不启用截图库。
        // 绝不能以空 entries_ 继续清理或写盘，否则一次占用就会销毁全部历史截图
        Log::Warn("截图索引暂时不可读，本次运行跳过截图库以保护已有数据");
        return false;
    }
    index_ready_ = true;
    started_.store(true);
    if (index_status == IndexStatus::Loaded) {
        Prune();
        CleanupOrphanFiles();
    } else {
        // 索引缺失或损坏：文件才是用户资产，先按文件名与文件头重建条目，绝不清理
        RebuildIndexFromFiles();
    }

    const std::wstring folder = ResolveScreenshotsFolder();
    if (IsDirectory(folder)) {
        impl_->stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (impl_->stop_event != nullptr) {
            auto impl = impl_;
            const std::wstring root_copy = root_;
            auto adopt = [impl, root_copy](const std::wstring& path) {
                if (!impl->alive.load()) {
                    return;
                }
                if (!impl->job->SubmitCommand([impl, root_copy, path]() {
                        AdoptFolderScreenshot(impl, root_copy, path);
                    })) {
                    Log::Warn("截图入库任务被丢弃（队列已满）");
                }
            };
            impl_->watcher = std::thread([impl, folder, adopt]() {
                folder_watch::Watch(
                    impl->stop_event, folder,
                    [](std::wstring_view name) { return IsScreenshotImageFile(name); },
                    adopt);
            });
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
                if (!impl->job->SubmitCommand([impl, root_copy, path]() {
                        AdoptFolderScreenshot(impl, root_copy, path);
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
    // 首次整理后立即落盘一次，移除已失效条目并同步清理孤儿文件的结果
    SaveIndex();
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
    if (impl_->stop_event != nullptr) {
        SetEvent(impl_->stop_event);
    }
    if (impl_->job) {
        impl_->job->RequestStop();
    }
}

void ScreenshotStore::WaitStopped(unsigned timeout_ms) {
    const std::uint64_t deadline = GetTickCount64() + timeout_ms;
    if (impl_->watcher.joinable()) {
        if (WaitForSingleObject(impl_->watcher.native_handle(), timeout_ms) == WAIT_OBJECT_0) {
            impl_->watcher.join();
            if (impl_->stop_event != nullptr) {
                CloseHandle(impl_->stop_event);
                impl_->stop_event = nullptr;
            }
        } else {
            // 线程仍在读取目录：分离后由共享状态自行收尾。
            // 停止事件句柄仍被该线程使用，只能置空、不能关闭
            impl_->watcher.detach();
            impl_->stop_event = nullptr;
            Log::Warn("截图目录监听线程未在预算内退出，已分离");
        }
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
    // 索引未就绪（读取失败或从未启动）时禁止写盘，否则会覆盖仍可恢复的旧索引
    if (index_ready_) {
        ApplyPendingResults();
        SaveIndex();
    }
}

ScreenshotStore::IndexStatus ScreenshotStore::LoadIndex() {
    const auto read = store::ReadLines(index_path_);
    if (read.status == store::ReadStatus::Malformed ||
        (read.status == store::ReadStatus::Ok &&
         read.lines.front() != kScreenshotIndexHeader)) {
        // 索引存在但内容损坏：先备份现场再重建；缺失与读取失败都不备份
        BackupUnreadableIndex(index_path_);
        return IndexStatus::Malformed;
    }
    if (read.status == store::ReadStatus::Missing) {
        return IndexStatus::Missing;
    }
    if (read.status == store::ReadStatus::Unreadable) {
        return IndexStatus::Unreadable;
    }
    for (size_t i = 1; i < read.lines.size(); ++i) {
        ScreenshotMeta meta;
        if (!ParseScreenshotIndexLine(read.lines[i], &meta)) {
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
    return IndexStatus::Loaded;
}

void ScreenshotStore::RebuildIndexFromFiles() {
    entries_.clear();
    next_id_ = 1;
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((root_ + L"\\shot_*.png").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        Log::Warn("截图索引不可用且没有可重建的截图文件");
        return;
    }
    std::set<std::uint64_t> seen;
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
        int width = 0;
        int height = 0;
        ImageRef thumbnail;
        const std::wstring full = root_ + L"\\" + data.cFileName;
        if (!image::ReadFileSize(full, &width, &height)) {
            // 头部读取失败时仍尝试解码缩略图：只要文件可解码就保留，避免误判为孤儿
            thumbnail = image::DecodeFile(full, kThumbnailMax);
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
        meta.id = next_id_++;
        ScreenshotEntry entry;
        entry.meta = std::move(meta);
        entry.thumbnail = std::move(thumbnail);
        entry.thumbnail_loaded = entry.thumbnail != nullptr;
        entries_.push_back(std::move(entry));
    } while (FindNextFileW(find, &data));
    FindClose(find);
    std::sort(entries_.begin(), entries_.end(),
              [](const ScreenshotEntry& left, const ScreenshotEntry& right) {
                  return left.meta.captured_ms > right.meta.captured_ms;
              });
    Log::Info("截图索引已从文件重建 entries=" + std::to_string(entries_.size()));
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
        if (entry.meta.id == id) {
            return root_ + L"\\" + entry.meta.file_name;
        }
    }
    return {};
}

void ScreenshotStore::ObserveClipboardImage(const ClipboardImageObservation& observation) {
    if (!started_.load() || !impl_->alive.load()) {
        return;
    }
    if (observation.payload_path.empty() || observation.thumbnail == nullptr ||
        observation.pixel_hash == 0) {
        return;
    }
    // 识别规则集中在纯数据层：截图工具、剪贴板服务窗口与 explorer 整屏截取都算系统截图
    const bool accept =
        IsScreenshotClipboardSource(observation.producer_exe, observation.owner_class,
                                    MatchesAnyMonitor(observation.width, observation.height));
    if (!accept) {
        Log::Info("剪贴板图片未识别为截图: producer=" + WideToUtf8(observation.producer_exe) +
                  " class=" + WideToUtf8(observation.owner_class) + " size=" +
                  std::to_string(observation.width) + "x" +
                  std::to_string(observation.height));
        return;
    }
    Log::Info("截图来自剪贴板: producer=" + WideToUtf8(observation.producer_exe) +
              " class=" + WideToUtf8(observation.owner_class) + " size=" +
              std::to_string(observation.width) + "x" +
              std::to_string(observation.height));

    // 观察者运行在剪贴板工作线程：必须在此刻同步固定文件，之后剪贴板条目可被安全淘汰
    const std::wstring file_name = FileNameForHash(observation.pixel_hash);
    if (!PinClipboardFile(observation.payload_path, root_ + L"\\" + file_name)) {
        Log::Warn("截图固定失败: " + WideToUtf8(observation.payload_path));
        return;
    }

    ScreenshotMeta meta;
    meta.captured_ms = observation.captured_ms != 0 ? observation.captured_ms : NowUnixMs();
    meta.pixel_hash = observation.pixel_hash;
    meta.width = observation.width;
    meta.height = observation.height;
    meta.source = ScreenshotSource::Clipboard;
    meta.file_name = file_name;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->pending.push_back(Impl::PendingEntry{std::move(meta), observation.thumbnail,
                                                    impl_->generation.load()});
    }
    impl_->Post();
}

void ScreenshotStore::AdoptFolderScreenshot(const std::shared_ptr<Impl>& impl,
                                            std::wstring root,
                                            std::wstring path) {
    if (!impl->alive.load()) {
        return;
    }
    ImageRef thumbnail;
    for (int attempt = 0; attempt < 5 && !thumbnail; ++attempt) {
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
    const std::uint64_t hash = HashImagePixels(*thumbnail);
    const std::wstring file_name = FileNameForHash(hash);
    if (!PinFolderFile(path, root + L"\\" + file_name)) {
        Log::Warn("截图复制失败: " + WideToUtf8(path));
        return;
    }

    int width = thumbnail->width;
    int height = thumbnail->height;
    int original_width = 0;
    int original_height = 0;
    if (image::ReadFileSize(path, &original_width, &original_height)) {
        width = original_width;
        height = original_height;
    }

    ScreenshotMeta meta;
    meta.captured_ms = NowUnixMs();
    meta.pixel_hash = hash;
    meta.width = width;
    meta.height = height;
    meta.source = ScreenshotSource::Folder;
    meta.file_name = file_name;
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->pending.push_back(
            Impl::PendingEntry{std::move(meta), thumbnail, impl->generation.load()});
    }
    impl->Post();
}

bool ScreenshotStore::ApplyPendingResults() {
    std::vector<Impl::PendingEntry> pending;
    std::vector<Impl::ReadyImage> thumbs;
    std::vector<Impl::ReadyImage> previews;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        pending.swap(impl_->pending);
        thumbs.swap(impl_->thumbs);
        previews.swap(impl_->previews);
    }

    bool changed = false;
    // 只有条目集合变化才需要重写索引；缩略图与预览解码不得触发磁盘写入
    bool entries_changed = false;
    const std::uint64_t generation = impl_->generation.load();
    for (auto& item : pending) {
        if (item.meta.pixel_hash == 0 || item.meta.file_name.empty()) {
            continue;
        }
        if (item.generation != generation) {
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
    for (auto& preview : previews) {
        ScreenshotEntry* entry = Find(preview.id);
        if (entry == nullptr) {
            requested_previews_.erase(preview.id);
            continue;
        }
        entry->preview = std::move(preview.image);
        // 解码失败同样标记为已尝试，避免每次打开都重复解码
        entry->preview_loaded = true;
        requested_previews_.erase(preview.id);
        changed = true;
    }
    // 只允许当前预览条目保留全幅图；其余条目即使解码完成也立即释放
    for (auto& entry : entries_) {
        if (entry.meta.id != active_preview_id_ && entry.preview) {
            entry.preview.reset();
            entry.preview_loaded = false;
        }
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
        if (entry.thumbnail_loaded || entry.meta.id == 0) {
            continue;
        }
        if (!requested_thumbs_.insert(entry.meta.id).second) {
            continue;
        }
        auto impl = impl_;
        const std::uint64_t id = entry.meta.id;
        const std::wstring path = root_ + L"\\" + entry.meta.file_name;
        if (!impl->job->SubmitCommand([impl, id, path]() {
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

void ScreenshotStore::RequestPreview(std::uint64_t id) {
    active_preview_id_ = id;
    if (!started_.load()) {
        return;
    }
    ScreenshotEntry* entry = Find(id);
    if (entry == nullptr || entry->preview_loaded) {
        return;
    }
    // 预览是单张全幅图：同时只保留当前一张，避免逐张预览把常驻内存推高
    for (auto& other : entries_) {
        if (other.meta.id == id) {
            continue;
        }
        other.preview.reset();
        other.preview_loaded = false;
        requested_previews_.erase(other.meta.id);
    }
    if (!requested_previews_.insert(id).second) {
        return;
    }
    auto impl = impl_;
    const std::wstring path = root_ + L"\\" + entry->meta.file_name;
    if (!impl->job->SubmitCommand([impl, id, path]() {
            Impl::ReadyImage ready;
            ready.id = id;
            ready.image = image::DecodeFile(path, kPreviewMax);
            {
                std::lock_guard<std::mutex> lock(impl->mutex);
                impl->previews.push_back(std::move(ready));
            }
            impl->Post();
        })) {
        requested_previews_.erase(id);
    }
}

bool ScreenshotStore::Copy(std::uint64_t id) {
    for (const auto& entry : entries_) {
        if (entry.meta.id != id) {
            continue;
        }
        auto impl = impl_;
        const std::wstring path = root_ + L"\\" + entry.meta.file_name;
        return impl->job->SubmitCommand([impl, id, path]() {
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

void ScreenshotStore::ReleasePreviews() {
    active_preview_id_ = 0;
    for (auto& entry : entries_) {
        entry.preview.reset();
        entry.preview_loaded = false;
    }
}

bool ScreenshotStore::Remove(std::uint64_t id) {
    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [id](const ScreenshotEntry& entry) {
                                        return entry.meta.id == id;
                                    });
    if (found == entries_.end()) {
        return false;
    }
    std::vector<std::wstring> removed;
    removed.push_back(root_ + L"\\" + found->meta.file_name);
    requested_thumbs_.erase(id);
    requested_previews_.erase(id);
    entries_.erase(found);
    DeleteFilesAsync(std::move(removed));
    SaveIndexAsync();
    ++revision_;
    ++structure_revision_;
    impl_->Post();
    return true;
}

void ScreenshotStore::Clear() {
    if (entries_.empty()) {
        return;
    }
    // 清空后，之前提交但尚未合并的入库结果全部作废
    impl_->generation.fetch_add(1);
    std::vector<std::wstring> removed;
    removed.reserve(entries_.size());
    for (const auto& entry : entries_) {
        removed.push_back(root_ + L"\\" + entry.meta.file_name);
    }
    requested_thumbs_.clear();
    requested_previews_.clear();
    entries_.clear();
    DeleteFilesAsync(std::move(removed));
    SaveIndexAsync();
    ++revision_;
    ++structure_revision_;
    impl_->Post();
}

void ScreenshotStore::Prune() {
    std::vector<std::wstring> removed;
    while (entries_.size() > kMaxEntries) {
        ScreenshotEntry& entry = entries_.back();
        removed.push_back(root_ + L"\\" + entry.meta.file_name);
        requested_thumbs_.erase(entry.meta.id);
        requested_previews_.erase(entry.meta.id);
        entries_.pop_back();
    }
    DeleteFilesAsync(std::move(removed));
}

void ScreenshotStore::CleanupOrphanFiles() {
    std::set<std::wstring> referenced;
    for (const auto& entry : entries_) {
        referenced.insert(root_ + L"\\" + entry.meta.file_name);
    }
    WIN32_FIND_DATAW data{};
    HANDLE find = FindFirstFileW((root_ + L"\\shot_*.png").c_str(), &data);
    if (find == INVALID_HANDLE_VALUE) {
        return;
    }
    do {
        if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            continue;
        }
        const std::wstring full = root_ + L"\\" + data.cFileName;
        if (referenced.find(full) == referenced.end()) {
            DeleteFileW(full.c_str());
        }
    } while (FindNextFileW(find, &data));
    FindClose(find);
}

std::vector<std::wstring> ScreenshotStore::BuildIndexLines() const {
    std::vector<ScreenshotMeta> metas;
    metas.reserve(entries_.size());
    for (const auto& entry : entries_) {
        metas.push_back(entry.meta);
    }
    return SerializeScreenshotIndex(metas);
}

void ScreenshotStore::SaveIndex() {
    if (index_path_.empty()) {
        return;
    }
    store::WriteLines(index_path_, BuildIndexLines());
}

void ScreenshotStore::SaveIndexAsync() {
    if (!index_ready_ || index_path_.empty() || !impl_->job) {
        return;
    }
    std::vector<std::wstring> lines = BuildIndexLines();
    auto impl = impl_;
    {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->pending_index = std::move(lines);
        if (impl->index_queued) {
            return;
        }
        impl->index_queued = true;
    }
    if (!impl->job->SubmitCommand([impl]() {
            try {
                for (;;) {
                    std::vector<std::wstring> batch;
                    {
                        std::lock_guard<std::mutex> lock(impl->mutex);
                        if (impl->pending_index.empty()) {
                            impl->index_queued = false;
                            return;
                        }
                        batch.swap(impl->pending_index);
                    }
                    store::WriteLines(impl->index_path, batch);
                }
            } catch (...) {
                // 写盘异常必须复位排队标记，否则后续保存会被永久拦截；
                // 丢失的批次会在下一次保存时以完整快照重建
                Log::Warn("截图索引写入异常，等待下一次保存重试");
                std::lock_guard<std::mutex> lock(impl->mutex);
                impl->index_queued = false;
            }
        })) {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->index_queued = false;
    }
}

void ScreenshotStore::DeleteFilesAsync(std::vector<std::wstring> paths) {
    if (paths.empty() || !impl_ || !impl_->job) {
        return;
    }
    std::vector<std::wstring> fallback = paths;
    if (!impl_->job->SubmitCommand([paths = std::move(paths)]() {
            for (const auto& path : paths) {
                DeleteFileW(path.c_str());
            }
        })) {
        // 队列已满或已停止：同步删除少量本地文件，避免留下孤儿
        for (const auto& path : fallback) {
            DeleteFileW(path.c_str());
        }
    }
}

}  // namespace gw
