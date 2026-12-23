#include "app/library_service.h"

#include "app/app.h"
#include "app/support/lifecycle_support.h"
#include "base/log.h"
#include "base/messages.h"
#include "base/win_util.h"
#include "platform/dragdrop/drag_source.h"
#include "platform/runtime/async_job.h"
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
    std::atomic<HWND> notify{nullptr};
    std::atomic<bool> alive{true};
};

namespace {

// 无法解析的存储文件先备份再继续：宁可让用户恢复旧数据，也不能被后续保存静默覆盖
void PreserveUnreadableStore(const std::wstring& path) {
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
        Log::Warn("存储文件无法解析，已备份: " + WideToUtf8(backup));
    } else {
        Log::Warn("存储文件无法解析且备份失败: " + WideToUtf8(path));
    }
}

}  // namespace

LibraryService::LibraryService(App& owner) : owner_(owner) {}

LibraryService::~LibraryService() = default;

void LibraryService::Load() {
    // 只有格式损坏才备份重建；文件缺失是首次运行，读取失败是环境问题
    const auto report_store = [](store::ReadStatus status, const std::wstring& path) {
        if (status == store::ReadStatus::Malformed) {
            PreserveUnreadableStore(path);
        } else if (status == store::ReadStatus::Unreadable) {
            Log::Warn("存储读取失败，暂以默认值运行: " + WideToUtf8(path));
        }
    };
    report_store(owner_.preferences_.Load(SettingsPath()), SettingsPath());
    report_store(pinned_.Load(PinnedPath()), PinnedPath());
    report_store(staging_.Load(StagingPath()), StagingPath());
    persistence_ = std::make_unique<Persistence>();
}

void LibraryService::InitializePinDrop(HWND host) {
    // 拖入固定的共享状态在窗口就绪后建立：工作线程只依赖它，不依赖 App 自身
    pin_drop_ = std::make_shared<PinDropState>();
    pin_drop_->notify = host;
}

void LibraryService::CreateJobs(HWND host) {
    pin_job_ = std::make_unique<AsyncJob>();
    // 拖出移动收尾独立成线：外壳删除可能落在网络路径上，
    // 与图标提取共用队列会让一次慢删除拖住全部图标管线
    drag_move_job_ = std::make_unique<AsyncJob>(
        [host]() { PostMessageW(host, msg::kStagingMoveDone, 0, 0); });
}

void LibraryService::ApplyPinDropResult(PinDropResult& result) {
    // 目标应用可能正以另一种身份形式运行：采用运行中的身份键，杜绝同应用并存两个格子
    const auto snapshot = owner_.catalog_.Current();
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
    owner_.RebuildDock();
    owner_.PreloadPinnedIcons();
}

void LibraryService::AddStagedFiles(const std::vector<std::wstring>& paths) {
    bool changed = false;
    for (const auto& path : paths) {
        if (staging_.Add(path)) {
            changed = true;
        }
    }
    if (!changed) {
        return;
    }
    QueueStagingSave();
    if (owner_.island_) {
        // 图标请求由灵动岛按当前 DPI 发起：暂存页可见时立即提取新条目
        owner_.island_->OnStagingChanged();
    }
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
    const HWND host = owner_.host_;
    std::shared_ptr<StagingMoveQueue> queue = drag_move_queue_;
    if (!drag_move_job_->SubmitCommand([queue, host, target, delete_required]() {
            // 跨进程确认与外壳删除全部在工作线程执行：
            // 存在性查询与 SHFileOperation 在网络路径上都可能是秒级阻塞
            SourceMoveOps ops;
            ops.presence = [](const std::wstring& item) {
                return QueryPathPresence(item);
            };
            ops.remove = [](const std::wstring& item) {
                return RemovePathViaShell(item);
            };
            const bool moved = ConfirmSourceMoved({target}, delete_required, ops);
            {
                std::lock_guard<std::mutex> lock(queue->mutex);
                queue->results.emplace_back(target, moved);
            }
            PostMessageW(host, msg::kStagingMoveDone, 0, 0);
        })) {
        // 队列已满：保留条目并给出真实反馈，绝不静默吞掉失败
        if (owner_.island_) {
            owner_.island_->NotifyMoveFinalized(false);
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
            if (owner_.island_) {
                owner_.island_->NotifyMoveFinalized(false);
            }
            continue;
        }
        if (!staging_.Remove(path)) {
            // 条目已被用户提前移除或清空：数据一致，无需反馈
            continue;
        }
        if (owner_.file_status_) {
            owner_.file_status_->Forget(path);
        }
        QueueStagingSave();
        if (owner_.island_) {
            owner_.island_->NotifyMoveFinalized(true);
        }
    }
}

bool LibraryService::RemoveStagedFile(const std::wstring& path) {
    if (staging_.Remove(path)) {
        if (owner_.file_status_) {
            owner_.file_status_->Forget(path);
        }
        QueueStagingSave();
        owner_.island_->OnStagingChanged();
        return true;
    }
    return false;
}

void LibraryService::ClearStagedFiles() {
    if (owner_.file_status_) {
        for (const auto& path : staging_.items()) {
            owner_.file_status_->Forget(path);
        }
    }
    staging_.Clear();
    QueueStagingSave();
    owner_.island_->OnStagingChanged();
}

void LibraryService::QueuePinnedSave() {
    if (persistence_) {
        persistence_->Queue(PinnedPath(), pinned_.Serialize());
    }
}

void LibraryService::QueueStagingSave() {
    if (persistence_) {
        persistence_->Queue(StagingPath(), staging_.Serialize());
    }
}

void LibraryService::QueuePreferencesSave() {
    if (persistence_) {
        persistence_->Queue(SettingsPath(), owner_.preferences_.Serialize());
    }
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
    owner_.RebuildDock();
    owner_.PreloadPinnedIcons();
}

void LibraryService::DockUnpin(const std::wstring& key) {
    if (!pinned_.Remove(key)) {
        return;
    }
    QueuePinnedSave();
    owner_.RebuildDock();
}

void LibraryService::DockMovePinned(int from, int to) {
    if (!pinned_.Move(from, to)) {
        return;
    }
    QueuePinnedSave();
    owner_.RebuildDock();
}

void LibraryService::DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index) {
    if (!pin_job_ || !pin_drop_ || paths.empty()) {
        return;
    }
    const std::vector<std::wstring> copy = paths;
    const int index = std::max(0, insert_index);
    const std::shared_ptr<PinDropState> state = pin_drop_;
    if (!pin_job_->SubmitCommand([state, copy, index]() {
            if (!state->alive.load()) {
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
            const HWND host = state->notify.load();
            if (host == nullptr || !PostMessageW(host, msg::kPinDropReady, 0, 0)) {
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
    }
}

void LibraryService::ResetJobs() {
    pin_job_.reset();
    drag_move_job_.reset();
}

void LibraryService::InvalidatePinDrop() {
    if (pin_drop_) {
        // 共享状态与 App 解耦：置为不可用后，被分离的线程不会再投递结果
        std::lock_guard<std::mutex> lock(pin_drop_->mutex);
        pin_drop_->alive = false;
        pin_drop_->notify = nullptr;
        pin_drop_->results.clear();
    }
}

}  // namespace gw
