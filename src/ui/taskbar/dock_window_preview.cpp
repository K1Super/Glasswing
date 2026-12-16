#include "ui/taskbar/dock_window.h"

#include "ui/core/theme.h"
#include "ui/taskbar/dock_preview.h"

#include <cmath>

namespace gw {

const DockCell* DockWindow::CellForModel(int model_index) const {
    for (const auto& cell : layout_.cells) {
        if (cell.model_index == model_index) {
            return &cell;
        }
    }
    return nullptr;
}

POINT DockWindow::PreviewAnchor(int model_index) const {
    POINT anchor{0, 0};
    RECT window{};
    GetWindowRect(hwnd(), &window);
    const float scale = DpiScale();
    // 预览从任务栏玻璃上沿向上展开；图标中心只决定水平位置
    anchor.y = window.top + static_cast<LONG>(std::lround(metric::kWindowPad * scale));
    const DockCell* cell = CellForModel(model_index);
    if (cell != nullptr) {
        const float center_x = (cell->cell.left + cell->cell.right) * 0.5f;
        anchor.x = window.left + static_cast<LONG>(std::lround(center_x * scale));
    }
    return anchor;
}

void DockWindow::ShowHoverContent() {
    if (!cursor_inside_ || dragging_ || external_drag_) {
        return;
    }
    if (menu_ != nullptr && menu_->open()) {
        return;
    }
    const DockApp* app = AppAt(hover_model_);
    if (app == nullptr) {
        return;
    }
    const bool previewable = app->running && !app->windows.empty() && preview_ != nullptr &&
                             !preview_->suppressed(app->key);
    if (!previewable) {
        ShowTooltipForHover();
        return;
    }
    const DockCell* cell = CellForModel(hover_model_);
    if (cell == nullptr) {
        return;
    }
    HideTooltip();
    if (!preview_->Present(*app, PreviewAnchor(hover_model_), IconScreenRect(*cell))) {
        // 没有可渲染画面（如 cloaked 最小化窗口）：回退到应用提示，不展示空预览
        ShowTooltipForHover();
    }
}

void DockWindow::DismissPreview(bool immediate) {
    if (preview_ != nullptr) {
        preview_->Dismiss(immediate);
    }
}

void DockWindow::NotifyPreviewHover(const DockApp* app) {
    if (preview_ != nullptr) {
        preview_->OnHoverChanged(app);
    }
}

void DockWindow::NotifyPreviewModel() {
    if (preview_ != nullptr) {
        preview_->OnModelChanged(model_);
    }
}

void DockWindow::ReanchorPreview() {
    if (preview_ == nullptr || !preview_->occupying()) {
        return;
    }
    const DockCell* cell = CellForModel(hover_model_);
    if (cell == nullptr) {
        DismissPreview(false);
        return;
    }
    preview_->Reanchor(PreviewAnchor(hover_model_), IconScreenRect(*cell));
}

void DockWindow::OnPreviewHidden() {
    if (cursor_inside_ || pressed_ || dragging_) {
        return;
    }
    if (hover_model_ < 0 && !hover_brand_) {
        return;
    }
    hover_model_ = -1;
    hover_brand_ = false;
    hover_key_.clear();
    hover_.Set(-1);
    StartFrames();
    Refresh();
}

void DockWindow::OnPreviewActivate(HWND window) {
    host_.DockActivateWindow(window);
}

void DockWindow::OnPreviewClose(HWND window) {
    host_.DockCloseWindows({RunningWindow{window, std::wstring()}});
}

void DockWindow::OnPreviewContext(const DockApp& app, POINT point) {
    OpenMenuForApp(app, point);
}

}  // namespace gw
