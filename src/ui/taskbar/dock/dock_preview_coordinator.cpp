#include "ui/taskbar/dock/dock_preview_coordinator.h"
#include "ui/taskbar/dock/dock_window.h"

#include "ui/core/theme/theme.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <cmath>

namespace gw {

const DockCell* DockPreviewCoordinator::CellForModel(int model_index) const {
    for (const auto& cell : owner_.layout_.cells) {
        if (cell.model_index == model_index) {
            return &cell;
        }
    }
    return nullptr;
}

POINT DockPreviewCoordinator::PreviewAnchor(int model_index) const {
    POINT anchor{0, 0};
    RECT window{};
    GetWindowRect(owner_.hwnd(), &window);
    const float scale = owner_.DpiScale();
    // 预览从任务栏玻璃上沿向上展开；图标中心只决定水平位置
    anchor.y = window.top + static_cast<LONG>(std::lround(metric::kWindowPad * scale));
    const DockCell* cell = CellForModel(model_index);
    if (cell != nullptr) {
        const float center_x = (cell->cell.left + cell->cell.right) * 0.5f;
        anchor.x = window.left + static_cast<LONG>(std::lround(center_x * scale));
    }
    return anchor;
}

void DockPreviewCoordinator::ShowHoverContent() {
    if (!owner_.cursor_inside_ || owner_.dragging_ || owner_.external_drag_) {
        return;
    }
    if (owner_.menu_ != nullptr && owner_.menu_->open()) {
        return;
    }
    const DockApp* app = owner_.AppAt(owner_.hover_model_);
    if (app == nullptr) {
        return;
    }
    const bool previewable = app->running && !app->windows.empty() && owner_.preview_ != nullptr &&
                             !owner_.preview_->suppressed(app->key);
    if (!previewable) {
        owner_.tooltip_controller_.ShowTooltipForHover();
        return;
    }
    const DockCell* cell = CellForModel(owner_.hover_model_);
    if (cell == nullptr) {
        return;
    }
    owner_.tooltip_controller_.HideTooltip();
    if (!owner_.preview_->Present(*app, PreviewAnchor(owner_.hover_model_), owner_.IconScreenRect(*cell))) {
        // 没有可渲染画面（如 cloaked 最小化窗口）：回退到应用提示，不展示空预览
        owner_.tooltip_controller_.ShowTooltipForHover();
    }
}

void DockPreviewCoordinator::DismissPreview(bool immediate) {
    if (owner_.preview_ != nullptr) {
        owner_.preview_->Dismiss(immediate);
    }
}

void DockPreviewCoordinator::NotifyPreviewHover(const DockApp* app) {
    if (owner_.preview_ != nullptr) {
        owner_.preview_->OnHoverChanged(app);
    }
}

void DockPreviewCoordinator::NotifyPreviewModel() {
    if (owner_.preview_ != nullptr) {
        owner_.preview_->OnModelChanged(owner_.model_);
    }
}

void DockPreviewCoordinator::ReanchorPreview() {
    if (owner_.preview_ == nullptr || !owner_.preview_->occupying()) {
        return;
    }
    const DockCell* cell = CellForModel(owner_.hover_model_);
    if (cell == nullptr) {
        DismissPreview(false);
        return;
    }
    owner_.preview_->Reanchor(PreviewAnchor(owner_.hover_model_), owner_.IconScreenRect(*cell));
}

void DockPreviewCoordinator::OnPreviewHidden() {
    if (owner_.cursor_inside_ || owner_.pressed_ || owner_.dragging_) {
        return;
    }
    if (owner_.hover_model_ < 0 && !owner_.hover_brand_) {
        return;
    }
    owner_.hover_model_ = -1;
    owner_.hover_brand_ = false;
    owner_.hover_key_.clear();
    owner_.hover_.Set(-1);
    owner_.StartFrames();
    owner_.Refresh();
}

void DockPreviewCoordinator::OnPreviewActivate(HWND window) {
    owner_.host_.DockActivateWindow(window);
}

void DockPreviewCoordinator::OnPreviewClose(HWND window) {
    owner_.host_.DockCloseWindows({RunningWindow{window, std::wstring()}});
}

void DockPreviewCoordinator::OnPreviewContext(const DockApp& app, POINT point) {
    owner_.menu_controller_.OpenMenuForApp(app, point);
}

}  // namespace gw
