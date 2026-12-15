#include "platform/clipboard_history.h"

#include "app/messages.h"
#include "platform/async_job.h"
#include "platform/clipboard_marker.h"
#include "platform/image_decode.h"
#include "platform/log.h"
#include "platform/store_format.h"
#include "platform/win_util.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

namespace gw {
namespace {

constexpr const wchar_t* kHeader = kClipboardIndexHeader;
constexpr size_t kMaxEntries = 50;
constexpr int kThumbnailMax = 320;
constexpr int kPreviewLimit = 240;
// 单条剪贴板负载的硬上限：只用于拒绝异常巨型负载保护进程内存，不假设真实内容尺寸
constexpr size_t kMaxPayloadBytes = 256ull * 1024ull * 1024ull;

std::uint64_t Fnv1a(const void* data, size_t size, std::uint64_t seed = 1469598103934665603ull) {
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint64_t hash = seed;
    for (size_t i = 0; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

std::uint64_t HashText(const std::wstring& text) {
    return Fnv1a(text.data(), text.size() * sizeof(wchar_t));
}

std::uint64_t HashFiles(const std::vector<std::wstring>& files) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const auto& file : files) {
        std::wstring lower = file;
        if (!lower.empty()) {
            CharLowerBuffW(lower.data(), static_cast<DWORD>(lower.size()));
        }
        hash = Fnv1a(lower.data(), lower.size() * sizeof(wchar_t), hash);
    }
    return hash;
}

std::uint64_t NowUnixMs() {
    FILETIME file_time{};
    GetSystemTimePreciseAsFileTime(&file_time);
    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    return value.QuadPart / 10000ull - 11644473600000ull;
}

bool IsBlank(wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == 0x3000;
}

// 界面线程只做有界判空，完整预览折叠在后台完成
bool HasVisibleText(const std::wstring& text) {
    const size_t limit = std::min<size_t>(text.size(), 1024);
    for (size_t i = 0; i < limit; ++i) {
        if (!IsBlank(text[i])) {
            return true;
        }
    }
    return text.size() > limit;
}

std::wstring CollapsePreview(const std::wstring& text) {
    std::wstring result;
    result.reserve(std::min(text.size(), static_cast<size_t>(kPreviewLimit) + 8));
    bool pending_space = false;
    for (const wchar_t ch : text) {
        if (IsBlank(ch)) {
            pending_space = !result.empty();
            continue;
        }
        if (pending_space) {
            result.push_back(L' ');
            pending_space = false;
        }
        result.push_back(ch);
        if (result.size() >= kPreviewLimit) {
            break;
        }
    }
    return result;
}

std::wstring BaseName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// 剪贴板所有者进程映像名：截屏工具（Snipping Tool / Snip & Sketch）据此被识别。
// 只在首次捕获图片时查询一次，开销有界。
std::wstring ClipboardOwnerProcessName() {
    const HWND owner = GetClipboardOwner();
    if (owner == nullptr) {
        return {};
    }
    DWORD process_id = 0;
    GetWindowThreadProcessId(owner, &process_id);
    if (process_id == 0) {
        return {};
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (process == nullptr) {
        return {};
    }
    wchar_t buffer[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool queried = QueryFullProcessImageNameW(process, 0, buffer, &size) != FALSE;
    CloseHandle(process);
    return queried ? BaseName(std::wstring(buffer, size)) : std::wstring();
}

// 剪贴板所有者窗口类名：系统截图经剪贴板服务窗口（CLIPBRDWNDCLASS）写入，
// 普通应用复制图片时所有者是应用自己的窗口类。
std::wstring ClipboardOwnerClassName() {
    const HWND owner = GetClipboardOwner();
    if (owner == nullptr) {
        return {};
    }
    wchar_t buffer[128]{};
    const int length = GetClassNameW(owner, buffer, 128);
    return length > 0 ? std::wstring(buffer, static_cast<size_t>(length)) : std::wstring();
}

std::wstring FilesPreview(const std::vector<std::wstring>& files) {
    if (files.empty()) {
        return L"文件";
    }
    std::wstring preview = BaseName(files.front());
    if (files.size() > 1) {
        preview += L" 等 " + std::to_wstring(files.size()) + L" 个文件";
    }
    return preview;
}

UINT ClipboardFormat(const wchar_t* name) {
    static std::mutex mutex;
    static std::map<std::wstring, UINT> formats;
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = formats.find(name);
    if (found != formats.end()) {
        return found->second;
    }
    const UINT format = RegisterClipboardFormatW(name);
    formats.emplace(name, format);
    return format;
}

bool CanIncludeContent() {
    if (IsClipboardFormatAvailable(
            ClipboardFormat(L"ExcludeClipboardContentFromMonitorProcessing"))) {
        return false;
    }
    if (IsClipboardFormatAvailable(ClipboardFormat(L"Clipboard Viewer Ignore"))) {
        return false;
    }
    if (IsClipboardFormatAvailable(ClipboardFormat(L"CanIncludeInClipboardHistory"))) {
        HANDLE handle = GetClipboardData(ClipboardFormat(L"CanIncludeInClipboardHistory"));
        if (handle != nullptr) {
            // 该格式由其它进程写入，必须先确认块大小足够容纳 DWORD
            if (GlobalSize(handle) < sizeof(DWORD)) {
                return false;
            }
            const auto* value = static_cast<const DWORD*>(GlobalLock(handle));
            if (value != nullptr) {
                const bool allowed = *value != 0;
                GlobalUnlock(handle);
                return allowed;
            }
        }
    }
    return true;
}

bool ReadAllBytes(const std::wstring& path, std::vector<std::uint8_t>* out) {
    if (out == nullptr) {
        return false;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(file, &size) || size.QuadPart <= 0 ||
        size.QuadPart > static_cast<LONGLONG>(kMaxPayloadBytes)) {
        CloseHandle(file);
        return false;
    }
    out->resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    const bool ok = ReadFile(file, out->data(), static_cast<DWORD>(out->size()), &read, nullptr) &&
                    read == out->size();
    CloseHandle(file);
    if (!ok) {
        out->clear();
    }
    return ok;
}

bool WriteAllBytes(const std::wstring& path, const void* data, size_t size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    DWORD written = 0;
    const bool ok = WriteFile(file, data, static_cast<DWORD>(size), &written, nullptr) != FALSE &&
                    written == size;
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(path.c_str());
    }
    return ok;
}

// 索引无法解析时先备份：保留现场用于排查，避免后续重建直接覆盖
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
        Log::Warn("剪贴板索引无法解析，已备份: " + WideToUtf8(backup));
    } else {
        Log::Warn("剪贴板索引无法解析且备份失败: " + WideToUtf8(path));
    }
}

bool BuildDropFilesBuffer(const std::vector<std::wstring>& files,
                          std::vector<std::uint8_t>* out) {
    if (out == nullptr) {
        return false;
    }
    size_t characters = 1;
    for (const auto& file : files) {
        characters += file.size() + 1;
    }
    const size_t header = sizeof(DROPFILES);
    out->assign(header + characters * sizeof(wchar_t), 0);
    auto* drop = reinterpret_cast<DROPFILES*>(out->data());
    drop->pFiles = static_cast<DWORD>(header);
    drop->fWide = TRUE;
    wchar_t* target = reinterpret_cast<wchar_t*>(out->data() + header);
    for (const auto& file : files) {
        std::memcpy(target, file.c_str(), (file.size() + 1) * sizeof(wchar_t));
        target += file.size() + 1;
    }
    return true;
}

struct ClipboardBlock {
    UINT format{0};
    HGLOBAL memory{nullptr};
};

bool AddClipboardBlock(UINT format,
                       const void* data,
                       size_t size,
                       std::vector<ClipboardBlock>* blocks) {
    if (blocks == nullptr || (data == nullptr && size != 0)) {
        return false;
    }
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size == 0 ? 1 : size);
    if (memory == nullptr) {
        return false;
    }
    void* target = GlobalLock(memory);
    if (target == nullptr) {
        GlobalFree(memory);
        return false;
    }
    if (size != 0) {
        std::memcpy(target, data, size);
    }
    GlobalUnlock(memory);
    blocks->push_back(ClipboardBlock{format, memory});
    return true;
}

