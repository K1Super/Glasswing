#include "app/library_service.h"

#include "app/app.h"
#include "app/support/lifecycle_support.h"
#include "base/log.h"
#include "base/messages.h"
#include "base/win_util.h"
#include "platform/dragdrop/drag_source.h"
#include "platform/runtime/async_job.h"
#include "platform/runtime/notify_target.h"
#include "platform/shell/shortcut.h"
#include "platform/storage/persistence.h"
#include "ui/island/island_window.h"
#include "ui/taskbar/model/dock_model.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <wchar.h>

namespace gw {

struct LibraryService::PinDropResult {
    std::vector<LaunchEntry> entries;
    int insert_index{0};
};

// 拖入固定任务的全部跨线程状态：请求、结果与唤醒目标都在这里，
// 工作线程只持有该状态的 shared_ptr，App 析构后也不会访问任何悬空对象。
struct LibraryService::PinDropState {
    std::mutex mutex;
    std::vector<std::unique_ptr<PinDropResult>> results;
    // 后台只持有通知目标：失效后不再向旧窗口投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    std::atomic<bool> alive{true};
};

LibraryService::LibraryService(AppHostServices& services) : services_(services) {}

LibraryService::~LibraryService() = default;

void LibraryService::Load() {
    // 六态闸门已在 LoadStore 中完成备份与写权限探测，这里只记录结果
    const auto report_store = [](store::ReadStatus status, const std::wstring& path) {
        if (status == store::ReadStatus::Empty || status == store::ReadStatus::Oversize) {
            Log::Warn("存储内容为空或超限，已保留副本并重建: " + WideToUtf8(path));
        } else if (status == store::ReadStatus::Corrupt) {
            Log::Warn("存储内容损坏，已备份并重建: " + WideToUtf8(path));
        } else if (status == store::ReadStatus::Unreadable) {
            Log::Error("存储只读或被占用，本次会话拒绝保存: " + WideToUtf8(path));
        }
    };
    report_store(services_.preferences->Load(SettingsPath()), SettingsPath());
    report_store(pinned_.Load(PinnedPath()), PinnedPath());
    report_store(staging_.Load(StagingPath()), StagingPath());
    persistence_ = std::make_unique<Persistence>();
}

void LibraryService::InitializePinDrop(HWND host) {
    // 拖入固定的共享状态在窗口就绪后建立：工作线程只依赖它，不依赖 App 自身
    pin_drop_ = std::make_shared<PinDropState>();
    pin_drop_->target->Bind(host, NotifyTarget::NextGeneration());
}

void LibraryService::CreateJobs(HWND host) {
    pin_job_ = std::make_unique<AsyncJob>();
    // 拖出移动收尾独立成线：外壳删除可能落在网络路径上，
    // 与图标提取共用队列会让一次慢删除拖住全部图标管线
    drag_target_ = std::make_shared<NotifyTarget>();
    drag_target_->Bind(host, NotifyTarget::NextGeneration());
    auto target = drag_target_;
    drag_move_job_ = std::make_unique<AsyncJob>([target]() {
        target->Post(msg::kStagingMoveDone, 0, 0, target->generation());
    });
}

void LibraryService::ApplyPinDropResult(PinDropResult& result) {
    // 目标应用可能正以另一种身份形式运行：采用运行中的身份键，杜绝同应用并存两个格子
    const auto snapshot = services_.catalog->Current();
    int index = result.insert_index;
    for (const auto& entry : result.entries) {
        PinnedItem item;
        item.key = entry.key;
        item.name = entry.name;
        item.target = entry.target;
        item.aumid = entry.aumid;
        item.exe = entry.exe;
        const RunningApp* running =
            snapshot ? FindRunningApp(*snapshot, entry.aumid, entry.exe) : nullptr;
        if (running != nullptr) {
            item.key = running->key;
            item.aumid = running->aumid;
            item.exe = running->exe_path;
        }
        pinned_.Insert(item, index);
        ++index;
    }
    QueuePinnedSave();
    services_.rebuild_dock();
}

StagingAddOutcome LibraryService::AddStagedFiles(const std::vector<std::wstring>& paths) {
    StagingAddOutcome outcome;
    for (const auto& path : paths) {
        switch (staging_.Add(path)) {
            case StagingAddResult::Added:
                ++outcome.added;
                break;
            case StagingAddResult::Duplicate:
                ++outcome.duplicates;
                break;
            case StagingAddResult::Full:
                ++outcome.rejected_full;
                break;
            case StagingAddResult::Invalid:
                break;
        }
    }
    if (outcome.added == 0) {
        return outcome;
    }
    QueueStagingSave();
    if (services_.island) {
        // 图标请求由灵动岛按当前 DPI 发起：暂存页可见时立即提取新条目
        services_.island->OnStagingChanged();
    }
    return outcome;
}

void LibraryService::FinalizeStagingMove(const std::wstring& path, bool source_delete_required) {
    if (!drag_move_job_ || !drag_move_queue_ || path.empty()) {
        return;
    }
    // 提交前复核条目仍存在：拖出与收尾之间用户可能已通过菜单移除
    if (!staging_.items().empty() &&
        std::find_if(staging_.items().begin(), staging_.items().end(),
                     [&path](const std::wstring& item) {
                         return item.size() == path.size() &&
                                _wcsicmp(item.c_str(), path.c_str()) == 0;
                     }) == staging_.items().end()) {
        return;
    }
    const std::wstring target = path;
    const bool delete_required = source_delete_required;
    std::shared_ptr<StagingMoveQueue> queue = drag_move_queue_;
    auto notify = drag_target_;
    const auto token = drag_move_job_->token();
    if (!drag_move_job_->SubmitCommand([queue, notify, target, delete_required, token]() {
            if (token->readonly.load()) {
                return;
            }
            // 跨进程确认与外壳删除全部在工作线程执行：
            // 存在性查询与 SHFileOperation 在网络路径上都可能是秒级阻塞
            SourceMoveOps ops;
            ops.presence = [](const std::wstring& item) {
                return QueryPathPresence(item);
            };
            ops.remove = [token](const std::wstring& item) {
                // 删除前复查只读：线程已分离时放弃删除并保留源文件
                if (token->readonly.load()) {
                    return false;
                }
                return RemovePathViaShell(item);
            };
            const bool moved = ConfirmSourceMoved({target}, delete_required, ops);
            {
                std::lock_guard<std::mutex> lock(queue->mutex);
                queue->results.emplace_back(target, moved);
            }
            notify->Post(msg::kStagingMoveDone, 0, 0, notify->generation());
        })) {
        // 队列已满：保留条目并给出真实反馈，绝不静默吞掉失败
        if (services_.island) {
            services_.island->NotifyMoveFinalized(false);
        }
    }
}

void LibraryService::TakeStagingMoveResults() {
    if (!drag_move_queue_) {
        return;
    }
    std::vector<std::pair<std::wstring, bool>> results;
    {
        std::lock_guard<std::mutex> lock(drag_move_queue_->mutex);
        results.swap(drag_move_queue_->results);
    }
    for (const auto& [path, moved] : results) {
        if (!moved) {
            // 未能确认原数据已移走：保留条目与持久化，只反馈失败
            if (services_.island) {
                services_.island->NotifyMoveFinalized(false);
            }
            continue;
        }
        if (!staging_.Remove(path)) {
            // 条目已被用户提前移除或清空：数据一致，无需反馈
            continue;
        }
        if (services_.file_status) {
            services_.file_status->Forget(path);
        }
        QueueStagingSave();
        if (services_.island) {
            services_.island->NotifyMoveFinalized(true);
        }
    }
}

bool LibraryService::RemoveStagedFile(const std::wstring& path) {
    if (staging_.Remove(path)) {
        if (services_.file_status) {
            services_.file_status->Forget(path);
        }
        QueueStagingSave();
        services_.island->OnStagingChanged();
        return true;
    }
    return false;
}

void LibraryService::ClearStagedFiles() {
    if (services_.file_status) {
        for (const auto& path : staging_.items()) {
            services_.file_status->Forget(path);
        }
    }
    staging_.Clear();
    QueueStagingSave();
    services_.island->OnStagingChanged();
}

void LibraryService::QueuePinnedSave() {
    if (!persistence_) {
        return;
    }
    if (!pinned_.writable()) {
        Log::Error("固定项存储不可写，跳过保存");
        return;
    }
    persistence_->Queue(PinnedPath(), pinned_.Serialize());
}

void LibraryService::QueueStagingSave() {
    if (!persistence_) {
        return;
    }
    if (!staging_.writable()) {
        Log::Error("暂存存储不可写，跳过保存");
        return;
    }
    persistence_->Queue(StagingPath(), staging_.Serialize());
}

void LibraryService::QueuePreferencesSave() {
    if (!persistence_) {
        return;
    }
    if (!services_.preferences->writable()) {
        Log::Error("偏好存储不可写，跳过保存");
        return;
    }
    persistence_->Queue(SettingsPath(), services_.preferences->Serialize());
}

void LibraryService::DockPin(const DockApp& app) {
    PinnedItem item;
    item.key = app.key;
    item.name = app.name;
    item.target = app.target;
    item.aumid = app.aumid;
    item.exe = app.exe;
    if (item.key.empty()) {
        return;
    }
    pinned_.Add(item);
    QueuePinnedSave();
    services_.rebuild_dock();
}

void LibraryService::DockUnpin(const std::wstring& key) {
    if (!pinned_.Remove(key)) {
        return;
    }
    QueuePinnedSave();
    services_.rebuild_dock();
}

void LibraryService::DockMovePinned(int from, int to) {
    if (!pinned_.Move(from, to)) {
        return;
    }
    QueuePinnedSave();
    services_.rebuild_dock();
}

void LibraryService::DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index) {
    if (!pin_job_ || !pin_drop_ || paths.empty()) {
        return;
    }
    const std::vector<std::wstring> copy = paths;
    const int index = std::max(0, insert_index);
    const std::shared_ptr<PinDropState> state = pin_drop_;
    auto notify = pin_drop_->target;
    const auto token = pin_job_->token();
    if (!pin_job_->SubmitCommand([state, notify, copy, index, token]() {
            if (token->readonly.load() || !state->alive.load()) {
                return;
            }
            auto result = std::make_unique<PinDropResult>();
            result->insert_index = index;
            if (!DescribeLaunchPaths(copy, &result->entries) || result->entries.empty()) {
                Log::Warn("拖入内容没有可固定的目标");
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (!state->alive.load()) {
                    return;
                }
                state->results.push_back(std::move(result));
            }
            if (!notify->Post(msg::kPinDropReady, 0, 0, notify->generation())) {
                // 通知无法送达：结果永远不会被消费，立即回收避免泄漏
                std::lock_guard<std::mutex> lock(state->mutex);
                state->results.clear();
            }
        })) {
        Log::Warn("拖入固定任务被丢弃（队列已满）");
    }
}

