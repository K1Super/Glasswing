// 灵动岛信号呈现职责：复制/截图紧凑提示状态机、相位、截止、交接与退出。
#include "ui/island/island_signal_presenter.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"

#include <algorithm>

namespace gw {

void IslandSignalPresenter::SetQuitting() {
    domains_.presentation.quitting_ = true;
    domains_.signal.suppressed_screenshot_slot_.Clear();
    peers_.signal_presenter->ClearSignal();
}

bool IslandSignalPresenter::SignalCoversResidentContent() const {
    return domains_.signal.signal_phase_ == SignalPhase::Entering ||
           domains_.signal.signal_phase_ == SignalPhase::Holding ||
           domains_.signal.signal_phase_ == SignalPhase::Exiting;
}

SignalActiveInput IslandSignalPresenter::SignalActiveInputAt(double now) const {
    SignalActiveInput input;
    input.enter_elapsed = static_cast<float>(now - domains_.signal.signal_enter_started_);
    input.resident_from_alpha = domains_.signal.signal_resident_from_alpha_;
    input.text_elapsed = static_cast<float>(now - domains_.signal.signal_text_started_);
    input.prev_title_alpha = domains_.signal.signal_prev_title_alpha_;
    input.prev_detail_alpha = domains_.signal.signal_prev_detail_alpha_;
    input.prev_title_shift = domains_.signal.signal_prev_title_shift_;
    input.prev_detail_shift = domains_.signal.signal_prev_detail_shift_;
    input.kind = domains_.signal.signal_notice_.kind;
    input.animate = AnimationsEnabled();
    return input;
}

void IslandSignalPresenter::TriggerSignalGesture(double now) {
    domains_.signal.signal_gesture_started_ = now;
    if (AnimationsEnabled()) {
        domains_.presentation.logo_motion_.Press(now);
    }
}

void IslandSignalPresenter::OnCaptureNotices(std::vector<CaptureNotice> notices) {
    if (notices.empty()) {
        return;
    }
    const double now = AnimationClockSeconds();
    for (const CaptureNotice& notice : notices) {
        peers_.signal_presenter->EnqueueSignal(notice, now);
    }
}

void IslandSignalPresenter::EnqueueSignal(const CaptureNotice& notice, double now) {
    const SignalText next_text = FormatSignal(notice);
    if (next_text.title.empty()) {
        return;
    }
    if (notice.kind == CaptureKind::Screenshot && domains_.presentation.immersive_suppressed_ && !domains_.presentation.quitting_) {
        // 系统截图选择层等短暂全屏遮挡可能先触发抑制：暂存截图通知，
        // 仅当抑制快速退出时在恢复展示后补提示；长时间抑制按新鲜度丢弃。
        domains_.signal.suppressed_screenshot_slot_.Offer(notice, now);
        return;
    }
    SignalArrivalInput input;
    input.visible = domains_.presentation.visible_;
    switch (host_.presence_state()) {
        case PresenceState::Hidden:
            input.presence = SignalPresence::Hidden;
            break;
        case PresenceState::Entering:
            input.presence = SignalPresence::Appearing;
            break;
        case PresenceState::Shown:
            input.presence = SignalPresence::Shown;
            break;
        case PresenceState::Leaving:
            input.presence = SignalPresence::Leaving;
            break;
    }
    input.quitting = domains_.presentation.quitting_;
    input.immersive_suppressed = domains_.presentation.immersive_suppressed_;
    input.state = domains_.presentation.state_;
    input.morphing = domains_.presentation.morphing_;
    input.entrance_active = domains_.presentation.entrance_.active();
    input.drag_out_active = domains_.drop.drag_out_active_;
    input.drop_active = domains_.drop.drop_active_;
    input.hidden_dock = domains_.presentation.dock_hidden_target_ > 0.5f || domains_.presentation.dock_hidden_ > 0.5f;
    input.phase = domains_.signal.signal_phase_;
    input.same_text = domains_.signal.signal_phase_ != SignalPhase::Idle &&
                      domains_.signal.signal_text_.title == next_text.title &&
                      domains_.signal.signal_text_.detail == next_text.detail;
    input.seconds_since_gesture = static_cast<float>(now - domains_.signal.signal_gesture_started_);
    input.failure_toast_active =
        !domains_.feedback.toast_text_.empty() && !domains_.feedback.toast_success_ && domains_.feedback.toast_until_ > now;
    const SignalArrival arrival = DecideSignalArrival(input);
    switch (arrival.action) {
        case SignalAction::Drop:
            return;
        case SignalAction::Defer:
            domains_.signal.pending_slot_.Offer(notice, now);
            domains_.signal.signal_has_pending_ = true;
            return;
        case SignalAction::DropInDrop:
            peers_.signal_presenter->TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                host_.RequestFrames();
                peers_.content_controller->RefreshUnlessDragOut();
            }
            return;
        case SignalAction::HeaderGestureOnly:
            // 失败提示优先：只按压徽记，不覆盖失败文案
            peers_.signal_presenter->TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                host_.RequestFrames();
                host_.Invalidate();
            }
            return;
        case SignalAction::HeaderToast:
            peers_.feedback->ShowToast(next_text.title, true);
            peers_.signal_presenter->TriggerSignalGesture(now);
            if (AnimationsEnabled()) {
                host_.RequestFrames();
            }
            return;
        case SignalAction::ResumeFromExit:
            peers_.signal_presenter->ResumeFromExit(notice, now);
            return;
        case SignalAction::MergeExtend:
            if (domains_.signal.signal_phase_ == SignalPhase::Waking) {
                return;
            }
            domains_.signal.signal_hold_until_ = std::max(
                domains_.signal.signal_hold_until_, now + static_cast<double>(kSignalHoldSeconds));
            if (arrival.light_pulse) {
                domains_.signal.signal_gesture_started_ = now;
                if (AnimationsEnabled()) {
                    domains_.presentation.logo_motion_.Press(now);
                }
            }
            host_.RequestFrames();
            host_.Invalidate();
            peers_.feedback->ArmFeedbackTimer();
            return;
        case SignalAction::MergeSwap: {
            if (domains_.signal.signal_phase_ == SignalPhase::Waking) {
                domains_.signal.signal_notice_ = notice;
                domains_.signal.signal_text_ = next_text;
                return;
            }
            const SignalFrame frame = SampleSignalActive(peers_.signal_presenter->SignalActiveInputAt(now));
            domains_.signal.signal_prev_notice_ = domains_.signal.signal_notice_;
            domains_.signal.signal_prev_text_ = domains_.signal.signal_text_;
            domains_.signal.signal_prev_title_alpha_ = frame.title_alpha;
            domains_.signal.signal_prev_detail_alpha_ = frame.detail_alpha;
            domains_.signal.signal_prev_title_shift_ = frame.title_shift;
            domains_.signal.signal_prev_detail_shift_ = frame.detail_shift;
            domains_.signal.signal_notice_ = notice;
            domains_.signal.signal_text_ = next_text;
            domains_.signal.signal_text_started_ = now;
            const float offset = static_cast<float>(now - domains_.signal.signal_enter_started_);
            domains_.signal.signal_hold_until_ =
                domains_.signal.signal_enter_started_ +
                static_cast<double>(SignalEnterTotalSeconds(offset, notice.kind)) +
                static_cast<double>(kSignalHoldSeconds);
            peers_.signal_presenter->TriggerSignalGesture(now);
            host_.RequestFrames();
            host_.Invalidate();
            peers_.feedback->ArmFeedbackTimer();
            return;
        }
        case SignalAction::Wake: {
            // 隔离悬停触发：巡检与意图计时在唤醒期间不得自动进入速览
            peers_.input->StopHoverAudit();
            KillTimer(host_.window_handle(), island_timers::kHoverEnter);
            KillTimer(host_.window_handle(), island_timers::kHoverLeave);
            domains_.gesture.hover_enter_armed_ = false;
            domains_.gesture.hover_leave_armed_ = false;
            domains_.gesture.hover_intent_valid_ = false;
            domains_.signal.woke_for_signal_ = true;
            domains_.signal.signal_interacted_ = false;
            domains_.signal.signal_notice_ = notice;
            domains_.signal.signal_text_ = next_text;
            domains_.signal.signal_prev_notice_ = {};
            domains_.signal.signal_prev_text_ = {};
            domains_.signal.signal_prev_title_alpha_ = 0.0f;
            domains_.signal.signal_prev_detail_alpha_ = 0.0f;
            domains_.signal.signal_prev_title_shift_ = 0.0f;
            domains_.signal.signal_prev_detail_shift_ = 0.0f;
            domains_.signal.signal_resident_from_alpha_ = 1.0f;
            domains_.signal.signal_phase_ = SignalPhase::Waking;
            domains_.presentation.idle_from_ = now;
            peers_.state_machine->RaiseAboveAll();
            peers_.state_machine->SetDockHidden(0.0f, kSignalWakeDockSeconds, true);
            host_.RequestFrames();
            host_.Invalidate();
            return;
        }
        case SignalAction::Start:
            peers_.signal_presenter->BeginEntering(notice, now);
            return;
    }
}