void FreeClipboardBlocks(std::vector<ClipboardBlock>* blocks) {
    if (blocks == nullptr) {
        return;
    }
    for (auto& block : *blocks) {
        if (block.memory != nullptr) {
            GlobalFree(block.memory);
        }
    }
    blocks->clear();
}

// 全部介质在触碰剪贴板之前准备好：任何失败都不会破坏用户原有内容
bool PrepareClipboardBlocks(const ClipEntry& entry,
                            const std::wstring& cached_text,
                            std::vector<ClipboardBlock>* blocks) {
    switch (entry.kind) {
        case ClipKind::Text: {
            std::wstring text = cached_text;
            if (text.empty() && !entry.payload_path.empty()) {
                std::vector<std::uint8_t> bytes;
                if (ReadAllBytes(entry.payload_path, &bytes)) {
                    text = Utf8ToWide(std::string(
                        reinterpret_cast<const char*>(bytes.data()), bytes.size()));
                }
            }
            if (text.empty()) {
                return false;
            }
            return AddClipboardBlock(CF_UNICODETEXT, text.c_str(),
                                     (text.size() + 1) * sizeof(wchar_t), blocks);
        }
        case ClipKind::Files: {
            std::vector<std::uint8_t> buffer;
            if (!BuildDropFilesBuffer(entry.files, &buffer)) {
                return false;
            }
            return AddClipboardBlock(CF_HDROP, buffer.data(), buffer.size(), blocks);
        }
        case ClipKind::Image: {
            std::vector<std::uint8_t> dib;
            if (!image::PngFileToDibBytes(entry.payload_path, &dib)) {
                return false;
            }
            return AddClipboardBlock(CF_DIB, dib.data(), dib.size(), blocks);
        }
    }
    return false;
}

