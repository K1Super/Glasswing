// 灵动岛信号呈现职责：复制/截图紧凑提示状态机、相位、截止、交接与退出。
#include "ui/island/island_signal_presenter.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"

#include <algorithm>

namespace gw {

void IslandSignalPresenter::SetQuitting() {
    owner_.quitting_ = true;
    owner_.suppressed_screenshot_slot_.Clear();
    owner_.signal_presenter_.ClearSignal();
}

bool IslandSignalPresenter::SignalCoversResidentContent() const {
    return owner_.signal_phase_ == SignalPhase::Entering ||
           owner_.signal_phase_ == SignalPhase::Holding ||
           owner_.signal_phase_ == SignalPhase::Exiting;
}

SignalActiveInput IslandSignalPresenter::SignalActiveInputAt(double now) const {
    SignalActiveInput input;
    input.enter_elapsed = static_cast<float>(now - owner_.signal_enter_started_);
    input.resident_from_alpha = owner_.signal_resident_from_alpha_;
    input.text_elapsed = static_cast<float>(now - owner_.signal_text_started_);
    input.prev_title_alpha = owner_.signal_prev_title_alpha_;
    input.prev_detail_alpha = owner_.signal_prev_detail_alpha_;
    input.prev_title_shift = owner_.signal_prev_title_shift_;
    input.prev_detail_shift = owner_.signal_prev_detail_shift_;
    input.kind = owner_.signal_notice_.kind;
    input.animate = AnimationsEnabled();
    return input;
}

void IslandSignalPresenter::TriggerSignalGesture(double now) {
    owner_.signal_gesture_started_ = now;
    if (AnimationsEnabled()) {
        owner_.logo_motion_.Press(now);
    }
}

void IslandSignalPresenter::OnCaptureNotices(std::vector<CaptureNotice> notices) {
    if (notices.empty()) {
        return;
    }
    const double now = AnimationClockSeconds();
    for (const CaptureNotice& notice : notices) {
        owner_.signal_presenter_.EnqueueSignal(notice, now);
    }
}

void IslandSignalPresenter::EnqueueSignal(const CaptureNotice& notice, double now) {
    const SignalText next_text = FormatSignal(notice);
    if (next_text.title.empty()) {
        return;
    }
    if (notice.kind == CaptureKind::Screenshot && owner_.immersive_suppressed_ && !owner_.quitting_) {
        // 系统截图选择层等短暂全屏遮挡可能先触发抑制：暂存截图通知，
        // 仅当抑制快速退出时在恢复展示后补提示；长时间抑制按新鲜度丢弃。
        owner_.suppressed_screenshot_slot_.Offer(notice, now);
        return;
    }
    SignalArrivalInput input;
    input.visible = owner_.visible_;
    switch (owner_.presence()) {
        case IslandWindow::Presence::Hidden:
            input.presence = SignalPresence::Hidden;
            break;
        case IslandWindow::Presence::Appearing:
            input.presence = SignalPresence::Appearing;
            break;
        case IslandWindow::Presence::Shown:
            input.presence = SignalPresence::Shown;
            break;
        case IslandWindow::Presence::Leaving:
            input.presence = SignalPresence::Leaving;
            break;
    }
    input.quitting = owner_.quitting_;
    input.immersive_suppressed = owner_.immersive_suppressed_;
    input.state = owner_.state_;
    input.morphing = owner_.morphing_;
    input.entrance_active = owner_.entrance_.active();
    input.drag_out_active = owner_.drag_out_active_;
    input.drop_active = owner_.drop_active_;
    input.hidden_dock = owner_.dock_hidden_target_ > 0.5f || owner_.dock_hidden_ > 0.5f;
    input.phase = owner_.signal_phase_;
    input.same_text = owner_.signal_phase_ != SignalPhase::Idle &&
                      owner_.signal_text_.title == next_text.title &&
                      owner_.signal_text_.detail == next_text.detail;
    input.seconds_since_gesture = static_cast<float>(now - owner_.signal_gesture_started_);
    input.failure_toast_active =
        !owner_.toast_text_.empty() && !owner_.toast_success_ && owner_.toast_until_ > now;
    const SignalArrival arrival = DecideSignalArrival(input);
    switch (arrival.action) {
        case SignalAction::Drop:
            return;
        case SignalAction::Defer:
            owner_.pending_slot_.Offer(notice, now);
            owner_.signal_has_pending_ = true;
            return;
        case SignalAction::DropInDrop:
            owner_.signal_presenter_.TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                owner_.StartFrames();
                owner_.content_controller_.RefreshUnlessDragOut();
            }
            return;
        case SignalAction::HeaderGestureOnly:
            // 失败提示优先：只按压徽记，不覆盖失败文案
            owner_.signal_presenter_.TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                owner_.StartFrames();
                owner_.Refresh();
            }
            return;
        case SignalAction::HeaderToast:
            owner_.feedback_.ShowToast(next_text.title, true);
            owner_.signal_presenter_.TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                owner_.StartFrames();
            }
            return;
        case SignalAction::ResumeFromExit:
            owner_.signal_presenter_.ResumeFromExit(notice, now);
            return;
        case SignalAction::MergeExtend:
            if (owner_.signal_phase_ == SignalPhase::Waking) {
                return;
            }
            owner_.signal_hold_until_ = std::max(
                owner_.signal_hold_until_, now + static_cast<double>(kSignalHoldSeconds));
            if (arrival.light_pulse) {
                owner_.signal_gesture_started_ = now;
                if (AnimationsEnabled()) {
                    owner_.logo_motion_.Press(now);
                }
            }
            owner_.StartFrames();
            owner_.Refresh();
            owner_.feedback_.ArmFeedbackTimer();
            return;
        case SignalAction::MergeSwap: {
            if (owner_.signal_phase_ == SignalPhase::Waking) {
                owner_.signal_notice_ = notice;
                owner_.signal_text_ = next_text;
                return;
            }
            const SignalFrame frame = SampleSignalActive(owner_.signal_presenter_.SignalActiveInputAt(now));
            owner_.signal_prev_text_ = owner_.signal_text_;
            owner_.signal_prev_title_alpha_ = frame.title_alpha;
            owner_.signal_prev_detail_alpha_ = frame.detail_alpha;
            owner_.signal_prev_title_shift_ = frame.title_shift;
            owner_.signal_prev_detail_shift_ = frame.detail_shift;
            owner_.signal_notice_ = notice;
            owner_.signal_text_ = next_text;
            owner_.signal_text_started_ = now;
            const float offset = static_cast<float>(now - owner_.signal_enter_started_);
            owner_.signal_hold_until_ =
                owner_.signal_enter_started_ +
                static_cast<double>(SignalEnterTotalSeconds(offset, notice.kind)) +
                static_cast<double>(kSignalHoldSeconds);
            owner_.signal_presenter_.TriggerSignalGesture(now);
            owner_.StartFrames();
            owner_.Refresh();
            owner_.feedback_.ArmFeedbackTimer();
            return;
        }
        case SignalAction::Wake: {
            // 隔离悬停触发：巡检与意图计时在唤醒期间不得自动进入速览
            owner_.input_.StopHoverAudit();
            KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
            KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
            owner_.hover_enter_armed_ = false;
            owner_.hover_leave_armed_ = false;
            owner_.hover_intent_valid_ = false;
            owner_.woke_for_signal_ = true;
            owner_.signal_interacted_ = false;
            owner_.signal_notice_ = notice;
            owner_.signal_text_ = next_text;
            owner_.signal_prev_text_ = {};
            owner_.signal_prev_title_alpha_ = 0.0f;
            owner_.signal_prev_detail_alpha_ = 0.0f;
            owner_.signal_prev_title_shift_ = 0.0f;
            owner_.signal_prev_detail_shift_ = 0.0f;
            owner_.signal_resident_from_alpha_ = 1.0f;
            owner_.signal_phase_ = SignalPhase::Waking;
            owner_.idle_from_ = now;
            owner_.state_machine_.RaiseAboveAll();
            owner_.state_machine_.SetDockHidden(0.0f, kSignalWakeDockSeconds, true);
            owner_.StartFrames();
            owner_.Refresh();
            return;
        }
        case SignalAction::Start:
            owner_.signal_presenter_.BeginEntering(notice, now);
            return;
    }
}