void IslandSignalPresenter::PumpSignal(double now) {
    if (!domains_.signal.pending_slot_.has) {
        domains_.signal.signal_has_pending_ = false;
        return;
    }
    if (domains_.presentation.state_ != IslandState::Compact || domains_.presentation.morphing_ || !host_.interactive() ||
        domains_.presentation.entrance_.active() || domains_.drop.drag_out_active_) {
        return;
    }
    CaptureNotice notice;
    const bool taken = domains_.signal.pending_slot_.Take(now, kSignalPendingMaxSeconds, &notice);
    domains_.signal.signal_has_pending_ = false;
    if (taken) {
        peers_.signal_presenter->EnqueueSignal(notice, now);
    }
}

void IslandSignalPresenter::BeginEntering(const CaptureNotice& notice, double now) {
    domains_.signal.signal_notice_ = notice;
    domains_.signal.signal_text_ = FormatSignal(notice);
    domains_.signal.signal_prev_notice_ = {};
    domains_.signal.signal_prev_text_ = {};
    domains_.signal.signal_prev_title_alpha_ = 0.0f;
    domains_.signal.signal_prev_detail_alpha_ = 0.0f;
    domains_.signal.signal_prev_title_shift_ = 0.0f;
    domains_.signal.signal_prev_detail_shift_ = 0.0f;
    domains_.signal.signal_resident_from_alpha_ = 1.0f;
    domains_.signal.signal_enter_started_ = now;
    domains_.signal.signal_text_started_ = now;
    domains_.signal.signal_phase_ = SignalPhase::Entering;
    domains_.signal.signal_hold_until_ = now + static_cast<double>(SignalSettleSeconds(notice.kind)) +
                         static_cast<double>(kSignalHoldSeconds);
    if (!domains_.signal.signal_marquee_frozen_) {
        domains_.signal.signal_marquee_frozen_ = true;
        domains_.signal.marquee_freeze_started_ = now;
    }
    if (!AnimationsEnabled()) {
        // 减少动效：直接静态终态，由反馈定时器同步收尾
        domains_.signal.signal_phase_ = SignalPhase::Holding;
        domains_.signal.signal_hold_until_ = now + static_cast<double>(kSignalHoldSeconds);
        peers_.state_machine->UpdateTimelineTimer();
        peers_.feedback->ArmFeedbackTimer();
        host_.Invalidate();
        return;
    }
    peers_.signal_presenter->TriggerSignalGesture(now);
    peers_.state_machine->UpdateTimelineTimer();
    host_.RequestFrames();
    peers_.feedback->ArmFeedbackTimer();
    host_.Invalidate();
}

