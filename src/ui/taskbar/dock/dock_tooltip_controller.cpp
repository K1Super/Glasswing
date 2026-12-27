#include "ui/taskbar/dock/dock_tooltip_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include "ui/taskbar/dock/dock_preview.h"

namespace gw {

void DockTooltipController::Attach(TooltipWindow* tooltip) {
    domains_.session.tooltip_ = tooltip;
}

void DockTooltipController::ArmTooltipTimer() {
    if (domains_.interaction.tooltip_armed_ || !domains_.interaction.cursor_inside_ || domains_.interaction.pressed_ || domains_.interaction.dragging_ || domains_.interaction.external_drag_) {
        return;
    }
    // 浮层仲裁：菜单独占、预览驻留期间与提示自身已显示时都不再布防
    const DockOverlay active = ResolveDockOverlay(
        domains_.session.menu_ != nullptr && domains_.session.menu_->open(),
        domains_.session.preview_ != nullptr && domains_.session.preview_->occupying(),
        domains_.session.tooltip_ != nullptr && domains_.session.tooltip_->presented());
    if (active == DockOverlay::Tooltip || !DockOverlayAllows(DockOverlay::Tooltip, active)) {
        return;
    }
    // 触摸抬起后光标可能已不在任务栏上，布防前以真实光标位置复核，
    // 避免松手 420ms 后在指针所在处凭空弹出提示或预览。
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(view_.window_handle(), &window);
    if (PtInRect(&window, cursor) == FALSE) {
        return;
    }
    SetTimer(view_.window_handle(), dock_timers::kHover, 420, nullptr);
    domains_.interaction.tooltip_armed_ = true;
}

void DockTooltipController::DisarmTooltipTimer() {
    if (!domains_.interaction.tooltip_armed_) {
        return;
    }
    KillTimer(view_.window_handle(), dock_timers::kHover);
    domains_.interaction.tooltip_armed_ = false;
}

void DockTooltipController::ShowTooltipForHover() {
    if (!domains_.interaction.cursor_inside_ || domains_.interaction.dragging_ || domains_.interaction.external_drag_ ||
        domains_.session.tooltip_ == nullptr) {
        return;
    }
    const DockOverlay active = ResolveDockOverlay(
        domains_.session.menu_ != nullptr && domains_.session.menu_->open(),
        domains_.session.preview_ != nullptr && domains_.session.preview_->occupying(),
        domains_.session.tooltip_->presented());
    if (!DockOverlayAllows(DockOverlay::Tooltip, active)) {
        return;
    }
    if (domains_.interaction.hover_model_ < 0) {
        return;
    }
    const DockApp* app = view_.app_at(domains_.interaction.hover_model_);
    if (app == nullptr) {
        return;
    }
    const DockCell* cell = nullptr;
    for (const auto& candidate : domains_.layout.layout_.cells) {
        if (candidate.model_index == domains_.interaction.hover_model_) {
            cell = &candidate;
            break;
        }
    }
    if (cell == nullptr) {
        return;
    }
    domains_.interaction.tooltip_model_ = domains_.interaction.hover_model_;
    const RECT anchor = view_.icon_screen_rect(*cell);
    HMONITOR monitor = MonitorFromPoint(POINT{(anchor.left + anchor.right) / 2, anchor.top},
                                        MONITOR_DEFAULTTONEAREST);
    domains_.session.tooltip_->ShowTip(app->name, anchor, monitor);
}

void DockTooltipController::HideTooltip() {
    domains_.interaction.tooltip_model_ = -1;
    DisarmTooltipTimer();
    if (domains_.session.tooltip_ != nullptr) {
        domains_.session.tooltip_->HideTip();
    }
}

void DockTooltipController::OnHoverTimer() {
    KillTimer(view_.window_handle(), dock_timers::kHover);
    domains_.interaction.tooltip_armed_ = false;
    peers_.preview->ShowHoverContent();
}

}  // namespace gw
