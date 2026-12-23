#include "ui/core/motion/entrance_timeline.h"

#include "ui/core/motion/motion.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

float Seconds(float milliseconds) {
    return milliseconds / 1000.0f;
}

float ExitShellBaseMs(const EntranceSpec& spec) {
    return spec.exit_shell_ms > 0.0f ? spec.exit_shell_ms : spec.shell_ms;
}

}  // namespace

EntranceTimeline::EntranceTimeline(EntranceSpec spec) : spec_(spec) {}

void EntranceTimeline::Start(EntranceDirection direction,
                             double now,
                             bool animate,
                             float time_scale) {
    const float scale = time_scale > 0.05f ? time_scale : 1.0f;
    direction_ = direction;
    started_ = now;
    reversed_ = false;
    item_snapshot_.clear();
    content_snapshot_ = 1.0f;
    shell_duration_ms_ =
        (direction == EntranceDirection::Enter ? spec_.shell_ms : ExitShellBaseMs(spec_)) * scale;
    content_duration_ms_ = spec_.content_ms * scale;
    if (direction == EntranceDirection::Enter) {
        from_shell_ = 0.0f;
        from_content_ = 0.0f;
        content_delay_ms_ = spec_.content_delay_ms * scale;
    } else {
        from_shell_ = 1.0f;
        from_content_ = 1.0f;
        content_delay_ms_ = 0.0f;
        content_duration_ms_ = spec_.content_exit_ms * scale;
    }
    shell_delay_ms_ = spec_.shell_delay_ms * scale;
    active_ = animate;
}

void EntranceTimeline::Reverse(double now, int item_count, float time_scale) {
    const float scale = time_scale > 0.05f ? time_scale : 1.0f;
    const EntrancePhases phases = Sample(now);
    const EntranceDirection next = direction_ == EntranceDirection::Enter
                                       ? EntranceDirection::Exit
                                       : EntranceDirection::Enter;
    if (next == EntranceDirection::Exit) {
        const int count = std::max(item_count, 0);
        item_snapshot_.assign(static_cast<size_t>(count), 1.0f);
        for (int i = 0; i < count; ++i) {
            item_snapshot_[static_cast<size_t>(i)] = EnterItemProgress(i, phases.elapsed_seconds);
        }
        content_snapshot_ = std::max(phases.content, 0.0001f);
    } else {
        item_snapshot_.clear();
        content_snapshot_ = 1.0f;
    }
    direction_ = next;
    reversed_ = true;
    started_ = now;
    from_shell_ = phases.shell;
    from_content_ = phases.content;
    shell_delay_ms_ = 0.0f;
    content_delay_ms_ = 0.0f;
    const float shell_remaining =
        std::abs((next == EntranceDirection::Enter ? 1.0f : 0.0f) - phases.shell);
    const float content_remaining =
        std::abs((next == EntranceDirection::Enter ? 1.0f : 0.0f) - phases.content);
    // 按剩余行程缩放时长：反向速度与正向一致，被打断后不会出现漫长的尾巴
    const float shell_base =
        next == EntranceDirection::Enter ? spec_.shell_ms : ExitShellBaseMs(spec_);
    const float content_base =
        next == EntranceDirection::Enter ? spec_.content_ms : spec_.content_exit_ms;
    shell_duration_ms_ = std::max(shell_base * shell_remaining * scale, 1.0f);
    content_duration_ms_ = std::max(content_base * content_remaining * scale, 1.0f);
    active_ = true;
}

void EntranceTimeline::Stop() {
    active_ = false;
}

EntrancePhases EntranceTimeline::Sample(double now) const {
    EntrancePhases phases;
    if (!active_) {
        const bool shown = direction_ == EntranceDirection::Enter;
        phases.shell = shown ? 1.0f : 0.0f;
        phases.content = shown ? 1.0f : 0.0f;
        phases.finished = true;
        return phases;
    }
    const float elapsed = static_cast<float>(now - started_);
    phases.elapsed_seconds = elapsed;
    if (direction_ == EntranceDirection::Enter) {
        const float shell_unit = motion::ElapsedUnit(elapsed, Seconds(shell_duration_ms_));
        const float content_unit = motion::ElapsedUnit(elapsed - Seconds(content_delay_ms_),
                                                       Seconds(content_duration_ms_));
        phases.shell = from_shell_ + (1.0f - from_shell_) * motion::EaseOutCubic(shell_unit);
        phases.content =
            from_content_ + (1.0f - from_content_) * motion::SmoothStepUnit(content_unit);
        phases.finished = shell_unit >= 1.0f && content_unit >= 1.0f;
        return phases;
    }
    const float content_unit =
        motion::ElapsedUnit(elapsed, Seconds(content_duration_ms_));
    const float shell_unit =
        motion::ElapsedUnit(elapsed - Seconds(shell_delay_ms_), Seconds(shell_duration_ms_));
    // 退场与壳体滑动共用两端平滑曲线：内容先隐，壳体连续收回，末段不突进
    phases.content = from_content_ * (1.0f - motion::SmoothStepUnit(content_unit));
    phases.shell = from_shell_ * (1.0f - motion::SmoothStepUnit(shell_unit));
    phases.finished = content_unit >= 1.0f && shell_unit >= 1.0f;
    return phases;
}

float EntranceTimeline::RemainingShellSeconds(double now) const {
    if (!active_ || direction_ != EntranceDirection::Exit) {
        return 0.0f;
    }
    const float elapsed = static_cast<float>(now - started_);
    const float delay = Seconds(shell_delay_ms_);
    if (elapsed <= delay) {
        return Seconds(shell_duration_ms_);
    }
    const float unit = motion::ElapsedUnit(elapsed - delay, Seconds(shell_duration_ms_));
    return std::max(0.0f, Seconds(shell_duration_ms_) * (1.0f - unit));
}

float EntranceTimeline::ItemProgress(int index, const EntrancePhases& phases) const {
    if (!active_) {
        return phases.content;
    }
    if (direction_ == EntranceDirection::Enter) {
        return EnterItemProgress(index, phases.elapsed_seconds);
    }
    if (index >= 0 && index < static_cast<int>(item_snapshot_.size())) {
        return std::clamp(item_snapshot_[static_cast<size_t>(index)] *
                              (phases.content / content_snapshot_),
                          0.0f, 1.0f);
    }
    return phases.content;
}

float EntranceTimeline::EnterItemProgress(int index, float elapsed_seconds) const {
    const int limit = std::max(spec_.item_stagger_max, 0);
    const int clamped = std::clamp(index, 0, limit);
    const float delay =
        Seconds(spec_.content_delay_ms + spec_.item_stagger_ms * static_cast<float>(clamped));
    const float unit = motion::ElapsedUnit(elapsed_seconds - delay, Seconds(spec_.content_ms));
    return motion::SmoothStepUnit(unit);
}

}  // namespace gw