bool WritePreparedClipboard(std::vector<ClipboardBlock>* blocks) {
    bool written = false;
    for (int attempt = 0; attempt < 3 && !written; ++attempt) {
        if (!OpenClipboard(nullptr)) {
            // 其它进程短暂占用：只对打开失败重试
            Sleep(20);
            continue;
        }
        EmptyClipboard();
        // 标记仅用于避免自身再次捕获，写入失败不影响正文
        clipboard::MarkOwnCopy();
        written = true;
        for (auto& block : *blocks) {
            if (SetClipboardData(block.format, block.memory) == nullptr) {
                written = false;
                break;
            }
            block.memory = nullptr;
        }
        CloseClipboard();
        // 已经清空过剪贴板：不再重试，避免反复破坏用户内容
        break;
    }
    FreeClipboardBlocks(blocks);
    return written;
}

}  // namespace

struct ClipboardHistory::Impl {
    struct Captured {
        std::uint64_t id{0};
        std::uint64_t hash{0};
        std::uint64_t captured_ms{0};
        std::uint64_t generation{0};
        ClipKind kind{ClipKind::Text};
        std::wstring preview;
        std::wstring payload_path;
        std::wstring text;
        ImageRef thumbnail;
    };

    struct ReadyThumb {
        std::uint64_t id{0};
        ImageRef image;
    };

    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};
    std::mutex mutex;
    std::vector<Captured> captures;
    std::vector<ReadyThumb> thumbs;
    std::wstring index_path;
    std::vector<std::wstring> pending_index;
    bool index_queued{false};
    // 界面线程持有：供本次会话直接复制文本，避免落盘与读取竞态
    std::map<std::uint64_t, std::wstring> text_cache;
    // 复制写回的真实结果：工作线程写入并投递消息，界面线程取走后再给反馈
    std::mutex result_mutex;
    std::vector<ClipCopyResult> copy_results;

    void PushCapture(Captured capture) {
        std::lock_guard<std::mutex> lock(mutex);
        captures.push_back(std::move(capture));
    }

    void PushThumb(ReadyThumb thumb) {
        std::lock_guard<std::mutex> lock(mutex);
        thumbs.push_back(std::move(thumb));
    }
};

ClipboardHistory::ClipboardHistory() : impl_(std::make_shared<Impl>()) {}

ClipboardHistory::~ClipboardHistory() {
    Stop();
}

std::uint64_t ClipboardHistory::NextId() {
    return next_id_++;
}

bool ClipboardHistory::Start(HWND notify, const std::wstring& root) {
    if (started_) {
        return true;
    }
    notify_ = notify;
    root_ = root + L"\\clipboard";
    index_path_ = root_ + L"\\index.txt";
    impl_->index_path = index_path_;
    if (!EnsureDirectory(root_)) {
        Log::Warn("剪贴板目录创建失败");
        return false;
    }

    const auto index = store::ReadLines(index_path_);
    const bool index_ok =
        index.status == store::ReadStatus::Ok && index.lines.front() == kHeader;
    if (index_ok) {
        const auto& lines = index.lines;
        for (size_t i = 1; i < lines.size(); ++i) {
            // 编解码由纯数据层统一负责：格式细节不在服务里重复实现
            ClipIndexEntry parsed;
            if (!ParseClipboardIndexLine(lines[i], &parsed)) {
                continue;
            }
            ClipEntry entry;
            entry.id = parsed.id;
            entry.kind = parsed.kind;
            entry.timestamp_ms = parsed.timestamp_ms;
            entry.content_hash = parsed.content_hash;
            entry.payload_path = std::move(parsed.payload_path);
            entry.preview = std::move(parsed.preview);
            entry.files = std::move(parsed.files);
            next_id_ = std::max(next_id_, entry.id + 1);
            entries_.push_back(std::move(entry));
        }
    } else if (index.status == store::ReadStatus::Malformed ||
               (index.status == store::ReadStatus::Ok && index.lines.front() != kHeader)) {
        // 索引存在但内容损坏：先备份现场再重建；缺失与读取失败都不备份
        BackupUnreadableIndex(index_path_);
    }

    started_ = true;
    // 只有索引完整可用时才做修剪与孤儿回收：索引缺失或读取失败时条目集合未知，
    // 此时删除“未被引用”的负载等于销毁用户数据。
    if (index_ok) {
        Prune();
        CleanupOrphanPayloads();
    }
    AddClipboardFormatListener(notify_);
    RequestThumbnails();
    Log::Info("剪贴板历史已启动 entries=" + std::to_string(entries_.size()));
    return true;
}

