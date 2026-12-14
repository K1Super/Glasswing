#pragma once

#include "ui/core/image.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace gw {

enum class ClipKind { Text, Image, Files };

struct ClipEntry {
    std::uint64_t id{0};
    ClipKind kind{ClipKind::Text};
    std::uint64_t timestamp_ms{0};
    std::uint64_t content_hash{0};
    std::wstring preview;
    std::wstring payload_path;
    std::vector<std::wstring> files;
    ImageRef thumbnail;
    // 缩略图已尝试加载（成功或失败），不再重复请求
    bool thumbnail_loaded{false};
};

constexpr UINT kClipboardRetryTimer = 0x51A1;

// 剪贴板历史：监听系统剪贴板，按「文件 > 文本 > 图片」取最丰富格式。
// 界面线程只做格式识别与原始数据拷贝；哈希、预览、落盘、缩略图全部在后台线程完成，
// 索引写入按最新快照合并后异步刷盘，界面线程永不等待磁盘。
class ClipboardHistory {
public:
    ClipboardHistory();
    ~ClipboardHistory();

    ClipboardHistory(const ClipboardHistory&) = delete;
    ClipboardHistory& operator=(const ClipboardHistory&) = delete;

    bool Start(HWND notify, const std::wstring& root);
    void Stop();
    // 退出协调：先发停止信号让各服务并行收尾，再在统一预算内等待
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);

    void OnClipboardUpdate();
    void RetryPending();
    // 界面线程：合并后台完成的内容物化与缩略图加载，返回是否发生变化
    bool ApplyPendingResults();

    const std::vector<ClipEntry>& entries() const { return entries_; }
    std::uint64_t revision() const { return revision_; }
    bool Copy(std::uint64_t id);
    bool Remove(std::uint64_t id);
    void Clear();
    // 打开剪贴板页时按需加载图片缩略图
    void RequestThumbnails();

private:
    struct Impl;

    void Capture();
    bool CaptureFiles();
    bool CaptureText();
    bool CaptureImage();
    std::uint64_t NextId();
    void Prune();
    void CleanupOrphanPayloads();
    std::vector<std::wstring> BuildIndexLines() const;
    void SaveIndex();
    void SaveIndexAsync();
    void DeletePayloadsAsync(std::vector<std::wstring> paths);
    void Notify();

    std::shared_ptr<Impl> impl_;
    std::vector<ClipEntry> entries_;
    std::wstring root_;
    std::wstring index_path_;
    HWND notify_{nullptr};
    std::uint64_t revision_{0};
    std::uint64_t next_id_{1};
    bool started_{false};
    bool pending_retry_{false};
    std::set<std::uint64_t> requested_thumbs_;
    // 清空后递增：丢弃清空之前提交、尚未完成的后台捕获结果
    std::uint64_t capture_generation_{0};
};

}  // namespace gw