void LibraryService::OnPinDropReady() {
    if (!pin_drop_) {
        return;
    }
    std::vector<std::unique_ptr<PinDropResult>> results;
    {
        std::lock_guard<std::mutex> lock(pin_drop_->mutex);
        results.swap(pin_drop_->results);
    }
    for (auto& result : results) {
        if (result) {
            ApplyPinDropResult(*result);
        }
    }
}

std::wstring LibraryService::SettingsPath() const {
    return PathJoin(root_, L"preferences.txt");
}

std::wstring LibraryService::PinnedPath() const {
    return PathJoin(root_, L"pinned.txt");
}

std::wstring LibraryService::StagingPath() const {
    return PathJoin(root_, L"staging.txt");
}

void LibraryService::RequestStop() {
    if (pin_drop_) {
        pin_drop_->target->Revoke();
    }
    if (drag_target_) {
        drag_target_->Revoke();
    }
    if (pin_job_) {
        pin_job_->RequestStop();
    }
    if (drag_move_job_) {
        drag_move_job_->RequestStop();
    }
}

void LibraryService::JoinFor(uint64_t deadline) {
    if (pin_job_) {
        pin_job_->JoinFor(app_support::RemainingMs(deadline));
    }
    if (drag_move_job_) {
        drag_move_job_->JoinFor(app_support::RemainingMs(deadline));
    }
}

void LibraryService::Flush() {
    if (persistence_) {
        persistence_->Flush();
        if (persistence_->failure_count() > 0 || persistence_->dirty()) {
            // 失败经结果通道可见：退出日志带上未落盘计数
            Log::Error("退出时仍有快照未落盘: failures=" +
                       std::to_string(persistence_->failure_count()));
        }
    }
}

void LibraryService::ResetJobs() {
    if (drag_target_) {
        drag_target_->Revoke();
    }
    pin_job_.reset();
    drag_move_job_.reset();
    drag_target_.reset();
}

void LibraryService::InvalidatePinDrop() {
    if (pin_drop_) {
        // 共享状态与 App 解耦：置为不可用后，被分离的线程不会再投递结果
        std::lock_guard<std::mutex> lock(pin_drop_->mutex);
        pin_drop_->alive = false;
        pin_drop_->target->Revoke();
        pin_drop_->results.clear();
    }
}

}  // namespace gw