void ClipboardHistory::Stop() {
    RequestStop();
    WaitStopped(2000);
}

void ClipboardHistory::SetImageObserver(ClipImageObserver observer) {
    image_observer_ = std::move(observer);
}

void ClipboardHistory::RequestStop() {
    if (started_) {
        started_ = false;
        if (notify_ != nullptr) {
            RemoveClipboardFormatListener(notify_);
            KillTimer(notify_, kClipboardRetryTimer);
        }
        pending_retry_ = false;
    }
    if (impl_ && impl_->job) {
        impl_->job->RequestStop();
    }
}

void ClipboardHistory::WaitStopped(unsigned timeout_ms) {
    if (impl_ && impl_->job) {
        impl_->job->JoinFor(timeout_ms);
    }
    // 退出路径允许一次同步最终快照，保证索引与已落盘内容一致
    SaveIndex();
}

void ClipboardHistory::OnClipboardUpdate() {
    if (!started_) {
        return;
    }
    Capture();
}

void ClipboardHistory::RetryPending() {
    if (!pending_retry_) {
        return;
    }
    pending_retry_ = false;
    if (notify_ != nullptr) {
        KillTimer(notify_, kClipboardRetryTimer);
    }
    Capture();
}

void ClipboardHistory::Capture() {
    if (!OpenClipboard(notify_)) {
        // 其他进程短暂占用剪贴板：交给宿主窗口的定时器重试，界面线程不等待
        pending_retry_ = true;
        if (notify_ != nullptr) {
            SetTimer(notify_, kClipboardRetryTimer, 90, nullptr);
        }
        return;
    }
    if (pending_retry_) {
        pending_retry_ = false;
        if (notify_ != nullptr) {
            KillTimer(notify_, kClipboardRetryTimer);
        }
    }
    if (!CanIncludeContent() || clipboard::HasOwnCopyMarker()) {
        CloseClipboard();
        return;
    }
    CaptureFiles() || CaptureText() || CaptureImage();
    CloseClipboard();
}

bool ClipboardHistory::CaptureFiles() {
    if (!IsClipboardFormatAvailable(CF_HDROP)) {
        return false;
    }
    HANDLE handle = GetClipboardData(CF_HDROP);
    if (handle == nullptr) {
        return false;
    }
    HDROP drop = static_cast<HDROP>(handle);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    if (count == 0) {
        return false;
    }
    std::vector<std::wstring> files;
    files.reserve(count);
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        if (length == 0) {
            continue;
        }
        std::wstring path(length + 1, L'\0');
        const UINT copied = DragQueryFileW(drop, i, path.data(), length + 1);
        path.resize(copied);
        if (!path.empty()) {
            files.push_back(std::move(path));
        }
    }
    if (files.empty()) {
        return false;
    }
    const std::uint64_t hash = HashFiles(files);
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].kind == ClipKind::Files && entries_[i].content_hash == hash) {
            ClipEntry entry = std::move(entries_[i]);
            entries_.erase(entries_.begin() + i);
            entry.timestamp_ms = NowUnixMs();
            entries_.insert(entries_.begin(), std::move(entry));
            SaveIndexAsync();
            revision_++;
            Notify();
            return true;
        }
    }
    ClipEntry entry;
    entry.id = NextId();
    entry.kind = ClipKind::Files;
    entry.timestamp_ms = NowUnixMs();
    entry.content_hash = hash;
    entry.files = files;
    entry.preview = FilesPreview(files);
    entry.thumbnail_loaded = true;
    entries_.insert(entries_.begin(), std::move(entry));
    Prune();
    SaveIndexAsync();
    revision_++;
    Notify();
    return true;
}

