#include "ui/island/island_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/core/motion.h"

#include <algorithm>

namespace gw {

void IslandWindow::SetQuitting() {
    quitting_ = true;
    suppressed_screenshot_slot_.Clear();
    ClearSignal();
}

bool IslandWindow::SignalCoversResidentContent() const {
    return signal_phase_ == SignalPhase::Entering ||
           signal_phase_ == SignalPhase::Holding ||
           signal_phase_ == SignalPhase::Exiting;
}

SignalActiveInput IslandWindow::SignalActiveInputAt(double now) const {
    SignalActiveInput input;
    input.enter_elapsed = static_cast<float>(now - signal_enter_started_);
    input.resident_from_alpha = signal_resident_from_alpha_;
    input.text_elapsed = static_cast<float>(now - signal_text_started_);
    input.prev_title_alpha = signal_prev_title_alpha_;
    input.prev_detail_alpha = signal_prev_detail_alpha_;
    input.prev_title_shift = signal_prev_title_shift_;
    input.prev_detail_shift = signal_prev_detail_shift_;
    input.kind = signal_notice_.kind;
    input.animate = AnimationsEnabled();
    return input;
}

void IslandWindow::TriggerSignalGesture(double now) {
    signal_gesture_started_ = now;
    if (AnimationsEnabled()) {
        logo_motion_.Press(now);
    }
}

void IslandWindow::CompensateMarqueeFreeze(double now) {
    if (!signal_marquee_frozen_) {
        return;
    }
    const double paused = now - marquee_freeze_started_;
    if (paused > 0.0) {
        // 冻结期间相位停在冻结起点，恢复时把暂停时长补回起点以保持连续
        marquee_started_ += paused;
    }
    signal_marquee_frozen_ = false;
    marquee_freeze_started_ = 0.0;
}

void IslandWindow::OnCaptureNotices(std::vector<CaptureNotice> notices) {
    if (notices.empty()) {
        return;
    }
    const double now = AnimationClockSeconds();
    for (const CaptureNotice& notice : notices) {
        EnqueueSignal(notice, now);
    }
}

void IslandWindow::EnqueueSignal(const CaptureNotice& notice, double now) {
    const SignalText next_text = FormatSignal(notice);
    if (next_text.title.empty()) {
        return;
    }
    if (notice.kind == CaptureKind::Screenshot && immersive_suppressed_ && !quitting_) {
        // 系统截图选择层等短暂全屏遮挡可能先触发抑制：暂存截图通知，
        // 仅当抑制快速退出时在恢复展示后补提示；长时间抑制按新鲜度丢弃。
        suppressed_screenshot_slot_.Offer(notice, now);
        return;
    }
    SignalArrivalInput input;
    input.visible = visible_;
    switch (presence()) {
        case Presence::Hidden:
            input.presence = SignalPresence::Hidden;
            break;
        case Presence::Appearing:
            input.presence = SignalPresence::Appearing;
            break;
        case Presence::Shown:
            input.presence = SignalPresence::Shown;
            break;
        case Presence::Leaving:
            input.presence = SignalPresence::Leaving;
            break;
    }
    input.quitting = quitting_;
    input.immersive_suppressed = immersive_suppressed_;
    input.state = state_;
    input.morphing = morphing_;
    input.entrance_active = entrance_.active();
    input.drag_out_active = drag_out_active_;
    input.drop_active = drop_active_;
    input.hidden_dock = dock_hidden_target_ > 0.5f || dock_hidden_ > 0.5f;
    input.phase = signal_phase_;
    input.same_text = signal_phase_ != SignalPhase::Idle &&
                      signal_text_.title == next_text.title &&
                      signal_text_.detail == next_text.detail;
    input.seconds_since_gesture = static_cast<float>(now - signal_gesture_started_);
    input.failure_toast_active =
        !toast_text_.empty() && !toast_success_ && toast_until_ > now;
    const SignalArrival arrival = DecideSignalArrival(input);
    switch (arrival.action) {
        case SignalAction::Drop:
            return;
        case SignalAction::Defer:
            pending_slot_.Offer(notice, now);
            signal_has_pending_ = true;
            return;
        case SignalAction::DropInDrop:
            TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                StartFrames();
                RefreshUnlessDragOut();
            }
            return;
        case SignalAction::HeaderGestureOnly:
            // 失败提示优先：只按压徽记，不覆盖失败文案
            TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                StartFrames();
                Refresh();
            }
            return;
        case SignalAction::HeaderToast:
            ShowToast(next_text.title, true);
            TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                StartFrames();
            }
            return;
        case SignalAction::ResumeFromExit:
            ResumeFromExit(notice, now);
            return;
        case SignalAction::MergeExtend:
            if (signal_phase_ == SignalPhase::Waking) {
                return;
            }
            signal_hold_until_ = std::max(
                signal_hold_until_, now + static_cast<double>(kSignalHoldSeconds));
            if (arrival.light_pulse) {
                signal_gesture_started_ = now;
                if (AnimationsEnabled()) {
                    logo_motion_.Press(now);
                }
            }
            StartFrames();
            Refresh();
            ArmFeedbackTimer();
            return;
        case SignalAction::MergeSwap: {
            if (signal_phase_ == SignalPhase::Waking) {
                signal_notice_ = notice;
                signal_text_ = next_text;
                return;
            }
            const SignalFrame frame = SampleSignalActive(SignalActiveInputAt(now));
            signal_prev_text_ = signal_text_;
            signal_prev_title_alpha_ = frame.title_alpha;
            signal_prev_detail_alpha_ = frame.detail_alpha;
            signal_prev_title_shift_ = frame.title_shift;
            signal_prev_detail_shift_ = frame.detail_shift;
            signal_notice_ = notice;
            signal_text_ = next_text;
            signal_text_started_ = now;
            const float offset = static_cast<float>(now - signal_enter_started_);
            signal_hold_until_ =
                signal_enter_started_ +
                static_cast<double>(SignalEnterTotalSeconds(offset, notice.kind)) +
                static_cast<double>(kSignalHoldSeconds);
            TriggerSignalGesture(now);
            StartFrames();
            Refresh();
            ArmFeedbackTimer();
            return;
        }
        case SignalAction::Wake: {
            // 隔离悬停触发：巡检与意图计时在唤醒期间不得自动进入速览
            StopHoverAudit();
            KillTimer(hwnd(), kHoverEnterTimer);
            KillTimer(hwnd(), kHoverLeaveTimer);
            hover_enter_armed_ = false;
            hover_leave_armed_ = false;
            hover_intent_valid_ = false;
            woke_for_signal_ = true;
            signal_interacted_ = false;
            signal_notice_ = notice;
            signal_text_ = next_text;
            signal_prev_text_ = {};
            signal_prev_title_alpha_ = 0.0f;
            signal_prev_detail_alpha_ = 0.0f;
            signal_prev_title_shift_ = 0.0f;
            signal_prev_detail_shift_ = 0.0f;
            signal_resident_from_alpha_ = 1.0f;
            signal_phase_ = SignalPhase::Waking;
            idle_from_ = now;
            RaiseAboveAll();
            SetDockHidden(0.0f, kSignalWakeDockSeconds, true);
            StartFrames();
            Refresh();
            return;
        }
        case SignalAction::Start:
            BeginEntering(notice, now);
            return;
    }
}

