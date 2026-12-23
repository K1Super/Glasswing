#include "platform/clipboard/clipboard_history.h"

#include "base/messages.h"
#include "platform/runtime/notify_target.h"
#include "platform/clipboard/clipboard_internal.h"
#include "platform/imaging/image_decode.h"
#include "base/log.h"
#include "base/win_util.h"

#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <mutex>
#include <utility>
#include <vector>

namespace gw {

using namespace clipboard_internal;

namespace {

std::wstring BaseName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

bool IsBlank(wchar_t ch) {
    return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == 0x3000;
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

}  // namespace

namespace clipboard_internal {

ClipTextAdmission EvaluateClipTextAdmission(std::size_t byte_count) {
    ClipTextAdmission admission;
    if (byte_count > kMaxPayloadBytes) {
        return admission;
    }
    admission.accept = true;
    const std::size_t chars = byte_count / sizeof(wchar_t);
    admission.cache_chars = std::min(chars, kTextCacheChars);
    return admission;
}

std::uint64_t NowUnixMs() {
    FILETIME file_time{};
    GetSystemTimePreciseAsFileTime(&file_time);
    ULARGE_INTEGER value{};
    value.LowPart = file_time.dwLowDateTime;
    value.HighPart = file_time.dwHighDateTime;
    return value.QuadPart / 10000ull - 11644473600000ull;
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

bool HasVisibleText(const std::wstring& text) {
    const size_t limit = std::min<size_t>(text.size(), 1024);
    for (size_t i = 0; i < limit; ++i) {
        if (!IsBlank(text[i])) {
            return true;
        }
    }
    return text.size() > limit;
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

std::wstring ClipboardOwnerClassName() {
    const HWND owner = GetClipboardOwner();
    if (owner == nullptr) {
        return {};
    }
    wchar_t buffer[128]{};
    const int length = GetClassNameW(owner, buffer, 128);
    return length > 0 ? std::wstring(buffer, static_cast<size_t>(length)) : std::wstring();
}

bool HasParsableFiles() {
    HANDLE handle = IsClipboardFormatAvailable(CF_HDROP) ? GetClipboardData(CF_HDROP) : nullptr;
    if (handle == nullptr) {
        return false;
    }
    HDROP drop = static_cast<HDROP>(handle);
    const UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
    for (UINT i = 0; i < count; ++i) {
        if (DragQueryFileW(drop, i, nullptr, 0) > 0) {
            return true;
        }
    }
    return false;
}

bool HasVisibleClipboardText() {
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT)) {
        return false;
    }
    HANDLE handle = GetClipboardData(CF_UNICODETEXT);
    const auto* pointer =
        handle != nullptr ? static_cast<const wchar_t*>(GlobalLock(handle)) : nullptr;
    if (pointer == nullptr) {
        return false;
    }
    const std::wstring text(pointer, wcsnlen(pointer, GlobalSize(handle) / sizeof(wchar_t)));
    GlobalUnlock(handle);
    return !text.empty() && HasVisibleText(text);
}

bool HasReadableDib() {
    UINT format = 0;
    if (IsClipboardFormatAvailable(CF_DIB)) {
        format = CF_DIB;
    } else if (IsClipboardFormatAvailable(CF_DIBV5)) {
        format = CF_DIBV5;
    }
    if (format == 0) {
        return false;
    }
    HANDLE handle = GetClipboardData(format);
    if (handle == nullptr) {
        return false;
    }
    const SIZE_T size = GlobalSize(handle);
    if (size <= sizeof(BITMAPINFOHEADER) || size > kMaxPayloadBytes) {
        return false;
    }
    const auto* data = static_cast<const std::uint8_t*>(GlobalLock(handle));
    if (data == nullptr) {
        return false;
    }
    // 与保存端共用同一份布局判定：BI_BITFIELDS 的标准 BGRA 掩码同样可直接落盘
    std::size_t pixel_offset = 0;
    unsigned bytes_per_pixel = 0;
    bool has_alpha = false;
    const bool readable = image::DibPixelLayout(data, size, &pixel_offset, &bytes_per_pixel,
                                                &has_alpha);
    GlobalUnlock(handle);
    return readable;
}

bool HasValidPng() {
    const UINT format = ClipboardFormat(L"PNG");
    HANDLE handle = format != 0 && IsClipboardFormatAvailable(format) ? GetClipboardData(format)
                                                                      : nullptr;
    if (handle == nullptr) {
        return false;
    }
    const SIZE_T size = GlobalSize(handle);
    if (size < 24 || size > kMaxPayloadBytes) {
        return false;
    }
    const auto* data = static_cast<const std::uint8_t*>(GlobalLock(handle));
    if (data == nullptr) {
        return false;
    }
    int width = 0;
    int height = 0;
    const bool valid = PngSizeFromBytes(data, size, &width, &height);
    GlobalUnlock(handle);
    return valid;
}

}  // namespace clipboard_internal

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
    std::size_t pixel_offset = 0;
    unsigned bytes_per_pixel = 0;
    bool has_alpha = false;
    if (!image::DibPixelLayout(data, size, &pixel_offset, &bytes_per_pixel, &has_alpha)) {
        GlobalUnlock(handle);
        // 无法直读的 DIB 交给 PNG 通道：截屏工具通常同时提供无损 PNG
        return CaptureImagePng();
    }
    const int source_width = header->biWidth;
    const int source_height =
        static_cast<int>(std::llabs(static_cast<long long>(header->biHeight)));
    std::vector<std::uint8_t> dib(data, data + size);
    GlobalUnlock(handle);
    // 所有者进程与窗口类只在真正读到图片时查询：文本与文件捕获不承担该开销
    const std::wstring producer = ClipboardOwnerProcessName();
    const std::wstring owner_class = ClipboardOwnerClassName();