bool ClipboardHistory::CaptureText() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        return false;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    if (handle == nullptr) {
        return false;
    }
    const auto* text_pointer = static_cast<const wchar_t*>(GlobalLock(handle));
    if (text_pointer == nullptr) {
        return false;
    }
    const size_t capacity = GlobalSize(handle) / sizeof(wchar_t);
    std::wstring text(text_pointer, wcsnlen(text_pointer, capacity));
    GlobalUnlock(handle);
    if (text.empty() || !HasVisibleText(text)) {
        return false;
    }
    const std::uint64_t id = NextId();
    const std::wstring path = root_ + L"\\txt_" + std::to_wstring(id) + L".txt";
    const std::uint64_t captured_ms = NowUnixMs();
    const std::uint64_t generation = capture_generation_;
    auto impl = impl_;
    HWND notify = notify_;
    const bool submitted = impl->job->SubmitCommand(
        [impl, notify, id, path, payload = std::move(text), captured_ms, generation]() {
            const std::string utf8 = WideToUtf8(payload);
            if (utf8.empty() || !WriteAllBytes(path, utf8.data(), utf8.size())) {
                Log::Warn("剪贴板文本持久化失败");
                DeleteFileW(path.c_str());
                return;
            }
            Impl::Captured captured;
            captured.id = id;
            captured.hash = HashText(payload);
            captured.captured_ms = captured_ms;
            captured.generation = generation;
            captured.kind = ClipKind::Text;
            captured.preview = CollapsePreview(payload);
            captured.payload_path = path;
            captured.text = std::move(payload);
            impl->PushCapture(std::move(captured));
            if (notify != nullptr) {
                PostMessageW(notify, msg::kClipboardChanged, 0, 0);
            }
        });
    if (!submitted) {
        Log::Warn("剪贴板文本任务被丢弃（队列已满）");
        return false;
    }
    return true;
}

bool ClipboardHistory::CaptureImage() {
    UINT format = CF_DIB;
    if (!IsClipboardFormatAvailable(CF_DIB) && IsClipboardFormatAvailable(CF_DIBV5)) {
        format = CF_DIBV5;
    }
    if (!IsClipboardFormatAvailable(format)) {
        return CaptureImagePng();
    }
    HANDLE handle = GetClipboardData(format);
    if (handle == nullptr) {
        return CaptureImagePng();
    }
    const SIZE_T size = GlobalSize(handle);
    if (size <= sizeof(BITMAPINFOHEADER) || size > kMaxPayloadBytes) {
        return CaptureImagePng();
    }
    const auto* data = static_cast<const std::uint8_t*>(GlobalLock(handle));
    if (data == nullptr) {
        return false;
    }
    const auto* header = reinterpret_cast<const BITMAPINFOHEADER*>(data);
    if (header->biCompression != BI_RGB ||
        (header->biBitCount != 24 && header->biBitCount != 32) || header->biWidth <= 0 ||
        header->biHeight == 0) {
        GlobalUnlock(handle);
        // 无法直读的 DIB 交给 PNG 通道：截屏工具通常同时提供无损 PNG
        return CaptureImagePng();
    }
    std::vector<std::uint8_t> dib(data, data + size);
    GlobalUnlock(handle);
    // 所有者进程与窗口类只在真正读到图片时查询：文本与文件捕获不承担该开销
    const std::wstring producer = ClipboardOwnerProcessName();
    const std::wstring owner_class = ClipboardOwnerClassName();

    const std::uint64_t id = NextId();
    const std::wstring path = root_ + L"\\img_" + std::to_wstring(id) + L".png";
    const std::uint64_t captured_ms = NowUnixMs();
    const std::uint64_t generation = capture_generation_;
    ClipImageObserver observer = image_observer_;
    auto impl = impl_;
    HWND notify = notify_;
    const bool submitted = impl->job->SubmitCommand(
        [impl, notify, id, path, payload = std::move(dib), captured_ms, generation, producer,
         owner_class, observer]() {
            if (!image::SavePngFromDib(path, payload.data(), payload.size())) {
                Log::Warn("剪贴板图片保存失败");
                DeleteFileW(path.c_str());
                return;
            }
            const auto* header = reinterpret_cast<const BITMAPINFOHEADER*>(payload.data());
            const long long width = header->biWidth;
            const long long height = std::llabs(static_cast<long long>(header->biHeight));
            Impl::Captured captured;
            captured.id = id;
            captured.hash = Fnv1a(payload.data(), payload.size());
            captured.captured_ms = captured_ms;
            captured.generation = generation;
            captured.kind = ClipKind::Image;
            captured.payload_path = path;
            captured.preview = L"图片 " + std::to_wstring(width) + L" × " +
                               std::to_wstring(height);
            captured.thumbnail = image::DecodeFile(path, kThumbnailMax);
            if (observer && captured.thumbnail) {
                // 观察者在当前工作线程同步固定负载，之后剪贴板条目可被安全淘汰
                ClipImageCapture observation;
                observation.payload_path = path;
                observation.producer_exe = producer;
                observation.owner_class = owner_class;
                observation.thumbnail = captured.thumbnail;
                observation.pixel_hash = HashImagePixels(*captured.thumbnail);
                observation.captured_ms = captured_ms;
                observation.width = static_cast<int>(width);
                observation.height = static_cast<int>(height);
                observer(observation);
            }
            impl->PushCapture(std::move(captured));
            if (notify != nullptr) {
                PostMessageW(notify, msg::kClipboardChanged, 0, 0);
            }
        });
    if (!submitted) {
        Log::Warn("剪贴板图片任务被丢弃（队列已满）");
        return false;
    }
    return true;
}