void IslandSignalPresenter::ResumeFromExit(const CaptureNotice& notice, double now) {
    const bool animate = AnimationsEnabled();
    const SignalFrame exit_frame =
        SampleSignalExit(static_cast<float>(now - domains_.signal.signal_exit_started_), domains_.signal.signal_exit_start_, animate);
    domains_.signal.signal_prev_notice_ = domains_.signal.signal_notice_;
    domains_.signal.signal_prev_text_ = domains_.signal.signal_text_;
    domains_.signal.signal_prev_title_alpha_ = exit_frame.title_alpha;
    domains_.signal.signal_prev_detail_alpha_ = exit_frame.detail_alpha;
    domains_.signal.signal_prev_title_shift_ = exit_frame.title_shift;
    domains_.signal.signal_prev_detail_shift_ = exit_frame.detail_shift;
    domains_.signal.signal_notice_ = notice;
    domains_.signal.signal_text_ = FormatSignal(notice);
    domains_.signal.signal_resident_from_alpha_ = exit_frame.resident_alpha;
    domains_.signal.signal_enter_started_ = now;
    domains_.signal.signal_text_started_ = now;
    domains_.signal.signal_phase_ = SignalPhase::Entering;
    domains_.signal.signal_hold_until_ = now + static_cast<double>(SignalSettleSeconds(notice.kind)) +
                         static_cast<double>(kSignalHoldSeconds);
    if (!domains_.signal.signal_marquee_frozen_) {
        domains_.signal.signal_marquee_frozen_ = true;
        domains_.signal.marquee_freeze_started_ = now;
    }
    if (!AnimationsEnabled()) {
        domains_.signal.signal_phase_ = SignalPhase::Holding;
        domains_.signal.signal_hold_until_ = now + static_cast<double>(kSignalHoldSeconds);
        peers_.state_machine->UpdateTimelineTimer();
        peers_.feedback->ArmFeedbackTimer();
        host_.Invalidate();
        return;
    }
    peers_.signal_presenter->TriggerSignalGesture(now);
    peers_.state_machine->UpdateTimelineTimer();
    host_.RequestFrames();
    peers_.feedback->ArmFeedbackTimer();
    host_.Invalidate();
}

