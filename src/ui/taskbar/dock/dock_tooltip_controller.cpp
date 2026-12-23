#include "ui/taskbar/dock/dock_tooltip_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include "ui/taskbar/dock/dock_preview.h"

namespace gw {

void DockTooltipController::Attach(TooltipWindow* tooltip) {
    owner_.tooltip_ = tooltip;
}

void DockTooltipController::ArmTooltipTimer() {
    if (owner_.tooltip_armed_ || !owner_.cursor_inside_ || owner_.pressed_ || owner_.dragging_ || owner_.external_drag_) {
        return;
    }
    if (owner_.menu_ != nullptr && owner_.menu_->open()) {
        return;
    }
    if (owner_.preview_ != nullptr && owner_.preview_->occupying()) {
        return;
    }
    if (owner_.hover_model_ < 0) {
        return;
    }
    if (owner_.tooltip_ != nullptr && owner_.tooltip_->presented()) {
        return;
    }
    // 触摸抬起后光标可能已不在任务栏上，布防前以真实光标位置复核，
    // 避免松手 420ms 后在指针所在处凭空弹出提示或预览。
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(owner_.hwnd(), &window);
    if (PtInRect(&window, cursor) == FALSE) {
        return;
    }
    SetTimer(owner_.hwnd(), DockWindow::kHoverTimer, 420, nullptr);
    owner_.tooltip_armed_ = true;
}

void DockTooltipController::DisarmTooltipTimer() {
    if (!owner_.tooltip_armed_) {
        return;
    }
    KillTimer(owner_.hwnd(), DockWindow::kHoverTimer);
    owner_.tooltip_armed_ = false;
}

void DockTooltipController::ShowTooltipForHover() {
    if (!owner_.cursor_inside_ || owner_.dragging_ || owner_.external_drag_ ||
        (owner_.menu_ != nullptr && owner_.menu_->open()) || owner_.tooltip_ == nullptr) {
        return;
    }
    if (owner_.preview_ != nullptr && owner_.preview_->occupying()) {
        return;
    }
    if (owner_.hover_model_ < 0) {
        return;
    }
    const DockApp* app = owner_.AppAt(owner_.hover_model_);
    if (app == nullptr) {
        return;
    }
    const DockCell* cell = nullptr;
    for (const auto& candidate : owner_.layout_.cells) {
        if (candidate.model_index == owner_.hover_model_) {
            cell = &candidate;
            break;
        }
    }
    if (cell == nullptr) {
        return;
    }
    owner_.tooltip_model_ = owner_.hover_model_;
    const RECT anchor = owner_.IconScreenRect(*cell);
    HMONITOR monitor = MonitorFromPoint(POINT{(anchor.left + anchor.right) / 2, anchor.top},
                                        MONITOR_DEFAULTTONEAREST);
    owner_.tooltip_->ShowTip(app->name, anchor, monitor);
}

void DockTooltipController::HideTooltip() {
    owner_.tooltip_model_ = -1;
    DisarmTooltipTimer();
    if (owner_.tooltip_ != nullptr) {
        owner_.tooltip_->HideTip();
    }
}

void DockTooltipController::OnHoverTimer() {
    KillTimer(owner_.hwnd(), DockWindow::kHoverTimer);
    owner_.tooltip_armed_ = false;
    owner_.preview_coordinator_.ShowHoverContent();
}

}  // namespace gw
