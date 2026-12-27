#pragma once

#include "app/host_services.h"

// 固定项与暂存库服务：加载/保存队列、拖入固定与拖出移动收尾、路径解析。
// 跨线程状态全部封装在 shared_ptr 共享对象中，工作线程不触碰 App 成员。
#include "platform/storage/pinned_store.h"
#include "platform/storage/staging_store.h"

#include <windows.h>

#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace gw {

class AsyncJob;
class NotifyTarget;
class Persistence;
struct DockApp;

class LibraryService {
public:
    struct PinDropResult;
    struct PinDropState;
    // 拖出移动的共享收尾队列：工作线程只触碰该状态（shared_ptr 保活），
    // 超时分离后也不访问 App 成员，与 pin_drop_ 同一生命周期纪律
    struct StagingMoveQueue {
        std::mutex mutex;
        std::vector<std::pair<std::wstring, bool>> results;
    };

    explicit LibraryService(AppHostServices& services);
    ~LibraryService();

    LibraryService(const LibraryService&) = delete;
    LibraryService& operator=(const LibraryService&) = delete;

    void Load();
    void InitializePinDrop(HWND host);
    void CreateJobs(HWND host);
    void ApplyPinDropResult(PinDropResult& result);
    // 返回新增、重复与超限的汇总：调用方据此给出与结果一致的反馈
    StagingAddOutcome AddStagedFiles(const std::vector<std::wstring>& paths);
    // 拖出移动收尾：提交工作线程确认原数据，完成后回投界面移除条目
    void FinalizeStagingMove(const std::wstring& path, bool source_delete_required);
    void TakeStagingMoveResults();
    bool RemoveStagedFile(const std::wstring& path);
    void ClearStagedFiles();
    void QueuePinnedSave();
    void QueueStagingSave();
    void QueuePreferencesSave();
    void DockPin(const DockApp& app);
    void DockUnpin(const std::wstring& key);
    void DockMovePinned(int from, int to);
    void DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index);
    void OnPinDropReady();
    std::wstring SettingsPath() const;
    std::wstring PinnedPath() const;
    std::wstring StagingPath() const;
    void RequestStop();
    void JoinFor(uint64_t deadline);
    void Flush();
    void ResetJobs();
    void InvalidatePinDrop();
    // App 编排访问：库根、固定项与暂存库的唯一事实源
    void SetRoot(std::wstring root) { root_ = std::move(root); }
    const std::wstring& root() const { return root_; }
    const PinnedStore& pinned() const { return pinned_; }
    StagingStore& staging() { return staging_; }

private:
    AppHostServices& services_;
    std::wstring root_;
    PinnedStore pinned_;
    StagingStore staging_;
    std::unique_ptr<Persistence> persistence_;
    std::unique_ptr<AsyncJob> pin_job_;
    // 拖出移动收尾专用线程：确认与外壳删除不得与图标提取排队竞争，
    // 否则网络路径上的删除会拖住整个图标管线
    std::unique_ptr<AsyncJob> drag_move_job_;
    // 拖出收尾通知只持有通知目标：停止后不再向旧窗口投递
    std::shared_ptr<NotifyTarget> drag_target_;
    std::shared_ptr<StagingMoveQueue> drag_move_queue_{std::make_shared<StagingMoveQueue>()};
    // 拖入固定的后台状态：与 App 对象生命周期解耦；
    // 等待超时后被分离的工作线程只触碰该共享状态，绝不访问 App 成员
    std::shared_ptr<PinDropState> pin_drop_;
};

}  // namespace gw