void IslandSignalPresenter::PumpSignal(double now) {
    if (!owner_.pending_slot_.has) {
        owner_.signal_has_pending_ = false;
        return;
    }
    if (owner_.state_ != IslandState::Compact || owner_.morphing_ || owner_.presence() != IslandWindow::Presence::Shown ||
        owner_.entrance_.active() || owner_.drag_out_active_) {
        return;
    }
    CaptureNotice notice;
    const bool taken = owner_.pending_slot_.Take(now, kSignalPendingMaxSeconds, &notice);
    owner_.signal_has_pending_ = false;
    if (taken) {
        owner_.signal_presenter_.EnqueueSignal(notice, now);
    }
}

void IslandSignalPresenter::BeginEntering(const CaptureNotice& notice, double now) {
    owner_.signal_notice_ = notice;
    owner_.signal_text_ = FormatSignal(notice);
    owner_.signal_prev_text_ = {};
    owner_.signal_prev_title_alpha_ = 0.0f;
    owner_.signal_prev_detail_alpha_ = 0.0f;
    owner_.signal_prev_title_shift_ = 0.0f;
    owner_.signal_prev_detail_shift_ = 0.0f;
    owner_.signal_resident_from_alpha_ = 1.0f;
    owner_.signal_enter_started_ = now;
    owner_.signal_text_started_ = now;
    owner_.signal_phase_ = SignalPhase::Entering;
    owner_.signal_hold_until_ = now + static_cast<double>(SignalSettleSeconds(notice.kind)) +
                         static_cast<double>(kSignalHoldSeconds);
    if (!owner_.signal_marquee_frozen_) {
        owner_.signal_marquee_frozen_ = true;
        owner_.marquee_freeze_started_ = now;
    }
    if (!AnimationsEnabled()) {
        // 减少动效：直接静态终态，由反馈定时器同步收尾
        owner_.signal_phase_ = SignalPhase::Holding;
        owner_.signal_hold_until_ = now + static_cast<double>(kSignalHoldSeconds);
        owner_.state_machine_.UpdateTimelineTimer();
        owner_.feedback_.ArmFeedbackTimer();
        owner_.Refresh();
        return;
    }
    owner_.signal_presenter_.TriggerSignalGesture(now);
    owner_.state_machine_.UpdateTimelineTimer();
    owner_.StartFrames();
    owner_.feedback_.ArmFeedbackTimer();
    owner_.Refresh();
}

