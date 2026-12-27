#include "platform/clipboard/clipboard_history.h"

#include "base/messages.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/clipboard/clipboard_internal.h"
#include "platform/capture/clipboard_marker.h"
#include "platform/dragdrop/drop_files.h"
#include "platform/imaging/image_decode.h"
#include "base/log.h"
#include "platform/storage/store_format.h"
#include "platform/storage/store_state.h"
#include "base/win_util.h"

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
using namespace clipboard_internal;

namespace {

constexpr const wchar_t* kHeader = kClipboardIndexHeader;
constexpr size_t kMaxEntries = 50;
constexpr int kPreviewLimit = 240;
// 单条剪贴板负载的硬上限：只用于拒绝异常巨型负载保护进程内存，不假设真实内容尺寸
constexpr size_t kMaxPayloadBytes = clipboard_internal::kMaxPayloadBytes;

bool IsAbsolutePayload(const std::wstring& path) {
    return path.size() >= 2 && path[1] == L':';
}

// 库内负载统一存相对文件名；旧索引中的库内绝对路径迁移为相对名。
// 库外绝对路径属于 legacy_path：保留原值用于读取，但绝不参与删除。
std::wstring NormalizePayloadName(const std::wstring& root, const std::wstring& stored) {
    if (stored.empty() || !IsAbsolutePayload(stored)) {
        return store::IsSafeFileName(stored) ? stored : std::wstring();
    }
    if (!root.empty() && stored.size() > root.size() + 1 &&
        _wcsnicmp(stored.c_str(), root.c_str(), root.size()) == 0 &&
        (stored[root.size()] == L'\\' || stored[root.size()] == L'/')) {
        const std::wstring tail = stored.substr(root.size() + 1);
        return store::IsSafeFileName(tail) ? tail : std::wstring();
    }
    return {};
}

std::wstring ResolvePayloadPath(const std::wstring& root, const std::wstring& stored) {
    if (stored.empty()) {
        return {};
    }
    if (!IsAbsolutePayload(stored)) {
        return store::IsSafeFileName(stored) ? root + L"\\" + stored : std::wstring();
    }
    // 旧索引遗留的绝对路径：只读使用，不参与删除
    return stored;
}

bool DeletablePayload(const std::wstring& stored) {
    return !stored.empty() && !IsAbsolutePayload(stored) && store::IsSafeFileName(stored);
}

// 索引曾损坏或为空时的保护标记：历史不可恢复，但既有 payload 永不回收。
std::wstring PreserveMarkerPath(const std::wstring& root) {
    return root + L"\\preserve_payloads.txt";
}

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

bool IsBlank(wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == 0x3000;
}

// 界面线程只做有界判空，完整预览折叠在后台完成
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

std::wstring FilesPreview(const std::vector<std::wstring>& files) {
    // 只保存与语言无关的首个文件名：类型前缀与数量后缀在绘制时按当前语言组合
    return files.empty() ? std::wstring() : BaseName(files.front());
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
bool PrepareClipboardBlocks(const std::wstring& root,
                            const ClipEntry& entry,
                            const std::wstring& cached_text,
                            std::vector<ClipboardBlock>* blocks) {
    switch (entry.kind) {
        case ClipKind::Text: {
            std::wstring text = cached_text;
            if (text.empty() && !entry.payload_path.empty()) {
                const std::wstring path = ResolvePayloadPath(root, entry.payload_path);
                std::vector<std::uint8_t> bytes;
                if (!path.empty() && ReadAllBytes(path, &bytes)) {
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
            const std::wstring path = ResolvePayloadPath(root, entry.payload_path);
            if (path.empty() || !image::PngFileToDibBytes(path, &dib)) {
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
    target_ = std::make_shared<NotifyTarget>();
    target_->Bind(notify, NotifyTarget::NextGeneration());
    root_ = root + L"\\clipboard";
    index_path_ = root_ + L"\\index.txt";
    impl_->root = root_;
    if (!EnsureDirectory(root_)) {
        Log::Warn("剪贴板目录创建失败");
        return false;
    }

    const store::StoreLoad load =
        store::LoadStore(root_, index_path_, [](const std::vector<std::wstring>& lines) {
            return !lines.empty() && lines.front() == kHeader;
        });
    if (load.status == store::ReadStatus::Unreadable || !load.writable) {
        // 索引只读或被占用：保留现场，本次不启用历史记录，绝不以空索引覆盖
        Log::Warn("剪贴板索引不可读或不可写，本次运行跳过历史记录以保护已有数据");
        return false;
    }
    const bool index_ok = load.status == store::ReadStatus::Ok;
    if (index_ok) {
        for (size_t i = 1; i < load.lines.size(); ++i) {
            // 编解码由纯数据层统一负责：格式细节不在服务里重复实现
            ClipIndexEntry parsed;
            if (!ParseClipboardIndexLine(load.lines[i], &parsed)) {
                continue;
            }
            ClipEntry entry;
            entry.id = parsed.id;
            entry.kind = parsed.kind;
            entry.timestamp_ms = parsed.timestamp_ms;
            entry.content_hash = parsed.content_hash;
            // 库内绝对路径迁移为相对名；库外遗留路径保留原值（只读、不删除）
            const std::wstring normalized = NormalizePayloadName(root_, parsed.payload_path);
            entry.payload_path = normalized.empty() ? std::move(parsed.payload_path) : normalized;
            entry.preview = std::move(parsed.preview);
            entry.files = std::move(parsed.files);
            next_id_ = std::max(next_id_, entry.id + 1);
            entries_.push_back(std::move(entry));
        }
    }

    started_ = true;
    impl_->writer = std::make_unique<IndexWriter>(index_path_, CreateFileIndexBackend());
    if (!index_ok && load.status != store::ReadStatus::Missing) {
        // 空/超限/损坏：历史不可恢复；本次绝不写索引，也绝不回收任何 payload
        impl_->writer->MarkReadOnly();
        store::WriteLines(PreserveMarkerPath(root_),
                          {L"glasswing.clipboard.preserve/1"});
    }
    // 只有索引完整可用且非空时才做修剪与孤儿回收：索引缺失、为空或损坏时
    // 条目集合未知，此时删除“未被引用”的负载等于销毁用户数据。
    if (index_ok && !entries_.empty()) {
        Prune();
        CleanupOrphanPayloads();
    }
    RefreshMonitorSizes();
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

void ClipboardHistory::SetScreenshotGenerationProvider(ClipScreenshotGenerationProvider provider) {
    screenshot_generation_provider_ = std::move(provider);
}

std::vector<CaptureNotice> ClipboardHistory::TakeCaptureNotices() {
    std::vector<CaptureNotice> notices;
    notices.swap(notices_);
    return notices;
}

void ClipboardHistory::RefreshMonitorSizes() {
    monitor_sizes_ = EnumerateMonitorSizes();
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
    if (target_) {
        // 先撤销通知目标：停止后不再向旧窗口投递
        target_->Revoke();
    }
    if (impl_ && impl_->job) {
        impl_->job->RequestStop();
    }
}

void ClipboardHistory::WaitStopped(unsigned timeout_ms) {
    if (impl_ && impl_->job) {
        impl_->job->JoinFor(timeout_ms);
    }
    // 退出路径允许一次有界最终快照，保证索引与已落盘内容一致
    if (!impl_->job->readonly()) {
        ApplyPendingResults();
    }
    FlushIndexNow();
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
    ClipboardGateInput gate;
    gate.excluded = !CanIncludeContent();
    gate.own_copy = clipboard::HasOwnCopyMarker();
    if (!gate.excluded && !gate.own_copy) {
        gate.has_parsable_files = HasParsableFiles();
        if (!gate.has_parsable_files) {
            gate.has_text = HasVisibleClipboardText();
        }
        if (!gate.has_parsable_files && !gate.has_text) {
            gate.has_readable_dib = HasReadableDib();
            gate.has_valid_png = !gate.has_readable_dib && HasValidPng();
        }
    }
    switch (SelectClipboardSlot(gate)) {
        case ClipboardSlot::Files:
            CaptureFiles();
            break;
        case ClipboardSlot::Text:
            CaptureText();
            break;
        case ClipboardSlot::Image:
            CaptureImage();
            break;
        default:
            break;
    }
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
    const std::uint64_t captured_ms = NowUnixMs();
    notices_.push_back(CaptureNotice{CaptureKind::Files, captured_ms,
                                     static_cast<int>(files.size())});
    const std::uint64_t hash = HashFiles(files);
    for (size_t i = 0; i < entries_.size(); ++i) {
        if (entries_[i].kind == ClipKind::Files && entries_[i].content_hash == hash) {
            ClipEntry entry = std::move(entries_[i]);
            entries_.erase(entries_.begin() + i);
            entry.timestamp_ms = captured_ms;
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
    entry.timestamp_ms = captured_ms;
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
    // 先按块大小裁决，超限负载不进入界面线程拷贝
    const size_t byte_count = GlobalSize(handle);
    const ClipTextAdmission admission = EvaluateClipTextAdmission(byte_count);
    if (!admission.accept) {
        Log::Warn("剪贴板文本超过上限，已拒绝");
        return false;
    }
    const auto* text_pointer = static_cast<const wchar_t*>(GlobalLock(handle));
    if (text_pointer == nullptr) {
        return false;
    }
    const size_t capacity = byte_count / sizeof(wchar_t);
    std::wstring text(text_pointer, wcsnlen(text_pointer, capacity));
    GlobalUnlock(handle);
    if (text.empty() || !HasVisibleText(text)) {
        return false;
    }
    const std::uint64_t id = NextId();
    const std::wstring name = L"txt_" + std::to_wstring(id) + L".txt";
    const std::wstring path = root_ + L"\\" + name;
    const std::uint64_t captured_ms = NowUnixMs();
    const std::uint64_t generation = capture_generation_;
    notices_.push_back(CaptureNotice{CaptureKind::Text, captured_ms});
    Notify();
    auto impl = impl_;
    auto target = target_;
    const bool submitted = impl->job->SubmitCommand(
        [impl, target, id, name, path, payload = std::move(text), captured_ms, generation]() {
            if (impl->job->readonly()) {
                return;
            }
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
            captured.payload_path = name;
            // 内存缓存只保留前 64KB；大文本复制时读盘
            if (payload.size() <= kTextCacheChars) {
                captured.text = std::move(payload);
            }
            impl->PushCapture(std::move(captured));
            target->Post(msg::kClipboardChanged, 0, 0, target->generation());
        });
    if (!submitted) {
        Log::Warn("剪贴板文本任务被丢弃（队列已满）");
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
        for (const Impl::FallbackNotice& fallback : impl_->fallback_notices) {
            if (fallback.generation == capture_generation_) {
                notices_.push_back(fallback.notice);
            }
        }
        impl_->fallback_notices.clear();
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
        auto target = target_;
        const std::uint64_t id = entry.id;
        const std::wstring path = ResolvePayloadPath(root_, entry.payload_path);
        if (path.empty()) {
            requested_thumbs_.erase(id);
            continue;
        }
        if (!impl->job->SubmitCommand([impl, target, id, path]() {
                if (impl->job->readonly()) {
                    return;
                }
                Impl::ReadyThumb thumb;
                thumb.id = id;
                thumb.image = image::DecodeFile(path, kThumbnailMax);
                impl->PushThumb(std::move(thumb));
                target->Post(msg::kClipboardChanged, 0, 0, target->generation());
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
    if (!removed.empty()) {
        // 删除序：索引 durable 先于删除
        SaveIndexAsync();
        DeletePayloadsAsync(std::move(removed));
    }
}

namespace {

// 磁盘枚举与删除：只依赖根目录与引用快照，可在工作线程执行
void CleanupOrphansOnDisk(const std::wstring& root, const std::set<std::wstring>& referenced) {
    if (GetFileAttributesW(PreserveMarkerPath(root).c_str()) != INVALID_FILE_ATTRIBUTES) {
        // 索引曾损坏或为空：历史不可恢复，保留全部既有负载
        return;
    }
    const wchar_t* patterns[] = {L"\\txt_*.txt", L"\\img_*.png"};
    for (const wchar_t* pattern : patterns) {
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((root + pattern).c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) {
            continue;
        }
        do {
            if ((data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                continue;
            }
            const std::wstring full = root + L"\\" + data.cFileName;
            // 只删除库内相对名对应的文件；库外遗留路径永不进入此循环
            if (referenced.find(full) == referenced.end()) {
                store::SafeDelete(root, data.cFileName);
            }
        } while (FindNextFileW(find, &data));
        FindClose(find);
    }
}

}  // namespace

void ClipboardHistory::CleanupOrphanPayloads() {
    std::set<std::wstring> referenced;
    for (const auto& entry : entries_) {
        const std::wstring full = ResolvePayloadPath(root_, entry.payload_path);
        if (!full.empty()) {
            referenced.insert(full);
        }
    }
    CleanupOrphansOnDisk(root_, referenced);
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

void ClipboardHistory::FlushIndexNow() {
    if (!impl_ || !impl_->writer) {
        return;
    }
    if (impl_->job->readonly()) {
        impl_->writer->MarkReadOnly();
        return;
    }
    if (impl_->writer->readonly()) {
        return;
    }
    // 版本与快照同临界区：先取版本再序列化
    impl_->writer->Queue(++index_version_, BuildIndexLines());
    const auto result = impl_->writer->Flush(IndexWriter::kDefaultFlushTimeoutMs);
    if (result == IndexWriter::FlushResult::Abandoned) {
        Log::Error("退出时剪贴板索引未在预算内落盘");
    }
}

void ClipboardHistory::SaveIndexAsync() {
    if (index_path_.empty() || !impl_ || !impl_->job || impl_->job->readonly() ||
        !impl_->writer || impl_->writer->readonly()) {
        return;
    }
    // 版本与快照在同一临界区取得：IndexWriter 拒绝旧版本覆盖
    impl_->writer->Queue(++index_version_, BuildIndexLines());
    auto impl = impl_;
    if (!impl->job->SubmitCommand([impl]() {
            if (impl->job->readonly()) {
                if (impl->writer) {
                    impl->writer->MarkReadOnly();
                }
                return;
            }
            const auto result =
                impl->writer ? impl->writer->Flush(500) : IndexWriter::FlushResult::Durable;
            if (result == IndexWriter::FlushResult::Abandoned) {
                Log::Error("剪贴板索引写入未在预算内完成");
            }
        })) {
        // 队列已满：快照已由 IndexWriter 保留，下一次保存或退出 Flush 会写入
        Log::Warn("剪贴板索引写入任务被丢弃（队列已满）");
    }
}

void ClipboardHistory::DeletePayloadsAsync(std::vector<std::wstring> payloads) {
    if (payloads.empty()) {
        return;
    }
    if (!impl_ || !impl_->job) {
        return;
    }
    auto impl = impl_;
    const std::shared_ptr<WorkerToken> token = impl->job->token();
    if (!impl->job->SubmitCommand([impl, payloads = std::move(payloads), token]() {
            if (token->readonly.load()) {
                return;
            }
            // 删除序：索引 durable 先于删除
            if (impl->writer) {
                const auto flush = impl->writer->Flush(500);
                if (flush == IndexWriter::FlushResult::Abandoned) {
                    Log::Error("剪贴板索引未在预算内落盘，推迟负载删除");
                    return;
                }
                if (flush == IndexWriter::FlushResult::ReadOnly || token->readonly.load()) {
                    return;
                }
            }
            for (const auto& payload : payloads) {
                if (token->readonly.load()) {
                    return;
                }
                // 库外遗留路径与非法文件名一律不删
                if (DeletablePayload(payload)) {
                    store::SafeDelete(impl->root, payload);
                }
            }
        })) {
        // 队列已满：保留负载，交由下次启动的索引回收处理
        Log::Warn("剪贴板负载删除任务被丢弃（队列已满或已停止）");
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
    const auto target = target_;
    const std::wstring root = root_;
    return impl->job->SubmitCommand([impl, entry, cached_text, target, root]() {
        if (impl->job->readonly()) {
            return;
        }
        bool ok = false;
        std::vector<ClipboardBlock> blocks;
        if (!PrepareClipboardBlocks(root, entry, cached_text, &blocks)) {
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
        target->Post(msg::kClipboardCopyDone, 0, 0, target->generation());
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
    // 删除序：索引 durable 先于删除
    SaveIndexAsync();
    DeletePayloadsAsync(std::move(removed));
    revision_++;
    Notify();
    return true;
}

void ClipboardHistory::Clear() {
    // 清空后，之前提交但尚未完成的后台捕获结果与回退通知全部作废
    ++capture_generation_;
    {
        std::lock_guard<std::mutex> lock(impl_->mutex);
        impl_->fallback_notices.clear();
    }
    notices_.clear();
    std::vector<std::wstring> removed;
    for (const auto& entry : entries_) {
        if (!entry.payload_path.empty()) {
            removed.push_back(entry.payload_path);
        }
    }
    impl_->text_cache.clear();
    requested_thumbs_.clear();
    entries_.clear();
    // 删除序：索引 durable 先于删除
    SaveIndexAsync();
    DeletePayloadsAsync(std::move(removed));
    revision_++;
    Notify();
}

void ClipboardHistory::RepairAfterCrash() {
    // 引用快照在界面线程取得；目录枚举与删除投递到工作线程，
    // 启动阶段 UI 线程不接触磁盘。队列满时保留正确性，退化为有界同步回收。
    std::set<std::wstring> referenced;
    for (const auto& entry : entries_) {
        const std::wstring full = ResolvePayloadPath(root_, entry.payload_path);
        if (!full.empty()) {
            referenced.insert(full);
        }
    }
    if (!impl_ || !impl_->job) {
        CleanupOrphansOnDisk(root_, referenced);
        return;
    }
    auto impl = impl_;
    const std::wstring root = root_;
    if (!impl->job->SubmitCommand([impl, root, referenced]() {
            if (impl->job->readonly()) {
                return;
            }
            CleanupOrphansOnDisk(root, referenced);
        })) {
        CleanupOrphansOnDisk(root_, referenced);
    }
}

}  // namespace gw