bool ClipboardHistory::CaptureImagePng() {
    const UINT format = ClipboardFormat(L"PNG");
    if (format == 0 || !IsClipboardFormatAvailable(format)) {
        return false;
    }
    HANDLE handle = GetClipboardData(format);
    if (handle == nullptr) {
        return false;
    }
    const SIZE_T size = GlobalSize(handle);
    if (size == 0 || size > kMaxPayloadBytes) {
        return false;
    }
    const auto* data = static_cast<const std::uint8_t*>(GlobalLock(handle));
    if (data == nullptr) {
        return false;
    }
    std::vector<std::uint8_t> bytes(data, data + size);
    GlobalUnlock(handle);
    const std::wstring producer = ClipboardOwnerProcessName();
    const std::wstring owner_class = ClipboardOwnerClassName();

    const std::uint64_t id = NextId();
    const std::wstring path = root_ + L"\\img_" + std::to_wstring(id) + L".png";
    const std::uint64_t captured_ms = NowUnixMs();
    const std::uint64_t generation = capture_generation_;
    ClipImageObserver observer = image_observer_;
    auto impl = impl_;
    HWND notify = notify_;
    const bool submitted = impl->job->SubmitCommand(
        [impl, notify, id, path, payload = std::move(bytes), captured_ms, generation, producer,
         owner_class, observer]() {
            if (!WriteAllBytes(path, payload.data(), payload.size())) {
                Log::Warn("剪贴板 PNG 保存失败");
                DeleteFileW(path.c_str());
                return;
            }
            ImageRef thumbnail = image::DecodeFile(path, kThumbnailMax);
            if (!thumbnail) {
                Log::Warn("剪贴板 PNG 解码失败");
                DeleteFileW(path.c_str());
                return;
            }
            int width = thumbnail->width;
            int height = thumbnail->height;
            image::ReadFileSize(path, &width, &height);
            Impl::Captured captured;
            captured.id = id;
            captured.hash = Fnv1a(payload.data(), payload.size());
            captured.captured_ms = captured_ms;
            captured.generation = generation;
            captured.kind = ClipKind::Image;
            captured.payload_path = path;
            captured.preview = L"图片 " + std::to_wstring(width) + L" × " +
                               std::to_wstring(height);
            captured.thumbnail = thumbnail;
            if (observer) {
                ClipImageCapture observation;
                observation.payload_path = path;
                observation.producer_exe = producer;
                observation.owner_class = owner_class;
                observation.thumbnail = thumbnail;
                observation.pixel_hash = HashImagePixels(*thumbnail);
                observation.captured_ms = captured_ms;
                observation.width = width;
                observation.height = height;
                observer(observation);
            }
            impl->PushCapture(std::move(captured));
            if (notify != nullptr) {
                PostMessageW(notify, msg::kClipboardChanged, 0, 0);
            }
        });
    if (!submitted) {
        Log::Warn("剪贴板 PNG 任务被丢弃（队列已满）");
        return false;
    }
    return true;
}

