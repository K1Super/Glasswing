#include "ui/taskbar/dock/dock_preview_coordinator.h"
#include "ui/taskbar/dock/dock_window.h"

#include "ui/core/theme/theme.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <cmath>

namespace gw {

const DockCell* DockPreviewCoordinator::CellForModel(int model_index) const {
    for (const auto& cell : domains_.layout.layout_.cells) {
        if (cell.model_index == model_index) {
            return &cell;
        }
    }
    return nullptr;
}

POINT DockPreviewCoordinator::PreviewAnchor(int model_index) const {
    POINT anchor{0, 0};
    RECT window{};
    GetWindowRect(view_.window_handle(), &window);
    const float scale = view_.dpi_scale();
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
    if (!domains_.interaction.cursor_inside_ || domains_.interaction.dragging_ || domains_.interaction.external_drag_) {
        return;
    }
    if (domains_.session.menu_ != nullptr && domains_.session.menu_->open()) {
        return;
    }
    const DockApp* app = view_.app_at(domains_.interaction.hover_model_);
    if (app == nullptr) {
        return;
    }
    const bool previewable = app->running && !app->windows.empty() && domains_.session.preview_ != nullptr &&
                             !domains_.session.preview_->suppressed(app->key);
    if (!previewable) {
        peers_.tooltip->ShowTooltipForHover();
        return;
    }
    const DockCell* cell = CellForModel(domains_.interaction.hover_model_);
    if (cell == nullptr) {
        return;
    }
    peers_.tooltip->HideTooltip();
    if (!domains_.session.preview_->Present(*app, PreviewAnchor(domains_.interaction.hover_model_), view_.icon_screen_rect(*cell))) {
        // 没有可渲染画面（如 cloaked 最小化窗口）：回退到应用提示，不展示空预览
        peers_.tooltip->ShowTooltipForHover();
    }
}

void DockPreviewCoordinator::DismissPreview(bool immediate) {
    if (domains_.session.preview_ != nullptr) {
        domains_.session.preview_->Dismiss(immediate);
    }
}

void DockPreviewCoordinator::NotifyPreviewHover(const DockApp* app) {
    if (domains_.session.preview_ != nullptr) {
        domains_.session.preview_->OnHoverChanged(app);
    }
}

void DockPreviewCoordinator::NotifyPreviewModel() {
    if (domains_.session.preview_ != nullptr) {
        domains_.session.preview_->OnModelChanged(domains_.model.model_);
    }
}

void DockPreviewCoordinator::ReanchorPreview() {
    if (domains_.session.preview_ == nullptr || !domains_.session.preview_->occupying()) {
        return;
    }
    const DockCell* cell = CellForModel(domains_.interaction.hover_model_);
    if (cell == nullptr) {
        DismissPreview(false);
        return;
    }
    domains_.session.preview_->Reanchor(PreviewAnchor(domains_.interaction.hover_model_), view_.icon_screen_rect(*cell));
}

void DockPreviewCoordinator::OnPreviewHidden() {
    if (domains_.interaction.cursor_inside_ || domains_.interaction.pressed_ || domains_.interaction.dragging_) {
        return;
    }
    if (domains_.interaction.hover_model_ < 0 && !domains_.interaction.hover_brand_) {
        return;
    }
    domains_.interaction.hover_model_ = -1;
    domains_.interaction.hover_brand_ = false;
    domains_.interaction.hover_key_.clear();
    domains_.interaction.hover_.Set(-1);
    view_.RequestFrames();
    view_.Invalidate();
}

void DockPreviewCoordinator::OnPreviewActivate(HWND window) {
    // 宿主动作入队：处理返回后统一结算，避免回调同步重入预览会话
    DockHost* host = &services_.host;
    domains_.session.commands_.Post([host, window] { host->DockActivateWindow(window); });
    // 预览面板不经过任务栏输入路径：请求一帧驱动队列结算
    view_.RequestFrames();
}

void DockPreviewCoordinator::OnPreviewClose(HWND window) {
    DockHost* host = &services_.host;
    domains_.session.commands_.Post(
        [host, window] { host->DockCloseWindows({RunningWindow{window, std::wstring()}}); });
    view_.RequestFrames();
}

void DockPreviewCoordinator::OnPreviewContext(const DockApp& app, POINT point) {
    peers_.menu->OpenMenuForApp(app, point);
}

}  // namespace gw
