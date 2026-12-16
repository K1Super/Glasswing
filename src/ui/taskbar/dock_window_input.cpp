#include "ui/taskbar/dock_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/core/geometry.h"
#include "ui/taskbar/dock_preview.h"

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
    if (preview_ != nullptr && preview_->holding(hover_key_) && next_hover < 0 && !next_brand) {
        // 指针仍在任务栏内部的过渡边距（图标上方的空白）：保留当前悬停目标，
        // 让指针可以平滑移动到预览面板；真正离开由预览驻留判定统一裁决。
        return;
    }
    if (next_hover == hover_model_ && next_brand == hover_brand_ &&
        next_key == hover_key_) {
        return;
    }
    hover_model_ = next_hover;
    hover_brand_ = next_brand;
    hover_key_ = next_key;
    const int id = hover_brand_ ? 0 : (hover_model_ >= 0 ? hover_model_ + 1 : -1);
    hover_.Set(id);
    // 悬停目标变化：先撤下旧提示与旧预览，再按新目标重新布防
    HideTooltip();
    NotifyPreviewHover(app);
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
    if (preview_ != nullptr && preview_->holding(hover_key_)) {
        // 指针进入预览面板期间保持任务栏选中态与放大；
        // 是否真正离开由预览的驻留判定统一裁决，避免跨窗口间隙误清状态。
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
    DismissPreview(true);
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
        // 拖离任务栏后释放即取消固定；落在栏内则按新顺序落位
        FinishReorder(ReleasedOutside(point));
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
                    launch_key_ = app->key;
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
    const DockApp* app = AppAt(cell);
    if (app == nullptr) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(hwnd(), &window);
    // 菜单以图标为锚：水平居中于该图标，竖直从图标上沿展开
    POINT anchor{cursor.x, window.top};
    for (const auto& candidate : layout_.cells) {
        if (candidate.model_index == cell) {
            const RECT icon = IconScreenRect(candidate);
            anchor = POINT{(icon.left + icon.right) / 2, icon.top};
            break;
        }
    }
    OpenMenuForApp(*app, anchor);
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
    DismissPreview(true);
    StartFrames();
    Refresh();
}

void DockWindow::UpdateReorder(float x) {
    // 溢出滚动时拖动范围收敛到可视区：靠近边缘先自动滚动，再解析插入位置
    if (layout_.scroll_max > 0.0f && layout_.viewport.width() > 0.0f) {
        constexpr float kEdge = 26.0f;
        const float left_edge = layout_.viewport.left + kEdge;
        const float right_edge = layout_.viewport.right - kEdge;
        if (x < left_edge) {
            ScrollDockBy((x - left_edge) * 0.9f);
        } else if (x > right_edge) {
            ScrollDockBy((x - right_edge) * 0.9f);
        }
    }
    float left = metric::kWindowPad + metric::kDockPadX;
    float right = metric::kWindowPad + std::max(metric::kDockPadX,
                                                width_current_ - metric::kWindowPad -
                                                    metric::kDockPadX);
    if (layout_.scroll_max > 0.0f && layout_.viewport.width() > 0.0f) {
        left = layout_.viewport.left;
        right = layout_.viewport.right;
    }
    drag_x_ = std::clamp(x, left, right);
    drag_insert_ = PinnedInsertionIndex(layout_, drag_x_);
    StartFrames();
    Refresh();
}

void DockWindow::ScrollDockBy(float delta_dip) {
    if (layout_.scroll_max <= 0.0f) {
        return;
    }
    const float next = std::clamp(scroll_offset_ + delta_dip, 0.0f, layout_.scroll_max);
    if (std::abs(next - scroll_offset_) < 0.5f) {
        return;
    }
    scroll_offset_ = next;
    layout_ = ComputeDockLayout(model_, MaxWidthDip(), scroll_offset_);
    scroll_offset_ = layout_.scroll_offset;
    // 溢出滚动后图标格位整体位移，旧预览的锚点与卡片已不对应，直接收起
    DismissPreview(false);
    Refresh();
}

void DockWindow::OnMouseWheel(POINT point, int delta) {
    (void)point;
    if (layout_.scroll_max <= 0.0f || delta == 0) {
        return;
    }
    // 滚轮向上查看前面的图标，向下查看后面的图标
    ScrollDockBy(delta > 0 ? -48.0f : 48.0f);
}

void DockWindow::FinishReorder(bool leave_dock) {
    if (!dragging_) {
        return;
    }
    const int from = drag_from_pinned_;
    const int insert = drag_insert_;
    const std::wstring key = drag_key_;
    int to = insert > from ? insert - 1 : insert;
    to = std::clamp(to, 0, std::max(0, model_.pinned_count - 1));

    // 记录释放瞬间每个图标的视觉中心：模型更新后按稳定键换算位移，落位才是连续动画
    settle_from_.clear();
    settle_from_.reserve(model_.apps.size());
    for (size_t i = 0; i < model_.apps.size() && i < layout_.cells.size(); ++i) {
        const float shift = i < shifts_.size() ? shifts_[i] : 0.0f;
        const float center =
            (layout_.cells[i].cell.left + layout_.cells[i].cell.right) * 0.5f + shift;
        settle_from_.emplace_back(model_.apps[i].key, center);
    }
    for (auto& entry : settle_from_) {
        if (entry.first == key) {
            // 被拖图标拖动期间跟随光标浮动，落位从释放位置开始而不是原格位
            entry.second = drag_x_;
        }
    }

    dragging_ = false;
    drag_key_.clear();
    drag_from_pinned_ = -1;
    drag_model_ = -1;
    drag_insert_ = -1;
    if (from < 0 || leave_dock) {
        // 取消固定：图标直接从栏内消失，不做落位位移；排序不变
        settle_from_.clear();
        for (float& shift : shifts_) {
            shift = 0.0f;
        }
        Refresh();
        if (leave_dock && from >= 0) {
            host_.DockUnpin(key);
        }
        return;
    }
    if (to != from) {
        // 宿主同步重建模型：SetModel 内部会消费 settle_from_ 并生成落位位移
        host_.DockMovePinned(from, to);
    }
    if (!settle_from_.empty()) {
        // 原地释放（或宿主拒绝移动）：同样从释放位置缓动回格位
        ApplySettleOffsets();
    }
    StartFrames();
    Refresh();
}

void DockWindow::ApplySettleOffsets() {
    if (settle_from_.empty()) {
        return;
    }
    if (shifts_.size() != model_.apps.size()) {
        shifts_.assign(model_.apps.size(), 0.0f);
    }
    for (size_t i = 0; i < model_.apps.size() && i < layout_.cells.size(); ++i) {
        const float center = (layout_.cells[i].cell.left + layout_.cells[i].cell.right) * 0.5f;
        float released = center;
        for (const auto& entry : settle_from_) {
            if (entry.first == model_.apps[i].key) {
                released = entry.second;
                break;
            }
        }
        shifts_[i] = released - center;
    }
    settle_from_.clear();
}

bool DockWindow::ReleasedOutside(POINT client) const {
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width =
        static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    // 容差避免排序时的轻微越界被误判为拖出，只有明显离开玻璃表面才取消固定
    constexpr float kTolerance = 18.0f;
    return x < -kTolerance || y < -kTolerance || x > width + kTolerance ||
           y > height + kTolerance;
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
    DismissPreview(true);
    Refresh();
}

}  // namespace gw