void IslandSignalPresenter::ResumeFromExit(const CaptureNotice& notice, double now) {
    const bool animate = AnimationsEnabled();
    const SignalFrame exit_frame =
        SampleSignalExit(static_cast<float>(now - owner_.signal_exit_started_), owner_.signal_exit_start_, animate);
    owner_.signal_prev_text_ = owner_.signal_text_;
    owner_.signal_prev_title_alpha_ = exit_frame.title_alpha;
    owner_.signal_prev_detail_alpha_ = exit_frame.detail_alpha;
    owner_.signal_prev_title_shift_ = exit_frame.title_shift;
    owner_.signal_prev_detail_shift_ = exit_frame.detail_shift;
    owner_.signal_notice_ = notice;
    owner_.signal_text_ = FormatSignal(notice);
    owner_.signal_resident_from_alpha_ = exit_frame.resident_alpha;
    owner_.signal_enter_started_ = now;
    owner_.signal_text_started_ = now;
    owner_.signal_phase_ = SignalPhase::Entering;
    owner_.signal_hold_until_ = now + static_cast<double>(SignalSettleSeconds(notice.kind)) +
                         static_cast<double>(kSignalHoldSeconds);
    if (!owner_.signal_marquee_frozen_) {
        owner_.signal_marquee_frozen_ = true;
        owner_.marquee_freeze_started_ = now;
    }
    if (!AnimationsEnabled()) {
        owner_.signal_phase_ = SignalPhase::Holding;
        owner_.signal_hold_until_ = now + static_cast<double>(kSignalHoldSeconds);
        owner_.state_machine_.UpdateTimelineTimer();
        owner_.feedback_.ArmFeedbackTimer();
        owner_.Refresh();
        return;
    }
    owner_.signal_presenter_.TriggerSignalGesture(now);
    owner_.state_machine_.UpdateTimelineTimer();
    owner_.StartFrames();
    owner_.feedback_.ArmFeedbackTimer();
    owner_.Refresh();
}