void IslandSignalPresenter::BeginExit(double now) {
    if (domains_.signal.signal_phase_ != SignalPhase::Holding) {
        return;
    }
    // 退场以当前活动相位为起点：文本从当前亮度淡出、常驻层从当前值补入，
    // 起点若为零会让提示文案瞬间消失而不是淡出
    domains_.signal.signal_exit_started_ = now;
    domains_.signal.signal_exit_start_ = SignalExitStartFrame(
        SampleSignalActive(peers_.signal_presenter->SignalActiveInputAt(now)));
    domains_.signal.signal_phase_ = SignalPhase::Exiting;
    if (!AnimationsEnabled()) {
        peers_.signal_presenter->FinishSignal(now);
        return;
    }
    host_.RequestFrames();
    host_.Invalidate();
    peers_.feedback->ArmFeedbackTimer();
}

void IslandSignalPresenter::FinishSignal(double now) {
    if (domains_.signal.signal_phase_ != SignalPhase::Exiting) {
        return;
    }
    domains_.signal.signal_phase_ = SignalPhase::Idle;
    domains_.signal.signal_notice_ = {};
    domains_.signal.signal_text_ = {};
    domains_.signal.signal_prev_notice_ = {};
    domains_.signal.signal_prev_text_ = {};
    domains_.signal.signal_prev_title_alpha_ = 0.0f;
    domains_.signal.signal_prev_detail_alpha_ = 0.0f;
    domains_.signal.signal_prev_title_shift_ = 0.0f;
    domains_.signal.signal_prev_detail_shift_ = 0.0f;
    domains_.signal.signal_enter_started_ = 0.0;
    domains_.signal.signal_text_started_ = 0.0;
    domains_.signal.signal_hold_until_ = 0.0;
    domains_.signal.signal_exit_started_ = 0.0;
    domains_.signal.signal_exit_start_ = SignalFrame{};
    domains_.signal.morph_from_signal_ = false;
    domains_.signal.signal_snapshot_ = {};
    domains_.signal.has_pending_state_after_handoff_ = false;
    domains_.signal.pending_state_after_handoff_ = IslandState::Compact;
    peers_.marquee->CompensateMarqueeFreeze(now);
    peers_.state_machine->UpdateTimelineTimer();
    domains_.presentation.idle_from_ = now;
    const bool retract = ShouldQuickRetract(domains_.signal.woke_for_signal_, domains_.signal.signal_interacted_, domains_.gesture.cursor_inside_,
                                            domains_.presentation.state_ == IslandState::Compact,
                                            peers_.content_controller->MediaPresent() && peers_.content_controller->DisplayPlaying());
    // 提示结束后长标题按同一时钟接续滚动：相位只由标题身份与时钟决定，
    // 快速收起与否都不需要额外的相位作废标记
    domains_.signal.woke_for_signal_ = false;
    domains_.signal.signal_interacted_ = false;
    if (retract) {
        peers_.state_machine->SetDockHidden(1.0f);
    }
    host_.RequestFrames();
    host_.Invalidate();
}

