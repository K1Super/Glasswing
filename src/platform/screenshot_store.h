#pragma once

#include "platform/screenshot_index.h"
#include "ui/core/image.h"

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace gw {

// 剪贴板图片观察：由剪贴板工作线程在图片落盘与缩略图解码完成后同步回调。
// 观察者必须在回调返回前把负载固定到自有位置：剪贴板条目随后可能被淘汰。
struct ClipboardImageObservation {
    std::wstring payload_path;
    // 剪贴板所有者进程映像名，用于区分系统截屏与普通图片复制
    std::wstring producer_exe;
    // 剪贴板所有者窗口类名：系统截图由剪贴板服务窗口写入
    std::wstring owner_class;
    ImageRef thumbnail;
    std::uint64_t pixel_hash{0};
    std::uint64_t captured_ms{0};
    int width{0};
    int height{0};
};

struct ScreenshotEntry {
    ScreenshotMeta meta{};
    ImageRef thumbnail;
    ImageRef preview;
    // 已尝试加载（成功或失败），不再重复请求
    bool thumbnail_loaded{false};
    bool preview_loaded{false};
};

struct ScreenshotCopyResult {
    std::uint64_t id{0};
    bool ok{false};
};

// 截图库：把系统截屏双通道（剪贴板 / 截图文件夹）合并为一条长期保存的序列。
// 文件以像素哈希命名，双通道天然去重；索引与缩略图异步写入，界面线程永不等待磁盘。
class ScreenshotStore {
public:
    ScreenshotStore();
    ~ScreenshotStore();

    ScreenshotStore(const ScreenshotStore&) = delete;
    ScreenshotStore& operator=(const ScreenshotStore&) = delete;

    bool Start(HWND notify, const std::wstring& root);
    void Stop();
    // 退出协调：先发停止信号让各服务并行收尾，再在统一预算内等待
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);

    // 剪贴板工作线程调用：识别系统截图并纳入截图库。
    // 该调用同步完成文件固定，返回后不依赖剪贴板负载的生命周期。
    void ObserveClipboardImage(const ClipboardImageObservation& observation);

    // 界面线程：合并后台完成的新条目、缩略图与预览，返回是否发生变化
    bool ApplyPendingResults();

    const std::vector<ScreenshotEntry>& entries() const { return entries_; }
    std::uint64_t revision() const { return revision_; }
    // 条目集合结构版本：仅在新增、去重置顶、删除或清空时递增。
    // 缩略图与预览解码不改变行索引，调用方据此决定是否需要撤销按下目标。
    std::uint64_t structureRevision() const { return structure_revision_; }
    std::wstring FilePath(std::uint64_t id) const;

    bool Copy(std::uint64_t id);
    std::vector<ScreenshotCopyResult> TakeCopyResults();
    bool Remove(std::uint64_t id);
    void Clear();
    void RequestThumbnails();
    void RequestPreview(std::uint64_t id);
    // 关闭预览后释放全幅图，只保留缩略图常驻
    void ReleasePreviews();

private:
    struct Impl;

    enum class IndexStatus { Loaded, Missing, Unreadable, Malformed };

    IndexStatus LoadIndex();
    // 索引缺失或损坏时按文件重建：文件名携带内容哈希，尺寸从文件头读取
    void RebuildIndexFromFiles();
    ScreenshotEntry* Find(std::uint64_t id);
    void Prune();
    void CleanupOrphanFiles();
    std::vector<std::wstring> BuildIndexLines() const;
    void SaveIndex();
    void SaveIndexAsync();
    void DeleteFilesAsync(std::vector<std::wstring> paths);

    // 截图文件夹监听线程提交的入库任务
    static void AdoptFolderScreenshot(const std::shared_ptr<Impl>& impl,
                                      std::wstring root,
                                      std::wstring path);

    std::shared_ptr<Impl> impl_;
    std::vector<ScreenshotEntry> entries_;
    std::wstring root_;
    std::wstring index_path_;
    std::uint64_t revision_{0};
    std::uint64_t structure_revision_{0};
    std::uint64_t next_id_{1};
    // 索引可用：仅在成功加载或从文件重建后置位。
    // 未就绪时退出收尾不得写盘，否则会用空索引覆盖仍可恢复的旧索引
    bool index_ready_{false};
    std::atomic<bool> started_{false};
    // 当前唯一允许保留全幅预览的条目：预览是实现细节，常驻内存只保留一张
    std::uint64_t active_preview_id_{0};
    std::set<std::uint64_t> requested_thumbs_;
    std::set<std::uint64_t> requested_previews_;
};

}  // namespace gw