void IslandSignalPresenter::BeginExit(double now) {
    if (owner_.signal_phase_ != SignalPhase::Holding) {
        return;
    }
    owner_.signal_exit_started_ = now;
    owner_.signal_exit_start_ = SignalFrame{};
    owner_.signal_phase_ = SignalPhase::Exiting;
    if (!AnimationsEnabled()) {
        owner_.signal_presenter_.FinishSignal(now);
        return;
    }
    owner_.StartFrames();
    owner_.Refresh();
    owner_.feedback_.ArmFeedbackTimer();
}

void IslandSignalPresenter::FinishSignal(double now) {
    if (owner_.signal_phase_ != SignalPhase::Exiting) {
        return;
    }
    owner_.signal_phase_ = SignalPhase::Idle;
    owner_.signal_notice_ = {};
    owner_.signal_text_ = {};
    owner_.signal_prev_text_ = {};
    owner_.signal_prev_title_alpha_ = 0.0f;
    owner_.signal_prev_detail_alpha_ = 0.0f;
    owner_.signal_prev_title_shift_ = 0.0f;
    owner_.signal_prev_detail_shift_ = 0.0f;
    owner_.signal_enter_started_ = 0.0;
    owner_.signal_text_started_ = 0.0;
    owner_.signal_hold_until_ = 0.0;
    owner_.signal_exit_started_ = 0.0;
    owner_.signal_exit_start_ = SignalFrame{};
    owner_.morph_from_signal_ = false;
    owner_.signal_snapshot_ = {};
    owner_.has_pending_state_after_handoff_ = false;
    owner_.pending_state_after_handoff_ = IslandState::Compact;
    owner_.marquee_.CompensateMarqueeFreeze(now);
    owner_.state_machine_.UpdateTimelineTimer();
    owner_.idle_from_ = now;
    const bool retract = ShouldQuickRetract(owner_.woke_for_signal_, owner_.signal_interacted_, owner_.cursor_inside_,
                                            owner_.state_ == IslandState::Compact,
                                            owner_.content_controller_.MediaPresent() && owner_.content_controller_.DisplayPlaying());
    // 提示结束后长标题从冻结相位接续滚动；快速收起场景相位作废，恢复时从起点开始
    owner_.marquee_signal_resume_ = !retract;
    owner_.woke_for_signal_ = false;
    owner_.signal_interacted_ = false;
    if (retract) {
        owner_.state_machine_.SetDockHidden(1.0f);
    }
    owner_.StartFrames();
    owner_.Refresh();
}

