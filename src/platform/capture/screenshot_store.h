#pragma once

#include "platform/capture/capture_notice.h"
#include "platform/capture/screenshot_index.h"
#include "platform/storage/store_format.h"
#include "platform/storage/store_state.h"
#include "base/image.h"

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
    // 界面线程已完成系统截图判定；观察者不再自行枚举显示器或识别进程
    bool screenshot_candidate{false};
    // 剪贴板捕获提交时读取的截图库代际：清空截图后据此丢弃旧任务
    std::uint64_t screenshot_generation{0};
};

struct ScreenshotEntry {
    ScreenshotMeta meta{};
    ImageRef thumbnail;
    // 已尝试加载（成功或失败），不再重复请求
    bool thumbnail_loaded{false};
};

struct ScreenshotCopyResult {
    std::uint64_t id{0};
    bool ok{false};
};

// 截图库：把系统截屏双通道（剪贴板 / 截图文件夹）合并为一条长期保存的序列。
// 文件以像素哈希命名，双通道天然去重；索引经 IndexWriter 单一写入，
// 重建、写入与回收都在工作线程完成，界面线程永不等待磁盘。
class ScreenshotStore {
public:
    // watch_folder 为空时使用系统截图目录；测试注入临时目录避免触碰用户数据。
    explicit ScreenshotStore(std::wstring watch_folder = {});
    ~ScreenshotStore();

    ScreenshotStore(const ScreenshotStore&) = delete;
    ScreenshotStore& operator=(const ScreenshotStore&) = delete;

    bool Start(HWND notify, const std::wstring& root);
    void Stop();
    // 退出协调：先发停止信号让各服务并行收尾，再在统一预算内等待
    void RequestStop();
    void WaitStopped(unsigned timeout_ms);

    // 剪贴板工作线程调用：把系统截图纳入截图库并登记信号通知。
    // 返回 true 表示截图库已接管信号归属；该调用同步完成文件固定，返回后不依赖剪贴板负载的生命周期。
    bool ObserveClipboardImage(const ClipboardImageObservation& observation);

    // 界面线程：合并后台完成的新条目与缩略图，返回是否发生变化
    bool ApplyPendingResults();
    // 界面线程取走本次截图产生的信号通知
    std::vector<CaptureNotice> TakeCaptureNotices();
    // 当前清空代际：供界面线程在提交异步任务时捕获
    std::uint64_t Generation() const;
    // 两阶段回收实际删除的文件数：索引未就绪或只读终态时必须为 0
    std::uint64_t reclaimed_files() const;

    const std::vector<ScreenshotEntry>& entries() const { return entries_; }
    std::uint64_t revision() const { return revision_; }
    // 条目集合结构版本：仅在新增、去重置顶、删除或清空时递增。
    // 缩略图解码不改变行索引，调用方据此决定是否需要撤销按下目标。
    std::uint64_t structureRevision() const { return structure_revision_; }
    std::wstring FilePath(std::uint64_t id) const;

    bool Copy(std::uint64_t id);
    std::vector<ScreenshotCopyResult> TakeCopyResults();
    bool Remove(std::uint64_t id);
    void Clear();
    void RequestThumbnails();

private:
    struct Impl;

    store::StoreLoad LoadIndex();
    // 索引缺失/为空/损坏时按文件重建：枚举与解码全部在专用工作线程执行
    void RebuildFromFilesAsync();
    // 两阶段回收：首次启动只登记，下一次启动仍未引用才删除
    void ScheduleReclaim();
    static void RebuildOnWorker(const std::shared_ptr<Impl>& impl, const std::wstring& root);
    static void ReclaimOnWorker(const std::shared_ptr<Impl>& impl, const std::wstring& root,
                                std::vector<std::wstring> referenced,
                                std::uint64_t start_ms);
    ScreenshotEntry* Find(std::uint64_t id);
    void Prune();
    std::vector<std::wstring> BuildIndexLines() const;
    void SaveIndexAsync();
    // 退出路径的同步收尾：显式 500ms 预算，禁止直接写索引文件
    void FlushIndexNow();
    void DeleteFilesAsync(std::vector<std::wstring> names);

    // 截图文件夹监听线程提交的入库任务；live 为 false 的启动补扫永不产生通知
    static void AdoptFolderScreenshot(const std::shared_ptr<Impl>& impl,
                                      std::wstring root,
                                      std::wstring path,
                                      bool live,
                                      std::uint64_t event_ms,
                                      std::uint64_t generation);

    std::shared_ptr<Impl> impl_;
    std::vector<ScreenshotEntry> entries_;
    std::vector<CaptureNotice> notices_;
    ScreenshotSignalHistory signal_history_;
    std::wstring root_;
    std::wstring index_path_;
    // 系统截图目录：构造时注入，测试可指向临时目录
    std::wstring watch_folder_;
    std::uint64_t revision_{0};
    std::uint64_t structure_revision_{0};
    std::uint64_t next_id_{1};
    // 索引版本：只在界面线程递增，IndexWriter 据此拒绝旧快照
    std::uint64_t index_version_{0};
    // 索引可用：仅在成功加载或从文件重建后置位。
    // 未就绪时退出收尾不得写盘，否则会用空索引覆盖仍可恢复的旧索引
    bool index_ready_{false};
    std::atomic<bool> started_{false};
    std::set<std::uint64_t> requested_thumbs_;
};

}  // namespace gw