bool ClipboardHistory::ApplyPendingResults() {
    std::vector<Impl::Captured> captures;
    std::vector<Impl::ReadyThumb> thumbs;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        captures.swap(impl_->captures);
        thumbs.swap(impl_->thumbs);
    }
    bool changed = false;
    for (auto& capture : captures) {
        if (capture.generation != capture_generation_ || capture.preview.empty()) {
            DeletePayloadsAsync({capture.payload_path});
            continue;
        }
        auto existing = std::find_if(entries_.begin(), entries_.end(),
                                     [&](const ClipEntry& entry) {
                                         return entry.kind == capture.kind &&
                                                entry.content_hash == capture.hash;
                                     });
        if (existing != entries_.end()) {
            // 内容重复：丢弃新落盘文件，原条目置顶并刷新时间
            DeletePayloadsAsync({capture.payload_path});
            ClipEntry moved = std::move(*existing);
            entries_.erase(existing);
            moved.timestamp_ms = capture.captured_ms;
            moved.preview = capture.preview;
            if (capture.kind == ClipKind::Text && !capture.text.empty()) {
                impl_->text_cache[moved.id] = capture.text;
            }
            if (capture.kind == ClipKind::Image && capture.thumbnail) {
                moved.thumbnail = capture.thumbnail;
                moved.thumbnail_loaded = true;
            }
            entries_.insert(entries_.begin(), std::move(moved));
            changed = true;
            continue;
        }
        ClipEntry entry;
        entry.id = capture.id;
        entry.kind = capture.kind;
        entry.timestamp_ms = capture.captured_ms;
        entry.content_hash = capture.hash;
        entry.preview = capture.preview;
        entry.payload_path = capture.payload_path;
        entry.thumbnail = capture.thumbnail;
        entry.thumbnail_loaded = true;
        entries_.insert(entries_.begin(), std::move(entry));
        if (capture.kind == ClipKind::Text && !capture.text.empty()) {
            impl_->text_cache[capture.id] = capture.text;
        }
        changed = true;
    }
    for (auto& thumb : thumbs) {
        for (auto& entry : entries_) {
            if (entry.id != thumb.id) {
                continue;
            }
            entry.thumbnail = std::move(thumb.image);
            // 加载失败同样标记为已尝试，避免每次展开都重复解码
            entry.thumbnail_loaded = true;
            requested_thumbs_.erase(entry.id);
            changed = true;
            break;
        }
    }
    if (changed) {
        Prune();
        SaveIndexAsync();
        revision_++;
    }
    return changed;
}

void ClipboardHistory::RequestThumbnails() {
    for (auto& entry : entries_) {
        if (entry.kind != ClipKind::Image || entry.thumbnail_loaded) {
            continue;
        }
        if (!requested_thumbs_.insert(entry.id).second) {
            continue;
        }
        auto impl = impl_;
        HWND notify = notify_;
        const std::uint64_t id = entry.id;
        const std::wstring path = entry.payload_path;
        if (!impl->job->SubmitCommand([impl, notify, id, path]() {
                Impl::ReadyThumb thumb;
                thumb.id = id;
                thumb.image = image::DecodeFile(path, kThumbnailMax);
                impl->PushThumb(std::move(thumb));
                if (notify != nullptr) {
                    PostMessageW(notify, msg::kClipboardChanged, 0, 0);
                }
            })) {
            // 队列已满：撤销占位，下一次请求继续
            requested_thumbs_.erase(id);
            return;
        }
    }
}

void ClipboardHistory::Prune() {
    std::vector<std::wstring> removed;
    while (entries_.size() > kMaxEntries) {
        ClipEntry& entry = entries_.back();
        if (!entry.payload_path.empty()) {
            removed.push_back(entry.payload_path);
        }
        impl_->text_cache.erase(entry.id);
        requested_thumbs_.erase(entry.id);
        entries_.pop_back();
    }
    DeletePayloadsAsync(std::move(removed));
}

void ClipboardHistory::CleanupOrphanPayloads() {
    std::set<std::wstring> referenced;
    for (const auto& entry : entries_) {
        if (!entry.payload_path.empty()) {
            referenced.insert(entry.payload_path);
        }
    }
    const wchar_t* patterns[] = {L"\\txt_*.txt", L"\\img_*.png"};
    for (const wchar_t* pattern : patterns) {
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((root_ + pattern).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            continue;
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
}

std::vector<std::wstring> ClipboardHistory::BuildIndexLines() const {
    // 编解码与索引头由纯数据层统一给出，服务只负责把运行期条目映射为持久化契约
    std::vector<ClipIndexEntry> metas;
    metas.reserve(entries_.size());
    for (const auto& entry : entries_) {
        ClipIndexEntry meta;
        meta.id = entry.id;
        meta.kind = entry.kind;
        meta.timestamp_ms = entry.timestamp_ms;
        meta.content_hash = entry.content_hash;
        meta.payload_path = entry.payload_path;
        meta.preview = entry.preview;
        meta.files = entry.files;
        metas.push_back(std::move(meta));
    }
    return SerializeClipboardIndex(metas);
}

void ClipboardHistory::SaveIndex() {
    if (index_path_.empty()) {
        return;
    }
    store::WriteLines(index_path_, BuildIndexLines());
}

void ClipboardHistory::SaveIndexAsync() {
    if (index_path_.empty() || !impl_->job) {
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
                try {
                    store::WriteLines(impl->index_path, batch);
                } catch (...) {
                    Log::Warn("剪贴板索引写入异常");
                }
            }
        })) {
        std::lock_guard<std::mutex> lock(impl->mutex);
        impl->index_queued = false;
    }
}