bool IslandSignalPresenter::AdvanceSignalFrame(double now) {
    if (owner_.signal_phase_ == SignalPhase::Idle || owner_.drag_out_active_) {
        return false;
    }
    if (owner_.signal_phase_ == SignalPhase::Waking) {
        if (owner_.dock_hidden_ <= kSignalWakeRevealAt) {
            owner_.signal_presenter_.BeginEntering(owner_.signal_notice_, now);
            return true;
        }
        return owner_.dock_hidden_ != owner_.dock_hidden_target_ || owner_.dock_hidden_ > kSignalWakeRevealAt;
    }
    if (owner_.signal_phase_ == SignalPhase::Entering) {
        const float enter_elapsed = static_cast<float>(now - owner_.signal_enter_started_);
        const float text_elapsed = static_cast<float>(now - owner_.signal_text_started_);
        if (SignalActiveSettled(enter_elapsed, text_elapsed, owner_.signal_notice_.kind)) {
            // 吸附到稳定终态：常驻 0、主辅文 1，进入 Holding 无接缝
            owner_.signal_prev_title_alpha_ = 0.0f;
            owner_.signal_prev_detail_alpha_ = 0.0f;
            owner_.signal_prev_title_shift_ = 0.0f;
            owner_.signal_prev_detail_shift_ = 0.0f;
            owner_.signal_phase_ = SignalPhase::Holding;
            const float offset = static_cast<float>(owner_.signal_text_started_ - owner_.signal_enter_started_);
            owner_.signal_hold_until_ =
                owner_.signal_enter_started_ +
                static_cast<double>(SignalEnterTotalSeconds(offset, owner_.signal_notice_.kind)) +
                static_cast<double>(kSignalHoldSeconds);
            owner_.feedback_.ArmFeedbackTimer();
            return true;
        }
        return true;
    }
    if (owner_.signal_phase_ == SignalPhase::Holding) {
        if (now >= owner_.signal_hold_until_) {
            owner_.signal_presenter_.BeginExit(now);
            return true;
        }
        return false;
    }
    if (owner_.signal_phase_ == SignalPhase::Exiting) {
        if (!AnimationsEnabled() ||
            now >= owner_.signal_exit_started_ + static_cast<double>(kSignalExitSeconds)) {
            owner_.signal_presenter_.FinishSignal(now);
            return true;
        }
        return true;
    }
    return false;
}

void IslandSignalPresenter::AdvanceSignalDeadline(double now) {
    if (owner_.signal_phase_ == SignalPhase::Entering) {
        owner_.signal_presenter_.AdvanceSignalFrame(now);
    }
    if (owner_.signal_phase_ == SignalPhase::Holding && now >= owner_.signal_hold_until_) {
        owner_.signal_presenter_.BeginExit(now);
    }
    if (owner_.signal_phase_ == SignalPhase::Exiting) {
        if (!AnimationsEnabled() ||
            now >= owner_.signal_exit_started_ + static_cast<double>(kSignalExitSeconds)) {
            owner_.signal_presenter_.FinishSignal(now);
        }
    }
}