void IslandWindow::PumpSignal(double now) {
    if (!pending_slot_.has) {
        signal_has_pending_ = false;
        return;
    }
    if (state_ != IslandState::Compact || morphing_ || presence() != Presence::Shown ||
        entrance_.active() || drag_out_active_) {
        return;
    }
    CaptureNotice notice;
    const bool taken = pending_slot_.Take(now, kSignalPendingMaxSeconds, &notice);
    signal_has_pending_ = false;
    if (taken) {
        EnqueueSignal(notice, now);
    }
}

void IslandWindow::BeginEntering(const CaptureNotice& notice, double now) {
    signal_notice_ = notice;
    signal_text_ = FormatSignal(notice);
    signal_prev_text_ = {};
    signal_prev_title_alpha_ = 0.0f;
    signal_prev_detail_alpha_ = 0.0f;
    signal_prev_title_shift_ = 0.0f;
    signal_prev_detail_shift_ = 0.0f;
    signal_resident_from_alpha_ = 1.0f;
    signal_enter_started_ = now;
    signal_text_started_ = now;
    signal_phase_ = SignalPhase::Entering;
    signal_hold_until_ = now + static_cast<double>(SignalSettleSeconds(notice.kind)) +
                         static_cast<double>(kSignalHoldSeconds);
    if (!signal_marquee_frozen_) {
        signal_marquee_frozen_ = true;
        marquee_freeze_started_ = now;
    }
    if (!AnimationsEnabled()) {
        // 减少动效：直接静态终态，由反馈定时器同步收尾
        signal_phase_ = SignalPhase::Holding;
        signal_hold_until_ = now + static_cast<double>(kSignalHoldSeconds);
        UpdateTimelineTimer();
        ArmFeedbackTimer();
        Refresh();
        return;
    }
    TriggerSignalGesture(now);
    UpdateTimelineTimer();
    StartFrames();
    ArmFeedbackTimer();
    Refresh();
}

