// 灵动岛动作职责：把已确认的命中结果翻译成媒体、剪贴板与暂存动作，
// 并在调用可能同步刷新列表的外部回调前结束按下与捕获状态。
#include "ui/island/island_window.h"

#include "ui/core/frame_clock.h"

namespace gw {

// 动作执行职责：把已确认的命中结果翻译成平台语义动作与用户反馈。
// 所有会改动列表的动作都在调用外部回调前先结束本窗口的按下/捕获状态，
// 避免回调同步刷新列表时留下悬空的按下目标。
void IslandWindow::HandleClipboardClick(std::uint64_t id) {
    if (id == 0) {
        return;
    }
    // Copy 返回 false 表示任务队列拒绝，不能给出“已复制”的假反馈
    if (clipboard_.Copy(id)) {
        copied_id_ = id;
        copied_until_ = AnimationClockSeconds() + 1.2;
        StartFeedbackTimer(1200);
        Refresh();
    }
}

void IslandWindow::ActivateHit(const IslandHit& hit) {
    // 任何非清空动作都撤销清空确认，避免确认态跨操作残留
    if (hit.kind != IslandHit::Kind::Clear) {
        DisarmClear();
    }
    switch (hit.kind) {
        case IslandHit::Kind::Expand:
            SetState(IslandState::Expanded);
            return;
        case IslandHit::Kind::PeekPlay:
        case IslandHit::Kind::Play: {
            const MediaSnapshot* snapshot = MediaNow();
            if (snapshot != nullptr && snapshot->can_toggle) {
                media_.TogglePlayPause();
            }
            return;
        }
        case IslandHit::Kind::Tab:
            if (hit.index >= 0 && hit.index < 3) {
                HandleTab(static_cast<IslandTab>(hit.index));
            }
            return;
        case IslandHit::Kind::Previous: {
            const MediaSnapshot* snapshot = MediaNow();
            if (snapshot != nullptr && snapshot->can_previous) {
                media_.SkipPrevious();
            }
            return;
        }
        case IslandHit::Kind::Next: {
            const MediaSnapshot* snapshot = MediaNow();
            if (snapshot != nullptr && snapshot->can_next) {
                media_.SkipNext();
            }
            return;
        }
        case IslandHit::Kind::Progress:
            return;
        case IslandHit::Kind::Clear:
            ArmOrConfirmClear(tab_ == IslandTab::Files);
            return;
        case IslandHit::Kind::ClipboardRow: {
            const auto& entries = clipboard_.entries();
            if (hit.index >= 0 && hit.index < static_cast<int>(entries.size())) {
                HandleClipboardClick(entries[static_cast<size_t>(hit.index)].id);
            }
            return;
        }
        case IslandHit::Kind::FileRow: {
            const auto& files = staging_.items();
            if (hit.index >= 0 && hit.index < static_cast<int>(files.size())) {
                selected_file_ = files[static_cast<size_t>(hit.index)];
                Refresh();
            }
            return;
        }
        case IslandHit::Kind::FileShow: {
            const auto& files = staging_.items();
            if (hit.index >= 0 && hit.index < static_cast<int>(files.size()) &&
                actions_.reveal_path) {
                actions_.reveal_path(files[static_cast<size_t>(hit.index)]);
            }
            return;
        }
        case IslandHit::Kind::FileRemove: {
            const auto& files = staging_.items();
            if (hit.index >= 0 && hit.index < static_cast<int>(files.size())) {
                const std::wstring path = files[static_cast<size_t>(hit.index)];
                if (selected_file_ == path) {
                    selected_file_.clear();
                }
                CancelPress();
                if (actions_.remove_file) {
                    actions_.remove_file(path);
                }
            }
            return;
        }
        case IslandHit::Kind::ListSurface:
        case IslandHit::Kind::Blank:
            Dismiss();
            return;
        case IslandHit::Kind::None:
            return;
    }
}

void IslandWindow::ArmOrConfirmClear(bool files) {
    const double now = AnimationClockSeconds();
    bool& armed = files ? files_clear_armed_ : clipboard_clear_armed_;
    bool& other = files ? clipboard_clear_armed_ : files_clear_armed_;
    if (!armed || now >= clear_armed_until_) {
        armed = true;
        other = false;
        clear_armed_until_ = now + island_timing::kClearArmSeconds;
        StartFeedbackTimer(static_cast<UINT>(island_timing::kClearArmSeconds * 1000.0f));
        Refresh();
        return;
    }
    armed = false;
    other = false;
    clear_armed_until_ = 0.0;
    if (files) {
        if (actions_.clear_files) {
            actions_.clear_files();
        }
        ShowToast(L"已清空暂存", true);
    } else {
        clipboard_.Clear();
        ShowToast(L"已清空剪贴板", true);
    }
    Refresh();
}

}  // namespace gw
