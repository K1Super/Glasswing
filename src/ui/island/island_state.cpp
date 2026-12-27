// 灵动岛十域状态的复位实现：纯字段操作，不触碰窗口、定时器或协作者。
#include "ui/island/island_state.h"

#include <algorithm>

namespace gw {

namespace {

bool IsHard(const DeferredCommand& command) {
    return command.kind == DeferredCommand::Kind::HardHide ||
           command.kind == DeferredCommand::Kind::QuitBegin;
}

bool IsHide(const DeferredCommand& command) {
    return command.kind == DeferredCommand::Kind::ExitHide ||
           command.kind == DeferredCommand::Kind::PlainHide;
}

}  // namespace

void MarqueeState::ResetPhase(double now) {
    MarqueeClockReset(marquee_phase_clock_, now);
    marquee_phase_keep_ = false;
}

void DeferredQueue::Push(DeferredCommand command) {
    if (IsHard(command)) {
        // 硬隐藏与退出是终态：作废此前全部待定边沿，并拒绝之后的恢复
        commands_.clear();
        commands_.push_back(command);
        return;
    }
    if (command.kind == DeferredCommand::Kind::Restore) {
        for (const auto& pending : commands_) {
            if (IsHard(pending)) {
                return;
            }
        }
        // 恢复取消此前所有未结算的隐藏命令，包括沉浸抑制隐藏
        commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
                                       [](const DeferredCommand& pending) {
                                           return IsHide(pending) ||
                                                  pending.kind ==
                                                      DeferredCommand::Kind::ImmersionHide;
                                       }),
                        commands_.end());
        commands_.push_back(command);
        return;
    }
    if (IsHide(command)) {
        // 隐藏放弃待定恢复，并且同类隐藏只保留最后一次的时长
        commands_.erase(std::remove_if(commands_.begin(), commands_.end(),
                                       [](const DeferredCommand& pending) {
                                           return pending.kind == DeferredCommand::Kind::Restore;
                                       }),
                        commands_.end());
        commands_.erase(std::remove_if(commands_.begin(), commands_.end(), IsHide), commands_.end());
        commands_.push_back(command);
        return;
    }
    commands_.push_back(command);
}

bool DeferredQueue::Resolve(DeferredCommand* command) {
    if (commands_.empty() || command == nullptr) {
        return false;
    }
    const auto pick = [this](auto predicate) -> const DeferredCommand* {
        for (auto it = commands_.rbegin(); it != commands_.rend(); ++it) {
            if (predicate(*it)) {
                return &*it;
            }
        }
        return nullptr;
    };
    const DeferredCommand* selected = pick(IsHard);
    if (selected == nullptr) {
        selected = pick(IsHide);
    }
    if (selected == nullptr) {
        selected = pick([](const DeferredCommand& pending) {
            return pending.kind == DeferredCommand::Kind::ImmersionHide;
        });
    }
    if (selected == nullptr) {
        selected = pick([](const DeferredCommand& pending) {
            return pending.kind == DeferredCommand::Kind::Restore;
        });
    }
    if (selected != nullptr) {
        *command = *selected;
    }
    commands_.clear();
    return selected != nullptr;
}

void PresentationState::Reset(ResetKind kind) {
    deferred_.Clear();
    morphing_ = false;
    morph_t_ = 1.0f;
    state_ = IslandState::Compact;
    from_state_ = IslandState::Compact;
    to_state_ = IslandState::Compact;
    metrics_ = MetricsFor(IslandState::Compact);
    metrics_from_ = metrics_;
    if (kind == ResetKind::Compact) {
        dock_hidden_ = 0.0f;
        dock_hidden_target_ = 0.0f;
        theme_apply_deferred_ = false;
    } else {
        // 抑制与硬隐藏必须停下入场/退场时间线，避免隐藏后仍推进壳体动画
        exit_slide_pending_ = false;
        entrance_.Stop();
    }
    if (kind == ResetKind::Hidden) {
        visible_ = false;
    }
}

void GestureState::Reset(ResetKind) {
    pressed_hit_ = {};
    pressed_ = false;
    press_inside_ = false;
    press_x_ = 0.0f;
    press_y_ = 0.0f;
    press_scroll_ = 0.0f;
    pressed_file_.clear();
    dragging_scroll_ = false;
    outside_seen_ = false;
    seeking_ = false;
    hover_.Reset();
    hover_id_ = -1;
    hover_row_ = -1;
    keyboard_index_ = -1;
    cursor_inside_ = false;
    hover_enter_armed_ = false;
    hover_leave_armed_ = false;
    hover_audit_armed_ = false;
    hover_intent_valid_ = false;
    hover_inside_since_ = 0.0;
    peek_suppressed_ = false;
    top_hot_zone_ = false;
    resume_hover_guard_ = false;
}

