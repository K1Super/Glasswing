#include "ui/taskbar/dock/dock_drop_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include <algorithm>

namespace gw {

void DockDropController::ExternalDragEnter(std::vector<std::wstring> paths) {
    owner_.external_paths_ = std::move(paths);
    owner_.external_drag_ = true;
    owner_.external_acceptable_ = false;
    owner_.external_insert_ = 0;
    owner_.tooltip_controller_.HideTooltip();
    owner_.preview_coordinator_.DismissPreview(true);
    if (owner_.menu_ != nullptr && owner_.menu_->open()) {
        owner_.menu_->Close();
    }
    owner_.Refresh();
}

void DockDropController::ExternalDragOver(POINT screen_point, bool acceptable) {
    if (!owner_.external_drag_) {
        return;
    }
    owner_.external_acceptable_ = acceptable;
    RECT window{};
    GetWindowRect(owner_.hwnd(), &window);
    const float scale = owner_.DpiScale();
    const float x = static_cast<float>(screen_point.x - window.left) / (scale > 0 ? scale : 1.0f);
    owner_.external_insert_ = PinnedInsertionIndex(owner_.layout_, x);
    owner_.Refresh();
}

void DockDropController::ExternalDragLeave() {
    owner_.external_drag_ = false;
    owner_.external_acceptable_ = false;
    owner_.external_paths_.clear();
    owner_.external_insert_ = -1;
    owner_.Refresh();
}

void DockDropController::ExternalDrop(POINT, bool acceptable) {
    const std::vector<std::wstring> paths = owner_.external_paths_;
    const int insert = owner_.external_insert_;
    owner_.external_drag_ = false;
    owner_.external_acceptable_ = false;
    owner_.external_paths_.clear();
    owner_.external_insert_ = -1;
    owner_.Refresh();
    if (acceptable && !paths.empty()) {
        owner_.host_.DockAddDroppedPaths(paths, std::max(0, insert));
    }
}

}  // namespace gw
