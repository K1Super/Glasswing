// 灵动岛反馈职责：toast、复制反馈、统一反馈定时器与乐观播放收尾。
#include "ui/island/island_feedback.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"

#include <algorithm>

namespace gw {

void IslandFeedback::StartFeedbackTimer(UINT milliseconds) {
    if (!peers_.state_machine->IsSurfaceActive()) {
        KillTimer(host_.window_handle(), island_timers::kFeedback);
        return;
    }
    SetTimer(host_.window_handle(), island_timers::kFeedback, milliseconds, nullptr);
}

void IslandFeedback::ArmFeedbackTimer() {
    if (!peers_.state_machine->IsSurfaceActive()) {
        KillTimer(host_.window_handle(), island_timers::kFeedback);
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
    if (domains_.feedback.copied_id_ != 0) {
        track(domains_.feedback.copied_until_);
    }
    if (domains_.media.pending_seek_seconds_ >= 0.0) {
        track(domains_.media.pending_seek_until_);
    }
    if (domains_.media.optimistic_active_) {
        track(domains_.media.optimistic_until_);
    }
    if (domains_.feedback.copied_shot_id_ != 0) {
        track(domains_.feedback.copied_shot_until_);
    }
    track(peers_.signal_presenter->NextSignalDeadline());
    if (next > now) {
        SetTimer(host_.window_handle(), island_timers::kFeedback,
                 static_cast<UINT>(std::max(20.0, (next - now) * 1000.0)), nullptr);
    } else {
        KillTimer(host_.window_handle(), island_timers::kFeedback);
    }
}

void IslandFeedback::ShowToast(i18n::StringId id, bool success) {
    PresentToast(i18n::Text(id), id, false, 0, success);
}

void IslandFeedback::ShowToast(i18n::StringId id, std::size_t count, bool success) {
    PresentToast(i18n::FormatCount(id, count), id, true, count, success);
}

void IslandFeedback::ShowToast(std::wstring text, bool success) {
    PresentToast(std::move(text), i18n::StringId::Count, false, 0, success);
}

void IslandFeedback::PresentToast(std::wstring text, i18n::StringId id, bool has_count,
                                  std::size_t count, bool success) {
    if (text.empty() || !peers_.state_machine->IsSurfaceActive()) {
        return;
    }
    domains_.feedback.toast_id_ = id;
    domains_.feedback.toast_has_count_ = has_count;
    domains_.feedback.toast_count_ = count;
    domains_.feedback.toast_text_ = std::move(text);
    domains_.feedback.toast_success_ = success;
    domains_.feedback.toast_started_ = AnimationClockSeconds();
    domains_.feedback.toast_until_ = domains_.feedback.toast_started_ + island_timing::kToastSeconds;
    host_.RequestFrames();
    host_.Invalidate();
}

void IslandFeedback::OnLanguageChanged() {
    // 可见 Toast 按保存的词条 id 重新解析：切换语言后不再显示旧语种
    if (domains_.feedback.toast_id_ == i18n::StringId::Count ||
        domains_.feedback.toast_text_.empty()) {
        return;
    }
    domains_.feedback.toast_text_ =
        domains_.feedback.toast_has_count_
            ? i18n::FormatCount(domains_.feedback.toast_id_, domains_.feedback.toast_count_)
            : std::wstring(i18n::Text(domains_.feedback.toast_id_));
    host_.Invalidate();
}

void IslandFeedback::ClearToast() {
    if (domains_.feedback.toast_text_.empty() && domains_.feedback.toast_until_ <= 0.0) {
        return;
    }
    domains_.feedback.toast_text_.clear();
    domains_.feedback.toast_id_ = i18n::StringId::Count;
    domains_.feedback.toast_has_count_ = false;
    domains_.feedback.toast_count_ = 0;
    domains_.feedback.toast_started_ = 0.0;
    domains_.feedback.toast_until_ = 0.0;
    // 提示结束即恢复闲置计时：反馈期间不自动隐藏，结束后从此刻重新起算
    domains_.presentation.idle_from_ = AnimationClockSeconds();
}

float IslandFeedback::ToastAlpha() const {
    if (domains_.feedback.toast_text_.empty() || domains_.feedback.toast_until_ <= 0.0) {
        return 0.0f;
    }
    if (!AnimationsEnabled()) {
        return 1.0f;
    }
    const double now = AnimationClockSeconds();
    const float fade_in = motion::EaseOutCubic(motion::ElapsedUnit(
        static_cast<float>(now - domains_.feedback.toast_started_), island_timing::kToastInSeconds));
    const float fade_out = 1.0f - motion::EaseInCubic(motion::ElapsedUnit(
                                       static_cast<float>(now - (domains_.feedback.toast_until_ -
                                                                 island_timing::kToastOutSeconds)),
                                       island_timing::kToastOutSeconds));
    return std::clamp(std::min(fade_in, fade_out), 0.0f, 1.0f);
}

void IslandFeedback::OnCopyCompleted() {
    const auto results = services_.clipboard.TakeCopyResults();
    if (results.empty()) {
        return;
    }
    const double now = AnimationClockSeconds();
    for (const auto& result : results) {
        if (result.ok) {
            domains_.feedback.copied_id_ = result.id;
            domains_.feedback.copied_until_ = now + island_timing::kCopiedFeedbackSeconds;
            if (AnimationsEnabled() && peers_.state_machine->IsSurfaceActive()) {
                domains_.presentation.logo_motion_.Press(now);
                host_.RequestFrames();
            }
        } else {
            if (domains_.feedback.copied_id_ == result.id) {
                domains_.feedback.copied_id_ = 0;
                domains_.feedback.copied_until_ = 0.0;
            }
            peers_.feedback->ShowToast(i18n::StringId::ToastCopyFailed, false);
        }
    }
    peers_.feedback->ArmFeedbackTimer();
    peers_.content_controller->RefreshUnlessDragOut();
}

void IslandFeedback::OnFeedbackTimer() {
    const double now = AnimationClockSeconds();
    bool changed = false;
    if (domains_.feedback.copied_id_ != 0 && now >= domains_.feedback.copied_until_) {
        domains_.feedback.copied_id_ = 0;
        changed = true;
    }
    if (domains_.feedback.copied_shot_id_ != 0 && now >= domains_.feedback.copied_shot_until_) {
        domains_.feedback.copied_shot_id_ = 0;
        changed = true;
    }
    if (domains_.media.pending_seek_seconds_ >= 0.0 && now >= domains_.media.pending_seek_until_) {
        domains_.media.pending_seek_seconds_ = -1.0;
        changed = true;
    }
    // 播放键乐观状态到期仍未见匹配快照：放弃假设，回到真实播放态
    if (domains_.media.optimistic_active_ && now >= domains_.media.optimistic_until_) {
        domains_.media.optimistic_active_ = false;
        // 回收乐观态会翻转播放键语义：指示形态必须同步交接，
        // 否则指示会停在错误的跳动/静止状态直到下一次媒体事件
        peers_.content_controller->SyncPlayVisual();
        peers_.state_machine->UpdateTimelineTimer();
        changed = true;
    }
    if (changed) {
        host_.Invalidate();
    }
    peers_.signal_presenter->AdvanceSignalDeadline(now);
    // 截止时间统一由 ArmFeedbackTimer 计算，避免多处各自推进同一枚定时器
    peers_.feedback->ArmFeedbackTimer();
}

}  // namespace gw
