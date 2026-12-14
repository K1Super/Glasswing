#include "ui/taskbar/dock_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/core/geometry.h"

#include <algorithm>
#include <cmath>

namespace gw {

void DockWindow::UpdateHoverFromPoint(float x, float y) {
    const int cell = HitDockCell(layout_, x, y);
    const bool brand = cell < 0 && HitDockBrand(layout_, x, y);
    const int next_hover = cell;
    const bool next_brand = brand;
    const DockApp* app = next_hover >= 0 ? AppAt(next_hover) : nullptr;
    const std::wstring next_key = app != nullptr ? app->key : std::wstring();
    if (next_hover == hover_model_ && next_brand == hover_brand_ &&
        next_key == hover_key_) {
        return;
    }
    hover_model_ = next_hover;
    hover_brand_ = next_brand;
    hover_key_ = next_key;
    const int id = hover_brand_ ? 0 : (hover_model_ >= 0 ? hover_model_ + 1 : -1);
    hover_.Set(id);
    // 悬停目标变化：先撤下旧提示，再按新目标重新布防
    HideTooltip();
    ArmTooltipTimer();
    StartFrames();
    Refresh();
}

void DockWindow::OnMouseMove(POINT point) {
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    cursor_x_ = x;
    cursor_y_ = y;
    cursor_inside_ = true;
    // 光标每移动一次都推进帧循环，让弹簧倍率连续跟随而不是等悬停目标切换
    StartFrames();

    if (pressed_ && !dragging_ && pressed_model_ >= 0) {
        POINT cursor{};
        GetCursorPos(&cursor);
        const int dx = cursor.x - press_screen_.x;
        const int dy = cursor.y - press_screen_.y;
        if (dx * dx + dy * dy >= 25) {
            StartReorder();
        }
    }
    if (dragging_) {
        UpdateReorder(x);
        return;
    }
    UpdateHoverFromPoint(x, y);
    // 同一图标内移动不会改变悬停目标，必须在此补布防，否则提示被隐藏后不再出现
    ArmTooltipTimer();
    StartFrames();
}

void DockWindow::OnMouseLeave() {
    cursor_inside_ = false;
    // 离开后仍要推进弹簧回落到静止倍率
    StartFrames();
    DisarmTooltipTimer();
    if (pressed_ || dragging_) {
        return;
    }
    if (hover_model_ >= 0 || hover_brand_) {
        hover_model_ = -1;
        hover_brand_ = false;
        hover_key_.clear();
        hover_.Set(-1);
        HideTooltip();
        StartFrames();
        Refresh();
    }
}

void DockWindow::OnLeftButtonDown(POINT point) {
    if (!HitTest(point)) {
        return;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const int cell = HitDockCell(layout_, x, y);
    const bool brand = cell < 0 && HitDockBrand(layout_, x, y);
    if (cell < 0 && !brand) {
        return;
    }
    pressed_ = true;
    pressed_model_ = cell;
    pressed_brand_ = brand;
    if (brand) {
        // 徽记是展示元素：按下只触发一次振翅脉冲，不执行任何导航动作
        logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse);
    }
    const DockApp* pressed_app = cell >= 0 ? AppAt(cell) : nullptr;
    pressed_key_ = pressed_app != nullptr ? pressed_app->key : std::wstring();
    GetCursorPos(&press_screen_);
    SetCapture(hwnd());
    HideTooltip();
    Refresh();
}

bool DockWindow::OnLeftButtonUp(POINT point) {
    if (!pressed_ && !dragging_) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const std::wstring pressed_key = pressed_key_;
    const bool was_dragging = dragging_;

    pressed_ = false;
    pressed_model_ = -1;
    pressed_brand_ = false;
    pressed_key_.clear();

    if (was_dragging) {
        FinishReorder();
    } else {
        if (!pressed_key.empty()) {
            // 以稳定键判定点击目标：模型重建导致下标移动也不会激活错误应用
            const int cell = HitDockCell(layout_, x, y);
            const DockApp* app = cell >= 0 ? AppAt(cell) : nullptr;
            if (app != nullptr && app->key == pressed_key) {
                if (app->running) {
                    host_.DockActivate(*app);
                } else {
                    launch_model_ = cell;
                    launch_started_ = AnimationClockSeconds();
                    launch_animating_ = true;
                    StartFrames();
                    host_.DockLaunch(*app);
                }
            }
        }
    }

    releasing_capture_ = true;
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    releasing_capture_ = false;
    StartFrames();
    ArmTooltipTimer();
    Refresh();
    return true;
}

void DockWindow::OnRightClick(POINT point) {
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const int cell = HitDockCell(layout_, x, y);
    if (cell < 0) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(hwnd(), &window);
    // 菜单整体浮在任务栏之上，而不是压住图标本身。
    OpenMenuFor(cell, POINT{cursor.x, window.top});
}

void DockWindow::OnCaptureChanged() {
    if (releasing_capture_) {
        return;
    }
    if (pressed_ || dragging_) {
        CancelInteraction();
    }
}

void DockWindow::StartReorder() {
    const int index = FindModelIndexByKey(pressed_key_);
    const DockApp* app = index >= 0 ? AppAt(index) : nullptr;
    if (app == nullptr || !app->pinned || app->pinned_index < 0) {
        return;
    }
    dragging_ = true;
    drag_key_ = app->key;
    drag_from_pinned_ = app->pinned_index;
    drag_model_ = index;
    drag_insert_ = drag_from_pinned_;
    drag_x_ = cursor_x_;
    hover_model_ = -1;
    hover_brand_ = false;
    hover_key_.clear();
    hover_.Set(-1);
    HideTooltip();
    StartFrames();
    Refresh();
}

void DockWindow::UpdateReorder(float x) {
    const float left = metric::kWindowPad + metric::kDockPadX;
    const float right = metric::kWindowPad + std::max(metric::kDockPadX,
                                                      width_current_ - metric::kWindowPad -
                                                          metric::kDockPadX);
    drag_x_ = std::clamp(x, left, right);
    drag_insert_ = PinnedInsertionIndex(layout_, drag_x_);
    StartFrames();
    Refresh();
}

void DockWindow::FinishReorder() {
    if (!dragging_) {
        return;
    }
    const int from = drag_from_pinned_;
    const int insert = drag_insert_;
    int to = insert > from ? insert - 1 : insert;
    to = std::clamp(to, 0, std::max(0, model_.pinned_count - 1));

    dragging_ = false;
    drag_key_.clear();
    drag_from_pinned_ = -1;
    drag_model_ = -1;
    drag_insert_ = -1;
    for (float& shift : shifts_) {
        shift = 0.0f;
    }
    Refresh();
    if (from >= 0 && to != from) {
        host_.DockMovePinned(from, to);
    }
    StartFrames();
}

void DockWindow::CancelInteraction() {
    pressed_ = false;
    pressed_model_ = -1;
    pressed_key_.clear();
    pressed_brand_ = false;
    dragging_ = false;
    drag_key_.clear();
    drag_from_pinned_ = -1;
    drag_model_ = -1;
    drag_insert_ = -1;
    for (float& shift : shifts_) {
        shift = 0.0f;
    }
    releasing_capture_ = true;
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    releasing_capture_ = false;
    HideTooltip();
    Refresh();
}

}  // namespace gw
