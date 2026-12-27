#pragma once

#include "platform/capture/capture_notice.h"
#include "platform/clipboard/clipboard_index.h"
#include "platform/capture/screenshot_index.h"
#include "platform/runtime/notify_target.h"
#include "base/image.h"

#include <windows.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace gw {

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

struct ClipCopyResult {
    std::uint64_t id{0};
    bool ok{false};
};

// 图片捕获观察：在剪贴板工作线程同步回调。
// 返回后该条目随时可能被淘汰，观察者必须在回调内把负载固定到自有位置。
struct ClipImageCapture {
    std::wstring payload_path;
    // 剪贴板所有者进程映像名，用于区分系统截屏与普通图片复制
    std::wstring producer_exe;
    // 剪贴板所有者窗口类名：系统截图经剪贴板服务（CLIPBRDWNDCLASS）写入，
    // 普通应用复制图片时所有者是应用自己的窗口类
    std::wstring owner_class;
    ImageRef thumbnail;
    std::uint64_t pixel_hash{0};
    std::uint64_t captured_ms{0};
    int width{0};
    int height{0};
    // 是否已在界面线程判定为系统截图候选
    bool screenshot_candidate{false};
    // 界面线程提交图片捕获任务时读取的截图库代际：清空截图后据此丢弃旧任务
    std::uint64_t screenshot_generation{0};
};

// 返回 true 表示截图库已接管该图片的信号归属；false 时由剪贴板回退为图片复制提示
using ClipImageObserver = std::function<bool(const ClipImageCapture&)>;
// 界面线程读取截图库当前代际的轻量回调，由宿主注入以避免平台层互相依赖
using ClipScreenshotGenerationProvider = std::function<std::uint64_t()>;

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
    // 图片捕获观察者与截图库代际回调必须在 Start 之前设置，之后不再变更
    void SetImageObserver(ClipImageObserver observer);
    void SetScreenshotGenerationProvider(ClipScreenshotGenerationProvider provider);
    void Stop();
    // 异常退出后的修复入口：索引与负载可能不一致，启动时执行两阶段回收
    void RepairAfterCrash();
    // 退出协调：先发停止信号让各服务并行收尾，再在统一预算内等待
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);

    void OnClipboardUpdate();
    void RetryPending();
    // 界面线程：合并后台完成的内容物化与缩略图加载，返回是否发生变化
    bool ApplyPendingResults();

    const std::vector<ClipEntry>& entries() const { return entries_; }
    std::uint64_t revision() const { return revision_; }
    // 界面线程取走本次复制产生的信号通知
    std::vector<CaptureNotice> TakeCaptureNotices();
    // 显示器尺寸快照：由界面线程在 Start 与 WM_DISPLAYCHANGE 刷新
    void RefreshMonitorSizes();
    bool Copy(std::uint64_t id);
    // 写回完成结果：界面线程取走后给出真实的复制成功或失败反馈
    std::vector<ClipCopyResult> TakeCopyResults();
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
    // 部分截屏工具只提供 PNG 剪贴板格式：缺少可用 DIB 时按原样保存 PNG
    bool CaptureImagePng();
    std::uint64_t NextId();
    void Prune();
    void CleanupOrphanPayloads();
    std::vector<std::wstring> BuildIndexLines() const;
    // 退出路径的同步收尾：显式 500ms 预算，禁止直接写索引文件
    void FlushIndexNow();
    void SaveIndexAsync();
    void DeletePayloadsAsync(std::vector<std::wstring> paths);
    void Notify();

    std::shared_ptr<Impl> impl_;
    std::vector<ClipEntry> entries_;
    std::wstring root_;
    std::wstring index_path_;
    HWND notify_{nullptr};
    // 后台结果只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target_;
    // 索引版本：只在界面线程递增，IndexWriter 据此拒绝旧快照
    std::uint64_t index_version_{0};
    std::uint64_t revision_{0};
    std::uint64_t next_id_{1};
    bool started_{false};
    bool pending_retry_{false};
    ClipImageObserver image_observer_;
    ClipScreenshotGenerationProvider screenshot_generation_provider_;
    std::set<std::uint64_t> requested_thumbs_;
    std::vector<CaptureNotice> notices_;
    std::vector<MonitorSize> monitor_sizes_;
    // 清空后递增：丢弃清空之前提交、尚未完成的后台捕获结果
    std::uint64_t capture_generation_{0};
};

}  // namespace gw