    const std::uint64_t id = NextId();
    const std::wstring name = L"img_" + std::to_wstring(id) + L".png";
    const std::wstring path = root_ + L"\\" + name;
    const std::uint64_t captured_ms = NowUnixMs();
    const std::uint64_t generation = capture_generation_;
    const std::uint64_t screenshot_generation =
        screenshot_generation_provider_ ? screenshot_generation_provider_() : 0;
    const bool candidate = IsScreenshotClipboardSource(
        producer, owner_class, MonitorSizesMatch(monitor_sizes_, source_width, source_height));
    const CaptureNotice image_notice{CaptureKind::Image, captured_ms};
    if (!candidate) {
        notices_.push_back(image_notice);
        Notify();
    }
    ClipImageObserver observer = image_observer_;
    auto impl = impl_;
    auto target = target_;
    const bool submitted = impl->job->SubmitCommand(
        [impl, target, id, name, path, payload = std::move(dib), captured_ms, generation,
         producer, owner_class, observer, candidate, image_notice, source_width,
         source_height, screenshot_generation]() {
            if (impl->job->readonly()) {
                return;
            }
            if (!image::SavePngFromDib(path, payload.data(), payload.size())) {
                Log::Warn("剪贴板图片保存失败");
                DeleteFileW(path.c_str());
                if (candidate) {
                    impl->PushFallback(image_notice, generation);
                    target->Post(msg::kClipboardChanged, 0, 0, target->generation());
                }
                return;
            }
            Impl::Captured captured;
            captured.id = id;
            captured.hash = Fnv1a(payload.data(), payload.size());
            captured.captured_ms = captured_ms;
            captured.generation = generation;
            captured.kind = ClipKind::Image;
            captured.payload_path = name;
            captured.preview = L"图片 " + std::to_wstring(source_width) + L" × " +
                               std::to_wstring(source_height);
            captured.thumbnail = image::DecodeFile(path, kThumbnailMax);
            if (!captured.thumbnail) {
                Log::Warn("剪贴板图片解码失败");
                DeleteFileW(path.c_str());
                if (candidate) {
                    impl->PushFallback(image_notice, generation);
                    target->Post(msg::kClipboardChanged, 0, 0, target->generation());
                }
                return;
            }
            bool handled = false;
            if (observer) {
                // 观察者在当前工作线程同步固定负载，之后剪贴板条目可被安全淘汰
                ClipImageCapture observation;
                observation.payload_path = path;
                observation.producer_exe = producer;
                observation.owner_class = owner_class;
                observation.thumbnail = captured.thumbnail;
                observation.pixel_hash = HashImagePixels(*captured.thumbnail);
                observation.captured_ms = captured_ms;
                observation.width = source_width;
                observation.height = source_height;
                observation.screenshot_candidate = candidate;
                observation.screenshot_generation = screenshot_generation;
                handled = observer(observation);
            }
            if (candidate && !handled) {
                impl->PushFallback(image_notice, generation);
                target->Post(msg::kClipboardChanged, 0, 0, target->generation());
            }
            impl->PushCapture(std::move(captured));
            target->Post(msg::kClipboardChanged, 0, 0, target->generation());
        });
    if (!submitted) {
        Log::Warn("剪贴板图片任务被丢弃（队列已满）");
        if (candidate) {
            notices_.push_back(image_notice);
            Notify();
        }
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
    int source_width = 0;
    int source_height = 0;
    if (!PngSizeFromBytes(bytes.data(), bytes.size(), &source_width, &source_height)) {
        return false;
    }
    const std::wstring producer = ClipboardOwnerProcessName();
    const std::wstring owner_class = ClipboardOwnerClassName();

    const std::uint64_t id = NextId();
    const std::wstring name = L"img_" + std::to_wstring(id) + L".png";
    const std::wstring path = root_ + L"\\" + name;
    const std::uint64_t captured_ms = NowUnixMs();
    const std::uint64_t generation = capture_generation_;
    const std::uint64_t screenshot_generation =
        screenshot_generation_provider_ ? screenshot_generation_provider_() : 0;
    const bool candidate = IsScreenshotClipboardSource(
        producer, owner_class, MonitorSizesMatch(monitor_sizes_, source_width, source_height));
    const CaptureNotice image_notice{CaptureKind::Image, captured_ms};
    if (!candidate) {
        notices_.push_back(image_notice);
        Notify();
    }
    ClipImageObserver observer = image_observer_;
    auto impl = impl_;
    auto target = target_;
    const bool submitted = impl->job->SubmitCommand(
        [impl, target, id, name, path, payload = std::move(bytes), captured_ms, generation,
         producer, owner_class, observer, candidate, image_notice, source_width,
         source_height, screenshot_generation]() {
            if (impl->job->readonly()) {
                return;
            }
            if (!WriteAllBytes(path, payload.data(), payload.size())) {
                Log::Warn("剪贴板 PNG 保存失败");
                DeleteFileW(path.c_str());
                if (candidate) {
                    impl->PushFallback(image_notice, generation);
                    target->Post(msg::kClipboardChanged, 0, 0, target->generation());
                }
                return;
            }
            ImageRef thumbnail = image::DecodeFile(path, kThumbnailMax);
            if (!thumbnail) {
                Log::Warn("剪贴板 PNG 解码失败");
                DeleteFileW(path.c_str());
                if (candidate) {
                    impl->PushFallback(image_notice, generation);
                    target->Post(msg::kClipboardChanged, 0, 0, target->generation());
                }
                return;
            }
            Impl::Captured captured;
            captured.id = id;
            captured.hash = Fnv1a(payload.data(), payload.size());
            captured.captured_ms = captured_ms;
            captured.generation = generation;
            captured.kind = ClipKind::Image;
            captured.payload_path = name;
            captured.preview = L"图片 " + std::to_wstring(source_width) + L" × " +
                               std::to_wstring(source_height);
            captured.thumbnail = thumbnail;
            bool handled = false;
            if (observer) {
                ClipImageCapture observation;
                observation.payload_path = path;
                observation.producer_exe = producer;
                observation.owner_class = owner_class;
                observation.thumbnail = thumbnail;
                observation.pixel_hash = HashImagePixels(*thumbnail);
                observation.captured_ms = captured_ms;
                observation.width = source_width;
                observation.height = source_height;
                observation.screenshot_candidate = candidate;
                observation.screenshot_generation = screenshot_generation;
                handled = observer(observation);
            }
            if (candidate && !handled) {
                impl->PushFallback(image_notice, generation);
                target->Post(msg::kClipboardChanged, 0, 0, target->generation());
            }
            impl->PushCapture(std::move(captured));
            target->Post(msg::kClipboardChanged, 0, 0, target->generation());
        });
    if (!submitted) {
        Log::Warn("剪贴板 PNG 任务被丢弃（队列已满）");
        if (candidate) {
            notices_.push_back(image_notice);
            Notify();
        }
        return false;
    }
    return true;
}

}  // namespace gw
