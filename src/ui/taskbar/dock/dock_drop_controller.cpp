#include "ui/taskbar/dock/dock_drop_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include <algorithm>

namespace gw {

void DockDropController::ExternalDragEnter(std::vector<std::wstring> paths) {
    domains_.interaction.external_paths_ = std::move(paths);
    domains_.interaction.external_drag_ = true;
    domains_.interaction.external_acceptable_ = false;
    domains_.interaction.external_insert_ = 0;
    peers_.tooltip->HideTooltip();
    peers_.preview->DismissPreview(true);
    if (domains_.session.menu_ != nullptr && domains_.session.menu_->open()) {
        domains_.session.menu_->Close();
    }
    view_.Invalidate();
}

void DockDropController::ExternalDragOver(POINT screen_point, bool acceptable) {
    if (!domains_.interaction.external_drag_) {
        return;
    }
    domains_.interaction.external_acceptable_ = acceptable;
    RECT window{};
    GetWindowRect(view_.window_handle(), &window);
    const float scale = view_.dpi_scale();
    const float x = static_cast<float>(screen_point.x - window.left) / (scale > 0 ? scale : 1.0f);
    domains_.interaction.external_insert_ = PinnedInsertionIndex(domains_.layout.layout_, x);
    view_.Invalidate();
}

void DockDropController::ExternalDragLeave() {
    domains_.interaction.external_drag_ = false;
    domains_.interaction.external_acceptable_ = false;
    domains_.interaction.external_paths_.clear();
    domains_.interaction.external_insert_ = -1;
    view_.Invalidate();
}

void DockDropController::ExternalDrop(POINT, bool acceptable) {
    const std::vector<std::wstring> paths = domains_.interaction.external_paths_;
    const int insert = domains_.interaction.external_insert_;
    domains_.interaction.external_drag_ = false;
    domains_.interaction.external_acceptable_ = false;
    domains_.interaction.external_paths_.clear();
    domains_.interaction.external_insert_ = -1;
    view_.Invalidate();
    if (acceptable && !paths.empty()) {
        DockHost* host = &services_.host;
        domains_.session.commands_.Post(
            [host, paths, insert] { host->DockAddDroppedPaths(paths, std::max(0, insert)); });
    }
}

}  // namespace gw