void IslandWindow::ResumeFromExit(const CaptureNotice& notice, double now) {
    const bool animate = AnimationsEnabled();
    const SignalFrame exit_frame =
        SampleSignalExit(static_cast<float>(now - signal_exit_started_), signal_exit_start_, animate);
    signal_prev_text_ = signal_text_;
    signal_prev_title_alpha_ = exit_frame.title_alpha;
    signal_prev_detail_alpha_ = exit_frame.detail_alpha;
    signal_prev_title_shift_ = exit_frame.title_shift;
    signal_prev_detail_shift_ = exit_frame.detail_shift;
    signal_notice_ = notice;
    signal_text_ = FormatSignal(notice);
    signal_resident_from_alpha_ = exit_frame.resident_alpha;
    signal_enter_started_ = now;
    signal_text_started_ = now;
    signal_phase_ = SignalPhase::Entering;
    signal_hold_until_ = now + static_cast<double>(SignalSettleSeconds(notice.kind)) +
                         static_cast<double>(kSignalHoldSeconds);
    if (!signal_marquee_frozen_) {
        signal_marquee_frozen_ = true;
        marquee_freeze_started_ = now;
    }
    if (!AnimationsEnabled()) {
        signal_phase_ = SignalPhase::Holding;
        signal_hold_until_ = now + static_cast<double>(kSignalHoldSeconds);
        UpdateTimelineTimer();
        ArmFeedbackTimer();
        Refresh();
        return;
    }
    TriggerSignalGesture(now);
    UpdateTimelineTimer();
    StartFrames();
    ArmFeedbackTimer();
    Refresh();
}

void IslandWindow::BeginExit(double now) {
    if (signal_phase_ != SignalPhase::Holding) {
        return;
    }
    signal_exit_started_ = now;
    signal_exit_start_ = SignalFrame{};
    signal_phase_ = SignalPhase::Exiting;
    if (!AnimationsEnabled()) {
        FinishSignal(now);
        return;
    }
    StartFrames();
    Refresh();
    ArmFeedbackTimer();
}

void IslandWindow::FinishSignal(double now) {
    if (signal_phase_ != SignalPhase::Exiting) {
        return;
    }
    signal_phase_ = SignalPhase::Idle;
    signal_notice_ = {};
    signal_text_ = {};
    signal_prev_text_ = {};
    signal_prev_title_alpha_ = 0.0f;
    signal_prev_detail_alpha_ = 0.0f;
    signal_prev_title_shift_ = 0.0f;
    signal_prev_detail_shift_ = 0.0f;
    signal_enter_started_ = 0.0;
    signal_text_started_ = 0.0;
    signal_hold_until_ = 0.0;
    signal_exit_started_ = 0.0;
    signal_exit_start_ = SignalFrame{};
    morph_from_signal_ = false;
    signal_snapshot_ = {};
    has_pending_state_after_handoff_ = false;
    pending_state_after_handoff_ = IslandState::Compact;
    CompensateMarqueeFreeze(now);
    UpdateTimelineTimer();
    idle_from_ = now;
    const bool retract = ShouldQuickRetract(woke_for_signal_, signal_interacted_, cursor_inside_,
                                            state_ == IslandState::Compact,
                                            MediaPresent() && DisplayPlaying());
    woke_for_signal_ = false;
    signal_interacted_ = false;
    if (retract) {
        SetDockHidden(1.0f);
    }
    StartFrames();
    Refresh();
}

