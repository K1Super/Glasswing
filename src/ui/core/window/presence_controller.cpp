// 呈现状态机：三轴状态与时间推进，全部逻辑与窗口句柄、几何换算无关。
// 行为契约见 docs/presence-controller-contract.md。
#include "ui/core/window/presence_controller.h"

#include <algorithm>

namespace gw {
namespace {

float PositiveOr(float value, float fallback) {
    return value > 0.0f ? value : fallback;
}

float ClampUnitValue(float value) {
    return std::clamp(value, 0.0f, 1.0f);
}

}  // namespace

void PresenceController::ResetAxes() {
    axes_.state = PresenceState::Hidden;
    axes_.motion = MotionKind::None;
    axes_.reveal_progress = 1.0f;
    axes_.slide_offset = 0.0f;
    reveal_.from = 1.0f;
    reveal_.alpha = 1.0f;
    reveal_.alpha_from = 1.0f;
    reveal_.origin = 1.0f;
    slide_.from = 0.0f;
}

float PresenceController::normalized_progress() const {
    if (axes_.motion == MotionKind::Slide) {
        return 1.0f - ClampUnitValue(axes_.slide_offset);
    }
    if (axes_.state == PresenceState::Hidden) {
        return 0.0f;
    }
    const float span = 1.0f - reveal_.origin;
    if (span <= 1e-4f) {
        return 1.0f;
    }
    return std::clamp((axes_.reveal_progress - reveal_.origin) / span, 0.0f, 1.0f);
}

PresenceOutcome PresenceController::Show(const ShowRequest& request, double now) {
    if (request.immediate) {
        return ShowNow(now);
    }
    if (const auto* reveal = std::get_if<RevealSpec>(&request.motion)) {
        return BeginReveal(*reveal, now);
    }
    return BeginSlide(std::get<SlideSpec>(request.motion), now);
}

PresenceOutcome PresenceController::BeginReveal(const RevealSpec& spec, double now) {
    PresenceOutcome outcome;
    reveal_.anchor = spec.anchor;
    reveal_.duration = PositiveOr(spec.duration_seconds, motion::timing::kRevealInSeconds);
    const float start = ClampUnitValue(spec.start_scale);
    switch (axes_.state) {
        case PresenceState::Shown:
            // 已呈现的浮层只跟随新的锚点与尺寸，不重复入场
            reveal_.scale_content = spec.scale_content;
            reveal_.start_scale = start;
            outcome.effects = PresenceEffect::ApplyBounds;
            return outcome;
        case PresenceState::Hidden:
            reveal_.scale_content = spec.scale_content;
            reveal_.start_scale = start;
            reveal_.from = spec.scale_content ? start : 1.0f;
            reveal_.origin = reveal_.from;
            reveal_.alpha = 0.0f;
            reveal_.alpha_from = 0.0f;
            reveal_.started = now;
            axes_.reveal_progress = reveal_.from;
            axes_.state = PresenceState::Entering;
            axes_.motion = MotionKind::Reveal;
            outcome.state_changed = true;
            outcome.effects = PresenceEffect::PositionFirstFrame | PresenceEffect::ShowWindow |
                              PresenceEffect::RequestFrames;
            return outcome;
        case PresenceState::Entering:
            if (axes_.motion == MotionKind::Reveal) {
                // 7.1-1：重复 Show 不重置进度；以当前进度为新起点，时长更新也不跳变
                reveal_.scale_content = spec.scale_content;
                reveal_.start_scale = start;
                reveal_.from = axes_.reveal_progress;
                reveal_.alpha_from = reveal_.alpha;
                reveal_.started = now;
                outcome.effects =
                    PresenceEffect::PositionFirstFrame | PresenceEffect::RequestFrames;
                return outcome;
            }
            // Slide → Reveal：按整体完成度映射，不跳变
            reveal_.scale_content = spec.scale_content;
            reveal_.start_scale = start;
            reveal_.from = spec.scale_content
                               ? start + (1.0f - start) * normalized_progress()
                               : 1.0f;
            reveal_.origin = reveal_.from;
            reveal_.alpha_from = reveal_.alpha;
            reveal_.started = now;
            axes_.reveal_progress = reveal_.from;
            axes_.slide_offset = 0.0f;
            axes_.motion = MotionKind::Reveal;
            outcome.effects = PresenceEffect::PositionFirstFrame | PresenceEffect::RequestFrames;
            return outcome;
        case PresenceState::Leaving:
            reveal_.scale_content = spec.scale_content;
            reveal_.start_scale = start;
            if (axes_.motion == MotionKind::Slide) {
                reveal_.from = spec.scale_content
                                   ? start + (1.0f - start) * normalized_progress()
                                   : 1.0f;
                axes_.reveal_progress = reveal_.from;
            } else if (!spec.scale_content && axes_.reveal_progress < 1.0f) {
                // 退场已收缩到小于完整尺寸：继续以缩放形态接续，避免瞬间跳回满尺寸
                reveal_.scale_content = true;
            }
            reveal_.from = axes_.reveal_progress;
            reveal_.origin = reveal_.from;
            reveal_.alpha_from = reveal_.alpha;
            reveal_.started = now;
            axes_.state = PresenceState::Entering;
            axes_.motion = MotionKind::Reveal;
            axes_.slide_offset = 0.0f;
            outcome.state_changed = true;
            outcome.effects = PresenceEffect::PositionFirstFrame | PresenceEffect::ShowWindow |
                              PresenceEffect::RequestFrames;
            return outcome;
    }
    return outcome;
}

PresenceOutcome PresenceController::BeginSlide(const SlideSpec& spec, double now) {
    PresenceOutcome outcome;
    slide_.hide_offset_px = spec.hide_offset_px;
    slide_.duration = PositiveOr(spec.duration_seconds, motion::timing::kSlideInSeconds);
    switch (axes_.state) {
        case PresenceState::Shown:
            // 已呈现：只更新目标参数，不重播滑动
            return outcome;
        case PresenceState::Hidden:
            slide_.from = 1.0f;
            axes_.slide_offset = 1.0f;
            slide_.started = now;
            axes_.state = PresenceState::Entering;
            axes_.motion = MotionKind::Slide;
            outcome.state_changed = true;
            outcome.effects = PresenceEffect::PositionFirstFrame | PresenceEffect::ShowWindow |
                              PresenceEffect::RequestFrames;
            return outcome;
        case PresenceState::Entering:
            if (axes_.motion == MotionKind::Slide) {
                // 同 Motion：从当前位置按新时长重算速度
                slide_.from = axes_.slide_offset;
                slide_.started = now;
                outcome.effects = PresenceEffect::RequestFrames;
                return outcome;
            }
            axes_.slide_offset = 1.0f - normalized_progress();
            slide_.from = axes_.slide_offset;
            slide_.started = now;
            axes_.reveal_progress = 1.0f;
            axes_.motion = MotionKind::Slide;
            outcome.effects = PresenceEffect::PositionFirstFrame | PresenceEffect::RequestFrames;
            return outcome;
        case PresenceState::Leaving:
            slide_.from = axes_.slide_offset;
            if (axes_.motion == MotionKind::Reveal) {
                // Reveal 退场中切换为滑动入场：按整体完成度映射位移，不跳回端点
                slide_.from = 1.0f - normalized_progress();
            }
            axes_.slide_offset = slide_.from;
            slide_.started = now;
            axes_.state = PresenceState::Entering;
            axes_.motion = MotionKind::Slide;
            axes_.reveal_progress = 1.0f;
            outcome.state_changed = true;
            outcome.effects = PresenceEffect::PositionFirstFrame | PresenceEffect::ShowWindow |
                              PresenceEffect::RequestFrames;
            return outcome;
    }
    return outcome;
}

PresenceOutcome PresenceController::ShowNow(double now) {
    (void)now;
    PresenceOutcome outcome;
    if (axes_.state == PresenceState::Shown && axes_.motion == MotionKind::None) {
        // 已稳定呈现：只重绘
        outcome.effects = PresenceEffect::ApplyBounds;
        return outcome;
    }
    outcome.effects = PresenceEffect::ApplyBounds | PresenceEffect::ShowWindow |
                      PresenceEffect::RestoreEffectiveDpi;
    if (axes_.state == PresenceState::Entering || axes_.state == PresenceState::Leaving) {
        outcome.effects |= PresenceEffect::StopFrames;
    }
    ResetAxes();
    axes_.state = PresenceState::Shown;
    outcome.state_changed = true;
    return outcome;
}

PresenceOutcome PresenceController::Hide(const ExitSpec& exit, double now) {
    if (exit.immediate) {
        return HideNow(now);
    }
    if (axes_.state == PresenceState::Hidden || axes_.state == PresenceState::Leaving) {
        return {};
    }
    const float scale = exit.duration_scale > 0.0f ? exit.duration_scale : 1.0f;
    PresenceOutcome outcome;
    // 先固定本次退场方式：运动已结束时由调用方选择（RevealOut / SlideOut）
    const MotionKind motion = axes_.motion != MotionKind::None
                                  ? axes_.motion
                                  : (exit.motion_hint != MotionKind::None
                                         ? exit.motion_hint
                                         : MotionKind::Reveal);
    if (motion == MotionKind::Slide) {
        if (axes_.motion == MotionKind::None) {
            axes_.motion = MotionKind::Slide;
            slide_.hide_offset_px = exit.hide_offset_px != 0 ? exit.hide_offset_px
                                                             : slide_.hide_offset_px;
        } else if (exit.hide_offset_px != 0) {
            slide_.hide_offset_px = exit.hide_offset_px;
        }
        slide_.duration =
            PositiveOr(exit.duration_seconds, motion::timing::kSlideOutSeconds) * scale;
        slide_.from = axes_.slide_offset;
        slide_.started = now;
    } else {
        if (axes_.motion == MotionKind::None) {
            // 直接展示的窗口按缩放缓出：从完整尺寸收回。
            // 纯淡入呈现保持 scale_content=false，退场只淡出不收缩（旧 RevealOut 语义）。
            axes_.motion = MotionKind::Reveal;
            axes_.reveal_progress = 1.0f;
            reveal_.alpha = 1.0f;
        }
        reveal_.duration =
            PositiveOr(exit.duration_seconds, motion::timing::kRevealOutSeconds) * scale;
        reveal_.from = axes_.reveal_progress;
        reveal_.alpha_from = reveal_.alpha;
        reveal_.started = now;
    }
    axes_.state = PresenceState::Leaving;
    outcome.state_changed = true;
    outcome.effects = PresenceEffect::RequestFrames;
    return outcome;
}

PresenceOutcome PresenceController::HideNow(double now) {
    (void)now;
    if (axes_.state == PresenceState::Hidden) {
        return {};
    }
    PresenceOutcome outcome;
    outcome.effects = PresenceEffect::StopFrames | PresenceEffect::HideWindow |
                      PresenceEffect::ResetMouseTracking |
                      PresenceEffect::RestoreEffectiveDpi | PresenceEffect::NotifyHidden;
    outcome.state_changed = true;
    ResetAxes();
    return outcome;
}

PresenceOutcome PresenceController::HideSilent(double now) {
    (void)now;
    PresenceOutcome outcome;
    outcome.effects = PresenceEffect::StopFrames | PresenceEffect::HideWindow |
                      PresenceEffect::ResetMouseTracking |
                      PresenceEffect::RestoreEffectiveDpi;
    outcome.state_changed = axes_.state != PresenceState::Hidden;
    ResetAxes();
    return outcome;
}

PresenceOutcome PresenceController::QuitBegin(double now) {
    if (axes_.state == PresenceState::Hidden) {
        return {};
    }
    return Hide(ExitSpec{}, now);
}

PresenceOutcome PresenceController::Resume(double now) {
    (void)now;
    return {};
}

PresenceOutcome PresenceController::Suppress(float time_scale, double now) {
    if (axes_.state == PresenceState::Hidden || axes_.state == PresenceState::Leaving) {
        return {};
    }
    ExitSpec exit;
    exit.duration_scale = time_scale > 0.0f ? time_scale : 1.0f;
    return Hide(exit, now);
}

PresenceOutcome PresenceController::MarkShown(double now) {
    (void)now;
    PresenceOutcome outcome;
    if (axes_.state == PresenceState::Entering && axes_.motion == MotionKind::Slide) {
        // 滑动入场立即可交互：状态收敛为已呈现，滑动继续由 Step 推进
        axes_.state = PresenceState::Shown;
        outcome.state_changed = true;
    }
    return outcome;
}

PresenceOutcome PresenceController::HoldOffset(float target, double now) {
    (void)now;
    PresenceOutcome outcome;
    axes_.hold_offset = target;
    if (axes_.state != PresenceState::Hidden) {
        outcome.effects = PresenceEffect::RequestFrames;
    }
    return outcome;
}

PresenceOutcome PresenceController::HoldCompleted() {
    return {};
}

PresenceOutcome PresenceController::DpiChanged() {
    return {};
}

PresenceOutcome PresenceController::DisplayChanged() {
    return {};
}

PresenceOutcome PresenceController::Destroy() {
    PresenceOutcome outcome;
    outcome.effects = PresenceEffect::StopFrames | PresenceEffect::HideWindow |
                      PresenceEffect::ResetMouseTracking;
    outcome.state_changed = axes_.state != PresenceState::Hidden;
    ResetAxes();
    return outcome;
}

PresenceStep PresenceController::Step(double now) {
    PresenceStep result;
    switch (axes_.motion) {
        case MotionKind::None:
            return result;
        case MotionKind::Reveal: {
            if (axes_.state != PresenceState::Entering &&
                axes_.state != PresenceState::Leaving) {
                return result;
            }
            const float elapsed = static_cast<float>(now - reveal_.started);
            if (axes_.state == PresenceState::Entering) {
                const float unit =
                    motion::EaseOutCubic(motion::ElapsedUnit(elapsed, reveal_.duration));
                const float progress = reveal_.scale_content
                                           ? reveal_.from + (1.0f - reveal_.from) * unit
                                           : 1.0f;
                const float alpha =
                    reveal_.alpha_from +
                    (1.0f - reveal_.alpha_from) *
                        motion::ClampUnit(unit / motion::timing::kRevealFadeAt);
                result.changed = progress != axes_.reveal_progress || alpha != reveal_.alpha;
                axes_.reveal_progress = progress;
                reveal_.alpha = alpha;
                if (unit >= 1.0f) {
                    axes_.state = PresenceState::Shown;
                    axes_.motion = MotionKind::None;
                    axes_.reveal_progress = 1.0f;
                    reveal_.alpha = 1.0f;
                    reveal_.from = 1.0f;
                    reveal_.alpha_from = 1.0f;
                    reveal_.origin = 1.0f;
                    result.reveal_completed = true;
                    result.changed = true;
                } else {
                    result.animating = true;
                }
                return result;
            }
            const float unit =
                motion::EaseInCubic(motion::ElapsedUnit(elapsed, reveal_.duration));
            const float progress =
                reveal_.scale_content ? reveal_.from * (1.0f - unit) : 1.0f;
            const float alpha = motion::RevealAlpha(reveal_.alpha_from, unit);
            result.changed = progress != axes_.reveal_progress || alpha != reveal_.alpha;
            axes_.reveal_progress = progress;
            reveal_.alpha = alpha;
            if (unit >= 1.0f) {
                result.reveal_completed = true;
                result.changed = true;
                result.effects = PresenceEffect::StopFrames | PresenceEffect::HideWindow |
                                 PresenceEffect::ResetMouseTracking |
                                 PresenceEffect::RestoreEffectiveDpi |
                                 PresenceEffect::NotifyHidden;
                ResetAxes();
            } else {
                result.animating = true;
            }
            return result;
        }
        case MotionKind::Slide: {
            if (axes_.state == PresenceState::Entering ||
                axes_.state == PresenceState::Shown) {
                // MarkShown 后 state 为 Shown，但滑动仍在推进，完成时只收敛运动
                const float unit = motion::EaseOutCubic(
                    motion::ElapsedUnit(static_cast<float>(now - slide_.started),
                                        slide_.duration));
                const float offset = slide_.from * (1.0f - unit);
                result.changed = offset != axes_.slide_offset;
                axes_.slide_offset = offset;
                if (unit >= 1.0f) {
                    axes_.slide_offset = 0.0f;
                    const bool entering = axes_.state == PresenceState::Entering;
                    if (entering) {
                        axes_.state = PresenceState::Shown;
                        result.slide_completed = true;
                        result.changed = true;
                    }
                    axes_.motion = MotionKind::None;
                    slide_.from = 0.0f;
                } else {
                    result.animating = true;
                }
                return result;
            }
            if (axes_.state == PresenceState::Leaving) {
                const float unit = motion::SmoothStepUnit(
                    motion::ElapsedUnit(static_cast<float>(now - slide_.started),
                                        slide_.duration));
                const float offset = slide_.from + (1.0f - slide_.from) * unit;
                result.changed = offset != axes_.slide_offset;
                axes_.slide_offset = offset;
                if (unit >= 1.0f) {
                    result.slide_completed = true;
                    result.changed = true;
                    result.effects = PresenceEffect::StopFrames | PresenceEffect::HideWindow |
                                     PresenceEffect::ResetMouseTracking |
                                     PresenceEffect::RestoreEffectiveDpi |
                                     PresenceEffect::NotifyHidden;
                    ResetAxes();
                } else {
                    result.animating = true;
                }
                return result;
            }
            return result;
        }
    }
    return result;
}

}  // namespace gw