bool IslandSignalPresenter::AdvanceSignalFrame(double now) {
    if (domains_.signal.signal_phase_ == SignalPhase::Idle || domains_.drop.drag_out_active_) {
        return false;
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Waking) {
        if (domains_.presentation.dock_hidden_ <= kSignalWakeRevealAt) {
            peers_.signal_presenter->BeginEntering(domains_.signal.signal_notice_, now);
            return true;
        }
        return domains_.presentation.dock_hidden_ != domains_.presentation.dock_hidden_target_ || domains_.presentation.dock_hidden_ > kSignalWakeRevealAt;
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Entering) {
        const float enter_elapsed = static_cast<float>(now - domains_.signal.signal_enter_started_);
        const float text_elapsed = static_cast<float>(now - domains_.signal.signal_text_started_);
        if (SignalActiveSettled(enter_elapsed, text_elapsed, domains_.signal.signal_notice_.kind)) {
            // 吸附到稳定终态：常驻 0、主辅文 1，进入 Holding 无接缝
            domains_.signal.signal_prev_title_alpha_ = 0.0f;
            domains_.signal.signal_prev_detail_alpha_ = 0.0f;
            domains_.signal.signal_prev_title_shift_ = 0.0f;
            domains_.signal.signal_prev_detail_shift_ = 0.0f;
            domains_.signal.signal_phase_ = SignalPhase::Holding;
            const float offset = static_cast<float>(domains_.signal.signal_text_started_ - domains_.signal.signal_enter_started_);
            domains_.signal.signal_hold_until_ =
                domains_.signal.signal_enter_started_ +
                static_cast<double>(SignalEnterTotalSeconds(offset, domains_.signal.signal_notice_.kind)) +
                static_cast<double>(kSignalHoldSeconds);
            peers_.feedback->ArmFeedbackTimer();
            return true;
        }
        return true;
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Holding) {
        if (now >= domains_.signal.signal_hold_until_) {
            peers_.signal_presenter->BeginExit(now);
            return true;
        }
        return false;
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Exiting) {
        if (!AnimationsEnabled() ||
            now >= domains_.signal.signal_exit_started_ + static_cast<double>(kSignalExitSeconds)) {
            peers_.signal_presenter->FinishSignal(now);
            return true;
        }
        return true;
    }
    return false;
}

void IslandSignalPresenter::AdvanceSignalDeadline(double now) {
    if (domains_.signal.signal_phase_ == SignalPhase::Entering) {
        peers_.signal_presenter->AdvanceSignalFrame(now);
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Holding && now >= domains_.signal.signal_hold_until_) {
        peers_.signal_presenter->BeginExit(now);
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Exiting) {
        if (!AnimationsEnabled() ||
            now >= domains_.signal.signal_exit_started_ + static_cast<double>(kSignalExitSeconds)) {
            peers_.signal_presenter->FinishSignal(now);
        }
    }
}