void SignalState::Reset(ResetKind) {
    signal_phase_ = SignalPhase::Idle;
    signal_notice_ = {};
    signal_text_ = {};
    signal_prev_text_ = {};
    signal_prev_notice_ = {};
    signal_prev_title_alpha_ = 0.0f;
    signal_prev_detail_alpha_ = 0.0f;
    signal_prev_title_shift_ = 0.0f;
    signal_prev_detail_shift_ = 0.0f;
    signal_enter_started_ = 0.0;
    signal_text_started_ = 0.0;
    signal_hold_until_ = 0.0;
    signal_exit_started_ = 0.0;
    signal_exit_start_ = SignalFrame{};
    pending_slot_.Clear();
    signal_has_pending_ = false;
    woke_for_signal_ = false;
    signal_interacted_ = false;
    morph_from_signal_ = false;
    signal_snapshot_ = {};
    has_pending_state_after_handoff_ = false;
    pending_state_after_handoff_ = IslandState::Compact;
}

void FeedbackState::Reset(ResetKind) {
    copied_id_ = 0;
    copied_until_ = 0.0;
    copied_shot_id_ = 0;
    copied_shot_until_ = 0.0;
    toast_id_ = i18n::StringId::Count;
    toast_count_ = 0;
    toast_has_count_ = false;
}

void ContentState::Reset(ResetKind) {
    for (int i = 0; i < kIslandTabCount; ++i) {
        scroll_[i] = 0.0f;
        scroll_target_[i] = 0.0f;
    }
    scroll_velocity_ = 0.0f;
    tab_transition_active_ = false;
}

void DropState::Reset(ResetKind kind) {
    drag_out_blocked_ = false;
    drag_tab_switched_ = false;
    drag_previous_tab_ = IslandTab::Media;
    if (kind != ResetKind::Compact) {
        // 抑制与硬隐藏期间的拖入必须一并作废，除拖出会话外不留任何残留
        drop_active_ = false;
        drop_acceptable_ = false;
        drop_paths_.clear();
    }
}

void MediaState::Reset(ResetKind kind, bool media_present, bool has_artwork) {
    pending_seek_seconds_ = -1.0;
    pending_seek_until_ = 0.0;
    // 播放键形态在复位后必须重新与真实播放态对齐：下一次同步直接吸附，
    // 不让上一场会话的暂停/播放姿态带进新的展示
    play_visual_valid_ = false;
    play_visual_started_ = 0.0;
    if (kind == ResetKind::Compact) {
        // 复位即吸附到当前事实：下一次展示不带入场过渡，也不保留上一场残影
        presence_target_ = media_present ? 1.0f : 0.0f;
        presence_ = presence_target_;
        presence_from_ = presence_;
        presence_started_ = 0.0;
        presence_handoff_ = false;
        outgoing_snapshot_ = {};
        swap_snapshot_ = {};
        content_swap_ = 1.0f;
        content_swap_started_ = 0.0;
        artwork_span_target_ = has_artwork ? 1.0f : 0.0f;
        artwork_span_ = artwork_span_target_;
        artwork_span_from_ = artwork_span_;
        artwork_span_started_ = 0.0;
    }
}

void MediaState::SettleAfterResume(double now) {
    // 唤醒不做时间补偿：在场、封面与换曲过渡直接落到目标态，不按睡眠时长补间
    presence_ = presence_target_;
    presence_from_ = presence_target_;
    presence_started_ = now;
    presence_handoff_ = false;
    content_swap_ = 1.0f;
    content_swap_started_ = 0.0;
    swap_snapshot_ = {};
    // 淡出既已收敛到目标态，退场保留快照必须同步释放；
    // 否则唤醒后相位与目标相等，帧循环的释放分支永远不会进入
    outgoing_snapshot_ = {};
    artwork_span_ = artwork_span_target_;
    artwork_span_from_ = artwork_span_target_;
    artwork_span_started_ = now;
    // 跨睡眠的乐观播放与 seek 回执一律作废：以重订阅后的真实会话为准，
    // 避免唤醒后显示上一次点击留下的幽灵播放态
    optimistic_active_ = false;
    optimistic_until_ = 0.0;
    pending_seek_seconds_ = -1.0;
    pending_seek_until_ = 0.0;
}

void PresentationState::SettleAfterResume(double now) {
    // 入场与收纳位移直接收敛到目标态；闲置计时从唤醒时刻重新起算，
    // 避免按睡眠时长瞬间完成动画或立刻触发自动收起
    entrance_.Stop();
    exit_slide_pending_ = false;
    dock_hidden_ = dock_hidden_target_;
    dock_anim_from_ = dock_hidden_target_;
    dock_anim_started_ = now;
    idle_from_ = now;
}

}  // namespace gw
