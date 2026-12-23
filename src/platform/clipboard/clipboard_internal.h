#pragma once

// 剪贴板捕获内部共享工具与后台状态：仅在平台层实现文件之间复用，不暴露给界面层。
#include "platform/runtime/async_job.h"
#include "platform/clipboard/clipboard_history.h"

#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gw::clipboard_internal {

inline constexpr std::size_t kMaxPayloadBytes = 256ull * 1024ull * 1024ull;
inline constexpr int kThumbnailMax = 320;

UINT ClipboardFormat(const wchar_t* name);
bool HasVisibleText(const std::wstring& text);
bool WriteAllBytes(const std::wstring& path, const void* data, std::size_t size);
std::uint64_t NowUnixMs();
std::wstring ClipboardOwnerProcessName();
std::wstring ClipboardOwnerClassName();
bool HasParsableFiles();
bool HasVisibleClipboardText();
bool HasReadableDib();
bool HasValidPng();

}  // namespace gw::clipboard_internal

namespace gw {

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

    struct FallbackNotice {
        CaptureNotice notice;
        std::uint64_t generation{0};
    };

    std::unique_ptr<AsyncJob> job{std::make_unique<AsyncJob>()};
    std::mutex mutex;
    std::vector<Captured> captures;
    std::vector<ReadyThumb> thumbs;
    std::vector<FallbackNotice> fallback_notices;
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

    void PushFallback(CaptureNotice notice, std::uint64_t generation) {
        std::lock_guard<std::mutex> lock(mutex);
        fallback_notices.push_back(FallbackNotice{notice, generation});
    }
};

}  // namespace gw