void IslandSignalPresenter::CancelActiveSignal(bool clear_pending) {
    if (clear_pending) {
        domains_.signal.pending_slot_.Clear();
        domains_.signal.signal_has_pending_ = false;
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Idle && !domains_.signal.morph_from_signal_) {
        return;
    }
    const double now = AnimationClockSeconds();
    const bool animate = AnimationsEnabled();
    SignalSnapshot snapshot;
    snapshot.layout_width = domains_.presentation.metrics_.width;
    snapshot.prev_text = domains_.signal.signal_prev_text_;
    snapshot.text = domains_.signal.signal_text_;
    bool have_frame = false;
    SignalFrame frame;
    if (domains_.signal.signal_phase_ == SignalPhase::Waking) {
        frame = SignalFrame{};
        frame.resident_alpha = 1.0f;
        frame.title_alpha = 0.0f;
        frame.detail_alpha = 0.0f;
        have_frame = true;
    } else if (domains_.signal.signal_phase_ == SignalPhase::Entering ||
               domains_.signal.signal_phase_ == SignalPhase::Holding) {
        frame = SampleSignalActive(peers_.signal_presenter->SignalActiveInputAt(now));
        have_frame = true;
    } else if (domains_.signal.signal_phase_ == SignalPhase::Exiting) {
        frame = SampleSignalExit(static_cast<float>(now - domains_.signal.signal_exit_started_),
                                 domains_.signal.signal_exit_start_, animate);
        have_frame = true;
    } else if (domains_.signal.signal_snapshot_.layout_width > 0.0f) {
        snapshot = domains_.signal.signal_snapshot_;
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
        domains_.signal.signal_snapshot_ = snapshot;
        domains_.signal.morph_from_signal_ = true;
        domains_.signal.signal_handoff_started_ = now;
    } else {
        domains_.signal.signal_snapshot_ = {};
        domains_.signal.morph_from_signal_ = false;
        domains_.signal.has_pending_state_after_handoff_ = false;
        domains_.signal.pending_state_after_handoff_ = IslandState::Compact;
    }
    domains_.signal.signal_phase_ = SignalPhase::Idle;
    domains_.signal.signal_hold_until_ = 0.0;
    domains_.signal.signal_exit_started_ = 0.0;
    domains_.signal.signal_exit_start_ = SignalFrame{};
    domains_.signal.woke_for_signal_ = false;
    domains_.signal.signal_interacted_ = false;
    // 轮播冻结保留到交接形变收敛或硬清，届时统一补偿
    peers_.state_machine->UpdateTimelineTimer();
}

void IslandSignalPresenter::ClearSignal() {
    // 字段清单由信号域自复位维护；这里只补条带冻结补偿这一跨域副作用
    domains_.signal.Reset(ResetKind::Compact);
    peers_.marquee->CompensateMarqueeFreeze(AnimationClockSeconds());
}

void IslandSignalPresenter::OnLanguageChanged() {
    // 提示胶囊可见期间切换语言：当前文案与换手中的上一条文案都按通知来源重解析
    if (domains_.signal.signal_phase_ == SignalPhase::Idle) {
        return;
    }
    domains_.signal.signal_text_ = FormatSignal(domains_.signal.signal_notice_);
    if (!domains_.signal.signal_prev_text_.title.empty()) {
        domains_.signal.signal_prev_text_ = FormatSignal(domains_.signal.signal_prev_notice_);
    }
}

double IslandSignalPresenter::NextSignalDeadline() const {
    if (domains_.signal.signal_phase_ == SignalPhase::Entering) {
        const float offset = static_cast<float>(domains_.signal.signal_text_started_ - domains_.signal.signal_enter_started_);
        return domains_.signal.signal_enter_started_ +
               static_cast<double>(SignalEnterTotalSeconds(offset, domains_.signal.signal_notice_.kind));
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Holding) {
        return domains_.signal.signal_hold_until_;
    }
    if (domains_.signal.signal_phase_ == SignalPhase::Exiting) {
        return domains_.signal.signal_exit_started_ + static_cast<double>(kSignalExitSeconds);
    }
    return 0.0;
}

}  // namespace gw
