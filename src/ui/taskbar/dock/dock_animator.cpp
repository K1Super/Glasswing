#include "ui/taskbar/dock/dock_animator.h"
#include "ui/taskbar/dock/dock_window.h"

#include "base/win_util.h"
#include "ui/core/motion/motion.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <algorithm>
#include <cmath>

namespace gw {

bool DockAnimator::UpdateMagnify(float delta_seconds) {
    if (domains_.layout.magnify_.size() != domains_.model.model_.apps.size()) {
        domains_.layout.magnify_.assign(domains_.model.model_.apps.size(), 1.0f);
        domains_.layout.magnify_velocity_.assign(domains_.model.model_.apps.size(), 0.0f);
    }
    if (!AnimationsEnabled()) {
        for (size_t i = 0; i < domains_.layout.magnify_.size(); ++i) {
            domains_.layout.magnify_[i] = 1.0f;
            domains_.layout.magnify_velocity_[i] = 0.0f;
        }
        return false;
    }
    const float dt = std::clamp(delta_seconds, 0.0f, 1.0f / 30.0f);
    // 指针进入预览面板后，锚定图标保持抬起：以该格中心作为虚拟指针位置，
    // 其余图标按距离正常回落，任务栏与预览之间的归属关系不会断开。
    const bool holding = domains_.session.preview_ != nullptr && domains_.session.preview_->holding(domains_.interaction.hover_key_);
    const bool active = (domains_.interaction.cursor_inside_ || holding) && !domains_.interaction.dragging_ && !domains_.interaction.external_drag_;
    float pointer_x = domains_.interaction.cursor_x_;
    if (!domains_.interaction.cursor_inside_) {
        const DockCell* anchor_cell = peers_.preview->CellForModel(domains_.interaction.hover_model_);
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
    for (size_t i = 0; i < domains_.layout.magnify_.size() && i < domains_.layout.layout_.cells.size(); ++i) {
        float target = 1.0f;
        if (active) {
            const RectF& cell = domains_.layout.layout_.cells[i].cell;
            const float dx = pointer_x - (cell.left + cell.right) * 0.5f;
            target = 1.0f + kAmplitude * std::exp(-(dx * dx) / (2.0f * kSigma * kSigma));
        }
        float& value = domains_.layout.magnify_[i];
        float& velocity = domains_.layout.magnify_velocity_[i];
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
    domains_.layout.indicator_targets_.clear();
    domains_.layout.indicator_targets_.reserve(domains_.model.model_.apps.size());
    for (size_t i = 0; i < domains_.model.model_.apps.size(); ++i) {
        DockIndicator::Target target;
        target.running = domains_.model.model_.apps[i].running;
        target.active = domains_.model.model_.apps[i].active;
        target.hover = domains_.interaction.hover_.Alpha(static_cast<int>(i) + 1);
        domains_.layout.indicator_targets_.push_back(target);
    }
    return domains_.layout.indicators_.Step(domains_.layout.indicator_targets_, delta_seconds, AnimationsEnabled());
}

bool DockAnimator::UpdateReorderShifts(float delta_seconds) {
    if (domains_.layout.shifts_.size() != domains_.model.model_.apps.size()) {
        domains_.layout.shifts_.assign(domains_.model.model_.apps.size(), 0.0f);
    }
    if (!domains_.interaction.dragging_) {
        bool busy = false;
        for (float& shift : domains_.layout.shifts_) {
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
    if (domains_.layout.layout_.cells.size() > 1) {
        const float measured = domains_.layout.layout_.cells[1].cell.left - domains_.layout.layout_.cells[0].cell.left;
        if (measured > 0.5f) {
            step = measured;
        }
    }
    bool busy = false;
    for (size_t i = 0; i < domains_.layout.shifts_.size(); ++i) {
        const int pinned = domains_.model.model_.apps[i].pinned_index;
        float target = 0.0f;
        if (pinned >= 0 && domains_.model.model_.apps[i].pinned && pinned != domains_.interaction.drag_from_pinned_ &&
            domains_.interaction.drag_insert_ >= 0) {
            if (domains_.interaction.drag_from_pinned_ < domains_.interaction.drag_insert_ && pinned > domains_.interaction.drag_from_pinned_ &&
                pinned < domains_.interaction.drag_insert_) {
                target = -step;
            } else if (domains_.interaction.drag_insert_ < domains_.interaction.drag_from_pinned_ && pinned >= domains_.interaction.drag_insert_ &&
                       pinned < domains_.interaction.drag_from_pinned_) {
                target = step;
            }
        }
        const float next = motion::Approach(domains_.layout.shifts_[i], target, delta_seconds, 0.026f);
        if (std::abs(next - domains_.layout.shifts_[i]) > 0.0005f) {
            busy = true;
        }
        domains_.layout.shifts_[i] = std::abs(next - target) < 0.002f ? target : next;
    }
    return busy;
}

}  // namespace gw
