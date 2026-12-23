#include "ui/taskbar/dock/dock_input_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/geometry/geometry.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <algorithm>
#include <cmath>

namespace gw {

bool DockInputController::HitTest(POINT client) const {
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width = static_cast<float>(owner_.final_rect().right - owner_.final_rect().left) * 96.0f / unit;
    const float height = static_cast<float>(owner_.final_rect().bottom - owner_.final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, metric::kDockRadius, x, y);
}

bool DockInputController::IsInteractive(POINT client) const {
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return HitDockBrand(owner_.layout_, x, y) || HitDockCell(owner_.layout_, x, y) >= 0;
}

void DockInputController::UpdateHoverFromPoint(float x, float y) {
    const int cell = HitDockCell(owner_.layout_, x, y);
    const bool brand = cell < 0 && HitDockBrand(owner_.layout_, x, y);
    const int next_hover = cell;
    const bool next_brand = brand;
    const DockApp* app = next_hover >= 0 ? owner_.AppAt(next_hover) : nullptr;
    const std::wstring next_key = app != nullptr ? app->key : std::wstring();
    if (owner_.preview_ != nullptr && owner_.preview_->holding(owner_.hover_key_) && next_hover < 0 && !next_brand) {
        // 指针仍在任务栏内部的过渡边距（图标上方的空白）：保留当前悬停目标，
        // 让指针可以平滑移动到预览面板；真正离开由预览驻留判定统一裁决。
        return;
    }
    if (next_hover == owner_.hover_model_ && next_brand == owner_.hover_brand_ &&
        next_key == owner_.hover_key_) {
        return;
    }
    owner_.hover_model_ = next_hover;
    owner_.hover_brand_ = next_brand;
    owner_.hover_key_ = next_key;
    const int id = owner_.hover_brand_ ? 0 : (owner_.hover_model_ >= 0 ? owner_.hover_model_ + 1 : -1);
    owner_.hover_.Set(id);
    // 悬停目标变化：先撤下旧提示与旧预览，再按新目标重新布防
    owner_.tooltip_controller_.HideTooltip();
    owner_.preview_coordinator_.NotifyPreviewHover(app);
    owner_.tooltip_controller_.ArmTooltipTimer();
    owner_.StartFrames();
    owner_.Refresh();
}

void DockInputController::OnMouseMove(POINT point) {
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    owner_.cursor_x_ = x;
    owner_.cursor_y_ = y;
    owner_.cursor_inside_ = true;
    // 光标每移动一次都推进帧循环，让弹簧倍率连续跟随而不是等悬停目标切换
    owner_.StartFrames();

    if (owner_.pressed_ && !owner_.dragging_ && owner_.pressed_model_ >= 0) {
        POINT cursor{};
        GetCursorPos(&cursor);
        const int dx = cursor.x - owner_.press_screen_.x;
        const int dy = cursor.y - owner_.press_screen_.y;
        if (dx * dx + dy * dy >= 25) {
            StartReorder();
        }
    }
    if (owner_.dragging_) {
        UpdateReorder(x);
        return;
    }
    UpdateHoverFromPoint(x, y);
    // 同一图标内移动不会改变悬停目标，必须在此补布防，否则提示被隐藏后不再出现
    owner_.tooltip_controller_.ArmTooltipTimer();
    owner_.StartFrames();
}

void DockInputController::OnMouseLeave() {
    owner_.cursor_inside_ = false;
    // 离开后仍要推进弹簧回落到静止倍率
    owner_.StartFrames();
    owner_.tooltip_controller_.DisarmTooltipTimer();
    if (owner_.pressed_ || owner_.dragging_) {
        return;
    }
    if (owner_.preview_ != nullptr && owner_.preview_->holding(owner_.hover_key_)) {
        // 指针进入预览面板期间保持任务栏选中态与放大；
        // 是否真正离开由预览的驻留判定统一裁决，避免跨窗口间隙误清状态。
        return;
    }
    if (owner_.hover_model_ >= 0 || owner_.hover_brand_) {
        owner_.hover_model_ = -1;
        owner_.hover_brand_ = false;
        owner_.hover_key_.clear();
        owner_.hover_.Set(-1);
        owner_.tooltip_controller_.HideTooltip();
        owner_.StartFrames();
        owner_.Refresh();
    }
}

void DockInputController::OnLeftButtonDown(POINT point) {
    if (!HitTest(point)) {
        return;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const int cell = HitDockCell(owner_.layout_, x, y);
    const bool brand = cell < 0 && HitDockBrand(owner_.layout_, x, y);
    if (cell < 0 && !brand) {
        return;
    }
    owner_.pressed_ = true;
    owner_.pressed_model_ = cell;
    owner_.pressed_brand_ = brand;
    if (brand) {
        // 徽记是展示元素：按下只触发一次振翅脉冲，不执行任何导航动作
        owner_.logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse);
    }
    const DockApp* pressed_app = cell >= 0 ? owner_.AppAt(cell) : nullptr;
    owner_.pressed_key_ = pressed_app != nullptr ? pressed_app->key : std::wstring();
    GetCursorPos(&owner_.press_screen_);
    SetCapture(owner_.hwnd());
    owner_.tooltip_controller_.HideTooltip();
    owner_.preview_coordinator_.DismissPreview(true);
    owner_.Refresh();
}

bool DockInputController::OnLeftButtonUp(POINT point) {
    if (!owner_.pressed_ && !owner_.dragging_) {
        return false;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const std::wstring pressed_key = owner_.pressed_key_;
    const bool was_dragging = owner_.dragging_;

    owner_.pressed_ = false;
    owner_.pressed_model_ = -1;
    owner_.pressed_brand_ = false;
    owner_.pressed_key_.clear();

    if (was_dragging) {
        // 拖离任务栏后释放即取消固定；落在栏内则按新顺序落位
        FinishReorder(ReleasedOutside(point));
    } else {
        if (!pressed_key.empty()) {
            // 以稳定键判定点击目标：模型重建导致下标移动也不会激活错误应用
            const int cell = HitDockCell(owner_.layout_, x, y);
            const DockApp* app = cell >= 0 ? owner_.AppAt(cell) : nullptr;
            if (app != nullptr && app->key == pressed_key) {
                if (app->running) {
                    owner_.host_.DockActivate(*app);
                } else {
                    owner_.launch_model_ = cell;
                    owner_.launch_key_ = app->key;
                    owner_.launch_started_ = AnimationClockSeconds();
                    owner_.launch_animating_ = true;
                    owner_.StartFrames();
                    owner_.host_.DockLaunch(*app);
                }
            }
        }
    }

    owner_.releasing_capture_ = true;
    if (GetCapture() == owner_.hwnd()) {
        ReleaseCapture();
    }
    owner_.releasing_capture_ = false;
    owner_.StartFrames();
    owner_.tooltip_controller_.ArmTooltipTimer();
    owner_.Refresh();
    return true;
}

void DockInputController::OnRightClick(POINT point) {
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const int cell = HitDockCell(owner_.layout_, x, y);
    if (cell < 0) {
        return;
    }
    const DockApp* app = owner_.AppAt(cell);
    if (app == nullptr) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(owner_.hwnd(), &window);
    // 菜单以图标为锚：水平居中于该图标，竖直从图标上沿展开
    POINT anchor{cursor.x, window.top};
    for (const auto& candidate : owner_.layout_.cells) {
        if (candidate.model_index == cell) {
            const RECT icon = owner_.IconScreenRect(candidate);
            anchor = POINT{(icon.left + icon.right) / 2, icon.top};
            break;
        }
    }
    owner_.menu_controller_.OpenMenuForApp(*app, anchor);
}

void DockInputController::OnCaptureChanged() {
    if (owner_.releasing_capture_) {
        return;
    }
    if (owner_.pressed_ || owner_.dragging_) {
        CancelInteraction();
    }
}

void DockInputController::StartReorder() {
    const int index = owner_.FindModelIndexByKey(owner_.pressed_key_);
    const DockApp* app = index >= 0 ? owner_.AppAt(index) : nullptr;
    if (app == nullptr || !app->pinned || app->pinned_index < 0) {
        return;
    }
    owner_.dragging_ = true;
    owner_.drag_key_ = app->key;
    owner_.drag_from_pinned_ = app->pinned_index;
    owner_.drag_model_ = index;
    owner_.drag_insert_ = owner_.drag_from_pinned_;
    owner_.drag_x_ = owner_.cursor_x_;
    owner_.hover_model_ = -1;
    owner_.hover_brand_ = false;
    owner_.hover_key_.clear();
    owner_.hover_.Set(-1);
    owner_.tooltip_controller_.HideTooltip();
    owner_.preview_coordinator_.DismissPreview(true);
    owner_.StartFrames();
    owner_.Refresh();
}

void DockInputController::UpdateReorder(float x) {
    // 溢出滚动时拖动范围收敛到可视区：靠近边缘先自动滚动，再解析插入位置
    if (owner_.layout_.scroll_max > 0.0f && owner_.layout_.viewport.width() > 0.0f) {
        constexpr float kEdge = 26.0f;
        const float left_edge = owner_.layout_.viewport.left + kEdge;
        const float right_edge = owner_.layout_.viewport.right - kEdge;
        if (x < left_edge) {
            ScrollDockBy((x - left_edge) * 0.9f);
        } else if (x > right_edge) {
            ScrollDockBy((x - right_edge) * 0.9f);
        }
    }
    float left = metric::kWindowPad + metric::kDockPadX;
    float right = metric::kWindowPad + std::max(metric::kDockPadX,
                                                owner_.width_current_ - metric::kWindowPad -
                                                    metric::kDockPadX);
    if (owner_.layout_.scroll_max > 0.0f && owner_.layout_.viewport.width() > 0.0f) {
        left = owner_.layout_.viewport.left;
        right = owner_.layout_.viewport.right;
    }
    owner_.drag_x_ = std::clamp(x, left, right);
    owner_.drag_insert_ = PinnedInsertionIndex(owner_.layout_, owner_.drag_x_);
    owner_.StartFrames();
    owner_.Refresh();
}

void DockInputController::ScrollDockBy(float delta_dip) {
    if (owner_.layout_.scroll_max <= 0.0f) {
        return;
    }
    const float next = std::clamp(owner_.scroll_offset_ + delta_dip, 0.0f, owner_.layout_.scroll_max);
    if (std::abs(next - owner_.scroll_offset_) < 0.5f) {
        return;
    }
    owner_.scroll_offset_ = next;
    owner_.layout_ = ComputeDockLayout(owner_.model_, owner_.MaxWidthDip(), owner_.scroll_offset_);
    owner_.scroll_offset_ = owner_.layout_.scroll_offset;
    // 溢出滚动后图标格位整体位移，旧预览的锚点与卡片已不对应，直接收起
    owner_.preview_coordinator_.DismissPreview(false);
    owner_.Refresh();
}

void DockInputController::OnMouseWheel(POINT point, int delta) {
    (void)point;
    if (owner_.layout_.scroll_max <= 0.0f || delta == 0) {
        return;
    }
    // 滚轮向上查看前面的图标，向下查看后面的图标
    ScrollDockBy(delta > 0 ? -48.0f : 48.0f);
}

void DockInputController::FinishReorder(bool leave_dock) {
    if (!owner_.dragging_) {
        return;
    }
    const int from = owner_.drag_from_pinned_;
    const int insert = owner_.drag_insert_;
    const std::wstring key = owner_.drag_key_;
    int to = insert > from ? insert - 1 : insert;
    to = std::clamp(to, 0, std::max(0, owner_.model_.pinned_count - 1));

    // 记录释放瞬间每个图标的视觉中心：模型更新后按稳定键换算位移，落位才是连续动画
    owner_.settle_from_.clear();
    owner_.settle_from_.reserve(owner_.model_.apps.size());
    for (size_t i = 0; i < owner_.model_.apps.size() && i < owner_.layout_.cells.size(); ++i) {
        const float shift = i < owner_.shifts_.size() ? owner_.shifts_[i] : 0.0f;
        const float center =
            (owner_.layout_.cells[i].cell.left + owner_.layout_.cells[i].cell.right) * 0.5f + shift;
        owner_.settle_from_.emplace_back(owner_.model_.apps[i].key, center);
    }
    for (auto& entry : owner_.settle_from_) {
        if (entry.first == key) {
            // 被拖图标拖动期间跟随光标浮动，落位从释放位置开始而不是原格位
            entry.second = owner_.drag_x_;
        }
    }

    owner_.dragging_ = false;
    owner_.drag_key_.clear();
    owner_.drag_from_pinned_ = -1;
    owner_.drag_model_ = -1;
    owner_.drag_insert_ = -1;
    if (from < 0 || leave_dock) {
        // 取消固定：图标直接从栏内消失，不做落位位移；排序不变
        owner_.settle_from_.clear();
        for (float& shift : owner_.shifts_) {
            shift = 0.0f;
        }
        owner_.Refresh();
        if (leave_dock && from >= 0) {
            owner_.host_.DockUnpin(key);
        }
        return;
    }
    if (to != from) {
        // 宿主同步重建模型：SetModel 内部会消费 settle_from_ 并生成落位位移
        owner_.host_.DockMovePinned(from, to);
    }
    if (!owner_.settle_from_.empty()) {
        // 原地释放（或宿主拒绝移动）：同样从释放位置缓动回格位
        ApplySettleOffsets();
    }
    owner_.StartFrames();
    owner_.Refresh();
}

void DockInputController::ApplySettleOffsets() {
    if (owner_.settle_from_.empty()) {
        return;
    }
    if (owner_.shifts_.size() != owner_.model_.apps.size()) {
        owner_.shifts_.assign(owner_.model_.apps.size(), 0.0f);
    }
    for (size_t i = 0; i < owner_.model_.apps.size() && i < owner_.layout_.cells.size(); ++i) {
        const float center = (owner_.layout_.cells[i].cell.left + owner_.layout_.cells[i].cell.right) * 0.5f;
        float released = center;
        for (const auto& entry : owner_.settle_from_) {
            if (entry.first == owner_.model_.apps[i].key) {
                released = entry.second;
                break;
            }
        }
        owner_.shifts_[i] = released - center;
    }
    owner_.settle_from_.clear();
}

bool DockInputController::ReleasedOutside(POINT client) const {
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width =
        static_cast<float>(owner_.final_rect().right - owner_.final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(owner_.final_rect().bottom - owner_.final_rect().top) * 96.0f / unit;
    // 容差避免排序时的轻微越界被误判为拖出，只有明显离开玻璃表面才取消固定
    constexpr float kTolerance = 18.0f;
    return x < -kTolerance || y < -kTolerance || x > width + kTolerance ||
           y > height + kTolerance;
}

void DockInputController::CancelInteraction() {
    owner_.pressed_ = false;
    owner_.pressed_model_ = -1;
    owner_.pressed_key_.clear();
    owner_.pressed_brand_ = false;
    owner_.dragging_ = false;
    owner_.drag_key_.clear();
    owner_.drag_from_pinned_ = -1;
    owner_.drag_model_ = -1;
    owner_.drag_insert_ = -1;
    for (float& shift : owner_.shifts_) {
        shift = 0.0f;
    }
    owner_.releasing_capture_ = true;
    if (GetCapture() == owner_.hwnd()) {
        ReleaseCapture();
    }
    owner_.releasing_capture_ = false;
    owner_.tooltip_controller_.HideTooltip();
    owner_.preview_coordinator_.DismissPreview(true);
    owner_.Refresh();
}

}  // namespace gw
