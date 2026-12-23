// 灵动岛反馈职责：toast、复制反馈、统一反馈定时器与乐观播放收尾。
#include "ui/island/island_feedback.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"

#include <algorithm>

namespace gw {

void IslandFeedback::StartFeedbackTimer(UINT milliseconds) {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        KillTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer);
        return;
    }
    SetTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer, milliseconds, nullptr);
}

void IslandFeedback::ArmFeedbackTimer() {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        KillTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer);
        return;
    }
    const double now = AnimationClockSeconds();
    double next = 0.0;
    const auto track = [&next](double deadline) {
        if (deadline <= 0.0) {
            return;
        }
        next = next > 0.0 ? std::min(next, deadline) : deadline;
    };
    if (owner_.copied_id_ != 0) {
        track(owner_.copied_until_);
    }
    if (owner_.pending_seek_seconds_ >= 0.0) {
        track(owner_.pending_seek_until_);
    }
    if (owner_.optimistic_active_) {
        track(owner_.optimistic_until_);
    }
    if (owner_.copied_shot_id_ != 0) {
        track(owner_.copied_shot_until_);
    }
    track(owner_.signal_presenter_.NextSignalDeadline());
    if (next > now) {
        SetTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer,
                 static_cast<UINT>(std::max(20.0, (next - now) * 1000.0)), nullptr);
    } else {
        KillTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer);
    }
}

void IslandFeedback::ShowToast(std::wstring text, bool success) {
    if (text.empty() || !owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    owner_.toast_text_ = std::move(text);
    owner_.toast_success_ = success;
    owner_.toast_started_ = AnimationClockSeconds();
    owner_.toast_until_ = owner_.toast_started_ + island_timing::kToastSeconds;
    owner_.StartFrames();
    owner_.Refresh();
}

void IslandFeedback::ClearToast() {
    if (owner_.toast_text_.empty() && owner_.toast_until_ <= 0.0) {
        return;
    }
    owner_.toast_text_.clear();
    owner_.toast_started_ = 0.0;
    owner_.toast_until_ = 0.0;
    // 提示结束即恢复闲置计时：反馈期间不自动隐藏，结束后从此刻重新起算
    owner_.idle_from_ = AnimationClockSeconds();
}

float IslandFeedback::ToastAlpha() const {
    if (owner_.toast_text_.empty() || owner_.toast_until_ <= 0.0) {
        return 0.0f;
    }
    if (!AnimationsEnabled()) {
        return 1.0f;
    }
    const double now = AnimationClockSeconds();
    const float fade_in = motion::EaseOutCubic(motion::ElapsedUnit(
        static_cast<float>(now - owner_.toast_started_), island_timing::kToastInSeconds));
    const float fade_out = 1.0f - motion::EaseInCubic(motion::ElapsedUnit(
                                       static_cast<float>(now - (owner_.toast_until_ -
                                                                 island_timing::kToastOutSeconds)),
                                       island_timing::kToastOutSeconds));
    return std::clamp(std::min(fade_in, fade_out), 0.0f, 1.0f);
}

void IslandFeedback::OnCopyCompleted() {
    const auto results = owner_.clipboard_.TakeCopyResults();
    if (results.empty()) {
        return;
    }
    const double now = AnimationClockSeconds();
    for (const auto& result : results) {
        if (result.ok) {
            owner_.copied_id_ = result.id;
            owner_.copied_until_ = now + island_timing::kCopiedFeedbackSeconds;
            if (AnimationsEnabled() && owner_.state_machine_.IsSurfaceActive()) {
                owner_.logo_motion_.Press(now);
                owner_.StartFrames();
            }
        } else {
            if (owner_.copied_id_ == result.id) {
                owner_.copied_id_ = 0;
                owner_.copied_until_ = 0.0;
            }
            owner_.feedback_.ShowToast(L"复制失败", false);
        }
    }
    owner_.feedback_.ArmFeedbackTimer();
    owner_.content_controller_.RefreshUnlessDragOut();
}

void IslandFeedback::OnFeedbackTimer() {
    const double now = AnimationClockSeconds();
    bool changed = false;
    if (owner_.copied_id_ != 0 && now >= owner_.copied_until_) {
        owner_.copied_id_ = 0;
        changed = true;
    }
    if (owner_.copied_shot_id_ != 0 && now >= owner_.copied_shot_until_) {
        owner_.copied_shot_id_ = 0;
        changed = true;
    }
    if (owner_.pending_seek_seconds_ >= 0.0 && now >= owner_.pending_seek_until_) {
        owner_.pending_seek_seconds_ = -1.0;
        changed = true;
    }
    // 播放键乐观状态到期仍未见匹配快照：放弃假设，回到真实播放态
    if (owner_.optimistic_active_ && now >= owner_.optimistic_until_) {
        owner_.optimistic_active_ = false;
        owner_.state_machine_.UpdateTimelineTimer();
        changed = true;
    }
    if (changed) {
        owner_.Refresh();
    }
    owner_.signal_presenter_.AdvanceSignalDeadline(now);
    // 截止时间统一由 ArmFeedbackTimer 计算，避免多处各自推进同一枚定时器
    owner_.feedback_.ArmFeedbackTimer();
}

}  // namespace gw
