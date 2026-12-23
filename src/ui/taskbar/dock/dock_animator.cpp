#include "ui/taskbar/dock/dock_animator.h"
#include "ui/taskbar/dock/dock_window.h"

#include "base/win_util.h"
#include "ui/core/motion/motion.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <algorithm>
#include <cmath>

namespace gw {

bool DockAnimator::UpdateMagnify(float delta_seconds) {
    if (owner_.magnify_.size() != owner_.model_.apps.size()) {
        owner_.magnify_.assign(owner_.model_.apps.size(), 1.0f);
        owner_.magnify_velocity_.assign(owner_.model_.apps.size(), 0.0f);
    }
    if (!AnimationsEnabled()) {
        for (size_t i = 0; i < owner_.magnify_.size(); ++i) {
            owner_.magnify_[i] = 1.0f;
            owner_.magnify_velocity_[i] = 0.0f;
        }
        return false;
    }
    const float dt = std::clamp(delta_seconds, 0.0f, 1.0f / 30.0f);
    // 指针进入预览面板后，锚定图标保持抬起：以该格中心作为虚拟指针位置，
    // 其余图标按距离正常回落，任务栏与预览之间的归属关系不会断开。
    const bool holding = owner_.preview_ != nullptr && owner_.preview_->holding(owner_.hover_key_);
    const bool active = (owner_.cursor_inside_ || holding) && !owner_.dragging_ && !owner_.external_drag_;
    float pointer_x = owner_.cursor_x_;
    if (!owner_.cursor_inside_) {
        const DockCell* anchor_cell = owner_.preview_coordinator_.CellForModel(owner_.hover_model_);
        if (anchor_cell != nullptr) {
            pointer_x = (anchor_cell->cell.left + anchor_cell->cell.right) * 0.5f;
        }
    }
    // 邻域高斯衰减：只让光标下的图标明显放大，紧邻图标仅有约 4% 的跟随，
    // 再远一格几乎不受影响，避免整排被一起撑起来。
    constexpr float kAmplitude = 0.26f;
    constexpr float kSigma = 22.0f;
    // 低阻尼弹簧：轻微过冲后回落，动效有弹性但不拖泥带水。
    const float omega = 6.2831853f * 2.6f;
    constexpr float kDamping = 0.70f;
    bool busy = false;
    for (size_t i = 0; i < owner_.magnify_.size() && i < owner_.layout_.cells.size(); ++i) {
        float target = 1.0f;
        if (active) {
            const RectF& cell = owner_.layout_.cells[i].cell;
            const float dx = pointer_x - (cell.left + cell.right) * 0.5f;
            target = 1.0f + kAmplitude * std::exp(-(dx * dx) / (2.0f * kSigma * kSigma));
        }
        float& value = owner_.magnify_[i];
        float& velocity = owner_.magnify_velocity_[i];
        const float acceleration =
            omega * omega * (target - value) - 2.0f * kDamping * omega * velocity;
        velocity += acceleration * dt;
        value = std::clamp(value + velocity * dt, 0.9f, 1.4f);
        if (std::abs(target - value) < 0.0008f && std::abs(velocity) < 0.004f) {
            value = target;
            velocity = 0.0f;
        } else {
            busy = true;
        }
    }
    return busy;
}

bool DockAnimator::UpdateIndicators(float delta_seconds) {
    owner_.indicator_targets_.clear();
    owner_.indicator_targets_.reserve(owner_.model_.apps.size());
    for (size_t i = 0; i < owner_.model_.apps.size(); ++i) {
        DockIndicator::Target target;
        target.running = owner_.model_.apps[i].running;
        target.active = owner_.model_.apps[i].active;
        target.hover = owner_.hover_.Alpha(static_cast<int>(i) + 1);
        owner_.indicator_targets_.push_back(target);
    }
    return owner_.indicators_.Step(owner_.indicator_targets_, delta_seconds, AnimationsEnabled());
}

bool DockAnimator::UpdateReorderShifts(float delta_seconds) {
    if (owner_.shifts_.size() != owner_.model_.apps.size()) {
        owner_.shifts_.assign(owner_.model_.apps.size(), 0.0f);
    }
    if (!owner_.dragging_) {
        bool busy = false;
        for (float& shift : owner_.shifts_) {
            if (std::abs(shift) > 0.02f) {
                shift = motion::Approach(shift, 0.0f, delta_seconds, 0.03f);
                busy = true;
            } else {
                shift = 0.0f;
            }
        }
        return busy;
    }
    // 位移距离取实际布局节拍：固定项过多时格位被压缩，动画必须跟随真实间距
    float step = metric::kAppCell + metric::kCellGap;
    if (owner_.layout_.cells.size() > 1) {
        const float measured = owner_.layout_.cells[1].cell.left - owner_.layout_.cells[0].cell.left;
        if (measured > 0.5f) {
            step = measured;
        }
    }
    bool busy = false;
    for (size_t i = 0; i < owner_.shifts_.size(); ++i) {
        const int pinned = owner_.model_.apps[i].pinned_index;
        float target = 0.0f;
        if (pinned >= 0 && owner_.model_.apps[i].pinned && pinned != owner_.drag_from_pinned_ &&
            owner_.drag_insert_ >= 0) {
            if (owner_.drag_from_pinned_ < owner_.drag_insert_ && pinned > owner_.drag_from_pinned_ &&
                pinned < owner_.drag_insert_) {
                target = -step;
            } else if (owner_.drag_insert_ < owner_.drag_from_pinned_ && pinned >= owner_.drag_insert_ &&
                       pinned < owner_.drag_from_pinned_) {
                target = step;
            }
        }
        const float next = motion::Approach(owner_.shifts_[i], target, delta_seconds, 0.026f);
        if (std::abs(next - owner_.shifts_[i]) > 0.0005f) {
            busy = true;
        }
        owner_.shifts_[i] = std::abs(next - target) < 0.002f ? target : next;
    }
    return busy;
}

}  // namespace gw