void IslandSignalPresenter::CancelActiveSignal(bool clear_pending) {
    if (clear_pending) {
        owner_.pending_slot_.Clear();
        owner_.signal_has_pending_ = false;
    }
    if (owner_.signal_phase_ == SignalPhase::Idle && !owner_.morph_from_signal_) {
        return;
    }
    const double now = AnimationClockSeconds();
    const bool animate = AnimationsEnabled();
    SignalSnapshot snapshot;
    snapshot.layout_width = owner_.metrics_.width;
    snapshot.prev_text = owner_.signal_prev_text_;
    snapshot.text = owner_.signal_text_;
    bool have_frame = false;
    SignalFrame frame;
    if (owner_.signal_phase_ == SignalPhase::Waking) {
        frame = SignalFrame{};
        frame.resident_alpha = 1.0f;
        frame.title_alpha = 0.0f;
        frame.detail_alpha = 0.0f;
        have_frame = true;
    } else if (owner_.signal_phase_ == SignalPhase::Entering ||
               owner_.signal_phase_ == SignalPhase::Holding) {
        frame = SampleSignalActive(owner_.signal_presenter_.SignalActiveInputAt(now));
        have_frame = true;
    } else if (owner_.signal_phase_ == SignalPhase::Exiting) {
        frame = SampleSignalExit(static_cast<float>(now - owner_.signal_exit_started_),
                                 owner_.signal_exit_start_, animate);
        have_frame = true;
    } else if (owner_.signal_snapshot_.layout_width > 0.0f) {
        snapshot = owner_.signal_snapshot_;
    }
    if (have_frame) {
        snapshot.resident_alpha = frame.resident_alpha;
        snapshot.prev_title_alpha = frame.prev_title_alpha;
        snapshot.prev_detail_alpha = frame.prev_detail_alpha;
        snapshot.prev_title_shift = frame.prev_title_shift;
        snapshot.prev_detail_shift = frame.prev_detail_shift;
        snapshot.title_alpha = frame.title_alpha;
        snapshot.detail_alpha = frame.detail_alpha;
        snapshot.title_shift = frame.title_shift;
        snapshot.detail_shift = frame.detail_shift;
    }
    if (animate) {
        owner_.signal_snapshot_ = snapshot;
        owner_.morph_from_signal_ = true;
        owner_.signal_handoff_started_ = now;
    } else {
        owner_.signal_snapshot_ = {};
        owner_.morph_from_signal_ = false;
        owner_.has_pending_state_after_handoff_ = false;
        owner_.pending_state_after_handoff_ = IslandState::Compact;
    }
    owner_.signal_phase_ = SignalPhase::Idle;
    owner_.signal_hold_until_ = 0.0;
    owner_.signal_exit_started_ = 0.0;
    owner_.signal_exit_start_ = SignalFrame{};
    owner_.woke_for_signal_ = false;
    owner_.signal_interacted_ = false;
    // 轮播冻结保留到交接形变收敛或硬清，届时统一补偿
    owner_.state_machine_.UpdateTimelineTimer();
}

void IslandSignalPresenter::ClearSignal() {
    owner_.signal_phase_ = SignalPhase::Idle;
    owner_.signal_notice_ = {};
    owner_.signal_text_ = {};
    owner_.signal_prev_text_ = {};
    owner_.signal_prev_title_alpha_ = 0.0f;
    owner_.signal_prev_detail_alpha_ = 0.0f;
    owner_.signal_prev_title_shift_ = 0.0f;
    owner_.signal_prev_detail_shift_ = 0.0f;
    owner_.signal_enter_started_ = 0.0;
    owner_.signal_text_started_ = 0.0;
    owner_.signal_hold_until_ = 0.0;
    owner_.signal_exit_started_ = 0.0;
    owner_.signal_exit_start_ = SignalFrame{};
    owner_.pending_slot_.Clear();
    owner_.signal_has_pending_ = false;
    owner_.woke_for_signal_ = false;
    owner_.signal_interacted_ = false;
    owner_.morph_from_signal_ = false;
    owner_.signal_snapshot_ = {};
    owner_.has_pending_state_after_handoff_ = false;
    owner_.pending_state_after_handoff_ = IslandState::Compact;
    owner_.marquee_signal_resume_ = false;
    owner_.marquee_.CompensateMarqueeFreeze(AnimationClockSeconds());
}

double IslandSignalPresenter::NextSignalDeadline() const {
    if (owner_.signal_phase_ == SignalPhase::Entering) {
        const float offset = static_cast<float>(owner_.signal_text_started_ - owner_.signal_enter_started_);
        return owner_.signal_enter_started_ +
               static_cast<double>(SignalEnterTotalSeconds(offset, owner_.signal_notice_.kind));
    }
    if (owner_.signal_phase_ == SignalPhase::Holding) {
        return owner_.signal_hold_until_;
    }
    if (owner_.signal_phase_ == SignalPhase::Exiting) {
        return owner_.signal_exit_started_ + static_cast<double>(kSignalExitSeconds);
    }
    return 0.0;
}

}  // namespace gw