bool IslandWindow::AdvanceSignalFrame(double now) {
    if (signal_phase_ == SignalPhase::Idle || drag_out_active_) {
        return false;
    }
    if (signal_phase_ == SignalPhase::Waking) {
        if (dock_hidden_ <= kSignalWakeRevealAt) {
            BeginEntering(signal_notice_, now);
            return true;
        }
        return dock_hidden_ != dock_hidden_target_ || dock_hidden_ > kSignalWakeRevealAt;
    }
    if (signal_phase_ == SignalPhase::Entering) {
        const float enter_elapsed = static_cast<float>(now - signal_enter_started_);
        const float text_elapsed = static_cast<float>(now - signal_text_started_);
        if (SignalActiveSettled(enter_elapsed, text_elapsed, signal_notice_.kind)) {
            // 吸附到稳定终态：常驻 0、主辅文 1，进入 Holding 无接缝
            signal_prev_title_alpha_ = 0.0f;
            signal_prev_detail_alpha_ = 0.0f;
            signal_prev_title_shift_ = 0.0f;
            signal_prev_detail_shift_ = 0.0f;
            signal_phase_ = SignalPhase::Holding;
            const float offset = static_cast<float>(signal_text_started_ - signal_enter_started_);
            signal_hold_until_ =
                signal_enter_started_ +
                static_cast<double>(SignalEnterTotalSeconds(offset, signal_notice_.kind)) +
                static_cast<double>(kSignalHoldSeconds);
            ArmFeedbackTimer();
            return true;
        }
        return true;
    }
    if (signal_phase_ == SignalPhase::Holding) {
        if (now >= signal_hold_until_) {
            BeginExit(now);
            return true;
        }
        return false;
    }
    if (signal_phase_ == SignalPhase::Exiting) {
        if (!AnimationsEnabled() ||
            now >= signal_exit_started_ + static_cast<double>(kSignalExitSeconds)) {
            FinishSignal(now);
            return true;
        }
        return true;
    }
    return false;
}

void IslandWindow::AdvanceSignalDeadline(double now) {
    if (signal_phase_ == SignalPhase::Entering) {
        AdvanceSignalFrame(now);
    }
    if (signal_phase_ == SignalPhase::Holding && now >= signal_hold_until_) {
        BeginExit(now);
    }
    if (signal_phase_ == SignalPhase::Exiting) {
        if (!AnimationsEnabled() ||
            now >= signal_exit_started_ + static_cast<double>(kSignalExitSeconds)) {
            FinishSignal(now);
        }
    }
}

void IslandWindow::CancelActiveSignal(bool clear_pending) {
    if (clear_pending) {
        pending_slot_.Clear();
        signal_has_pending_ = false;
    }
    if (signal_phase_ == SignalPhase::Idle && !morph_from_signal_) {
        return;
    }
    const double now = AnimationClockSeconds();
    const bool animate = AnimationsEnabled();
    SignalSnapshot snapshot;
    snapshot.layout_width = metrics_.width;
    snapshot.prev_text = signal_prev_text_;
    snapshot.text = signal_text_;
    bool have_frame = false;
    SignalFrame frame;
    if (signal_phase_ == SignalPhase::Waking) {
        frame = SignalFrame{};
        frame.resident_alpha = 1.0f;
        frame.title_alpha = 0.0f;
        frame.detail_alpha = 0.0f;
        have_frame = true;
    } else if (signal_phase_ == SignalPhase::Entering ||
               signal_phase_ == SignalPhase::Holding) {
        frame = SampleSignalActive(SignalActiveInputAt(now));
        have_frame = true;
    } else if (signal_phase_ == SignalPhase::Exiting) {
        frame = SampleSignalExit(static_cast<float>(now - signal_exit_started_),
                                 signal_exit_start_, animate);
        have_frame = true;
    } else if (signal_snapshot_.layout_width > 0.0f) {
        snapshot = signal_snapshot_;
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
        signal_snapshot_ = snapshot;
        morph_from_signal_ = true;
        signal_handoff_started_ = now;
    } else {
        signal_snapshot_ = {};
        morph_from_signal_ = false;
        has_pending_state_after_handoff_ = false;
        pending_state_after_handoff_ = IslandState::Compact;
    }
    signal_phase_ = SignalPhase::Idle;
    signal_hold_until_ = 0.0;
    signal_exit_started_ = 0.0;
    signal_exit_start_ = SignalFrame{};
    woke_for_signal_ = false;
    signal_interacted_ = false;
    // 轮播冻结保留到交接形变收敛或硬清，届时统一补偿
    UpdateTimelineTimer();
}

void IslandWindow::ClearSignal() {
    signal_phase_ = SignalPhase::Idle;
    signal_notice_ = {};
    signal_text_ = {};
    signal_prev_text_ = {};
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
    CompensateMarqueeFreeze(AnimationClockSeconds());
}

double IslandWindow::NextSignalDeadline() const {
    if (signal_phase_ == SignalPhase::Entering) {
        const float offset = static_cast<float>(signal_text_started_ - signal_enter_started_);
        return signal_enter_started_ +
               static_cast<double>(SignalEnterTotalSeconds(offset, signal_notice_.kind));
    }
    if (signal_phase_ == SignalPhase::Holding) {
        return signal_hold_until_;
    }
    if (signal_phase_ == SignalPhase::Exiting) {
        return signal_exit_started_ + static_cast<double>(kSignalExitSeconds);
    }
    return 0.0;
}

}  // namespace gw