void ClipboardHistory::DeletePayloadsAsync(std::vector<std::wstring> paths) {
    if (paths.empty()) {
        return;
    }
    auto job = impl_ ? impl_->job.get() : nullptr;
    if (job == nullptr) {
        return;
    }
    std::vector<std::wstring> fallback = paths;
    if (!job->SubmitCommand([paths = std::move(paths)]() {
            for (const auto& path : paths) {
                DeleteFileW(path.c_str());
            }
        })) {
        // 队列已满：同步删除避免磁盘残留孤儿文件（仅本地少量文件，代价可控）
        for (const auto& path : fallback) {
            DeleteFileW(path.c_str());
        }
    }
}

void ClipboardHistory::Notify() {
    if (notify_ != nullptr) {
        PostMessageW(notify_, msg::kClipboardChanged, 0, 0);
    }
}

bool ClipboardHistory::Copy(std::uint64_t id) {
    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [&](const ClipEntry& entry) { return entry.id == id; });
    if (found == entries_.end()) {
        return false;
    }
    ClipEntry entry = *found;
    std::wstring cached_text;
    if (entry.kind == ClipKind::Text) {
        const auto cached = impl_->text_cache.find(id);
        if (cached != impl_->text_cache.end()) {
            cached_text = cached->second;
        }
    }
    auto impl = impl_;
    const HWND notify = notify_;
    return impl->job->SubmitCommand([impl, entry, cached_text, notify]() {
        bool ok = false;
        std::vector<ClipboardBlock> blocks;
        if (!PrepareClipboardBlocks(entry, cached_text, &blocks)) {
            Log::Warn("剪贴板写入准备失败 id=" + std::to_string(entry.id));
        } else if (!WritePreparedClipboard(&blocks)) {
            Log::Warn("写入剪贴板失败 id=" + std::to_string(entry.id));
        } else {
            ok = true;
        }
        {
            std::lock_guard<std::mutex> lock(impl->result_mutex);
            impl->copy_results.push_back(ClipCopyResult{entry.id, ok});
            // 界面未及取走时只保留最近结果，避免长期运行下无限增长
            if (impl->copy_results.size() > 64) {
                impl->copy_results.erase(impl->copy_results.begin());
            }
        }
        if (notify != nullptr) {
            PostMessageW(notify, msg::kClipboardCopyDone, 0, 0);
        }
    });
}

std::vector<ClipCopyResult> ClipboardHistory::TakeCopyResults() {
    std::vector<ClipCopyResult> results;
    if (!impl_) {
        return results;
    }
    std::lock_guard<std::mutex> lock(impl_->result_mutex);
    results.swap(impl_->copy_results);
    return results;
}

bool ClipboardHistory::Remove(std::uint64_t id) {
    const auto found = std::find_if(entries_.begin(), entries_.end(),
                                    [&](const ClipEntry& entry) { return entry.id == id; });
    if (found == entries_.end()) {
        return false;
    }
    std::vector<std::wstring> removed;
    if (!found->payload_path.empty()) {
        removed.push_back(found->payload_path);
    }
    impl_->text_cache.erase(id);
    requested_thumbs_.erase(id);
    entries_.erase(found);
    DeletePayloadsAsync(std::move(removed));
    SaveIndexAsync();
    revision_++;
    Notify();
    return true;
}

void ClipboardHistory::Clear() {
    if (entries_.empty()) {
        return;
    }
    // 清空后，之前提交但尚未完成的后台捕获结果全部作废
    ++capture_generation_;
    std::vector<std::wstring> removed;
    for (const auto& entry : entries_) {
        if (!entry.payload_path.empty()) {
            removed.push_back(entry.payload_path);
        }
    }
    impl_->text_cache.clear();
    requested_thumbs_.clear();
    entries_.clear();
    DeletePayloadsAsync(std::move(removed));
    SaveIndexAsync();
    revision_++;
    Notify();
}

}  // namespace gw
