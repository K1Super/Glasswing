#pragma once

// 复制与截图紧凑提示的纯逻辑：文案、时间线采样、手势节拍与到达裁决。
// 头文件内联实现，不依赖窗口、定时器或平台句柄，便于直接单测。
#include "base/i18n/strings.h"
#include "platform/capture/capture_notice.h"
#include "ui/core/motion/motion_roles.h"
#include "ui/island/island_layout.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace gw {

enum class SignalPhase { Idle, Waking, Entering, Holding, Exiting };
enum class SignalPresence { Hidden, Appearing, Shown, Leaving };

struct SignalText {
    std::wstring title;
    std::wstring detail;
};

// 文案只保留动作本身：复制统一「已复制」，截图统一「已截图」
inline SignalText FormatSignal(const CaptureNotice& notice) {
    SignalText text;
    switch (notice.kind) {
        case CaptureKind::Text:
        case CaptureKind::Image:
            text.title = i18n::Text(i18n::StringId::Copied);
            break;
        case CaptureKind::Files:
            if (notice.count <= 0) {
                return {};
            }
            text.title = i18n::Text(i18n::StringId::Copied);
            break;
        case CaptureKind::Screenshot:
            text.title = i18n::Text(i18n::StringId::ScreenshotTaken);
            break;
    }
    return text;
}

// 时长统一引用动效令牌表；kSignalWakeRevealAt 是呈现进度比例，不是时长
inline constexpr float kSignalWakeDockSeconds = motion::duration::kSignalWakeDockSeconds;
inline constexpr float kSignalWakeRevealAt = 0.25f;
inline constexpr float kSignalEnterSeconds = motion::duration::kSignalEnterSeconds;
inline constexpr float kSignalHoldSeconds = motion::dwell::kSignalHoldSeconds;
inline constexpr float kSignalExitSeconds = motion::duration::kSignalExitSeconds;
inline constexpr float kSignalResidentOutSeconds = motion::duration::kSignalResidentOutSeconds;
inline constexpr float kSignalSwapOutSeconds = motion::duration::kSignalSwapOutSeconds;
inline constexpr float kSignalRepeatGapSeconds = motion::dwell::kSignalRepeatGapSeconds;
inline constexpr float kSignalPendingMaxSeconds = motion::dwell::kSignalPendingMaxSeconds;
inline constexpr float kSignalHandoffOutSeconds = motion::duration::kSignalHandoffOutSeconds;
inline constexpr float kSignalHandoffResidentDelay =
    motion::duration::kSignalHandoffResidentDelay;
inline constexpr float kSignalHandoffResidentDuration =
    motion::duration::kSignalHandoffResidentDuration;

inline float SignalSmoothStepUnit(float unit) {
    const float clamped = std::clamp(unit, 0.0f, 1.0f);
    return clamped * clamped * (3.0f - 2.0f * clamped);
}

struct SignalGestureSpec {
    float title_start{0.08f};
    float title_end{0.22f};
    float detail_start{0.14f};
    float detail_end{0.26f};
    float resident_out{0.08f};
    inline float settle() const {
        return std::max({kSignalEnterSeconds, title_end, detail_end});
    }
};

inline SignalGestureSpec SignalGestureFor(CaptureKind kind) {
    SignalGestureSpec spec;
    if (kind == CaptureKind::Screenshot) {
        spec.title_start = 0.08f;
        spec.title_end = 0.22f;
        spec.detail_start = 0.30f;
        spec.detail_end = 0.44f;
        spec.resident_out = 0.08f;
    } else {
        spec.title_start = 0.08f;
        spec.title_end = 0.22f;
        spec.detail_start = 0.14f;
        spec.detail_end = 0.26f;
        spec.resident_out = 0.08f;
    }
    return spec;
}

struct SignalFrame {
    float resident_alpha{0.0f};
    float prev_title_alpha{0.0f};
    float prev_detail_alpha{0.0f};
    float prev_title_shift{0.0f};
    float prev_detail_shift{0.0f};
    float title_alpha{1.0f};
    float detail_alpha{1.0f};
    float title_shift{0.0f};
    float detail_shift{0.0f};
};

struct SignalActiveInput {
    float enter_elapsed{0.0f};
    float resident_from_alpha{1.0f};
    float text_elapsed{0.0f};
    float prev_title_alpha{0.0f};
    float prev_detail_alpha{0.0f};
    float prev_title_shift{0.0f};
    float prev_detail_shift{0.0f};
    CaptureKind kind{CaptureKind::Text};
    bool animate{true};
};

inline SignalFrame SampleSignalActive(const SignalActiveInput& in) {
    SignalFrame frame;
    if (!in.animate) {
        return frame;
    }
    const SignalGestureSpec spec = SignalGestureFor(in.kind);
    const float resident_out =
        SignalSmoothStepUnit(std::min(1.0f, in.enter_elapsed / kSignalResidentOutSeconds));
    frame.resident_alpha = in.resident_from_alpha * (1.0f - resident_out);
    const float out = SignalSmoothStepUnit(std::min(1.0f, in.text_elapsed / kSignalSwapOutSeconds));
    frame.prev_title_alpha = in.prev_title_alpha * (1.0f - out);
    frame.prev_detail_alpha = in.prev_detail_alpha * (1.0f - out);
    frame.prev_title_shift = in.prev_title_shift + (-3.0f - in.prev_title_shift) * out;
    frame.prev_detail_shift = in.prev_detail_shift + (-3.0f - in.prev_detail_shift) * out;
    const float title_span = std::max(0.0001f, spec.title_end - spec.title_start);
    const float title_progress = SignalSmoothStepUnit(
        std::clamp((in.text_elapsed - spec.title_start) / title_span, 0.0f, 1.0f));
    frame.title_alpha = title_progress;
    frame.title_shift = (1.0f - title_progress) * 5.0f;
    const float detail_span = std::max(0.0001f, spec.detail_end - spec.detail_start);
    const float detail_progress = SignalSmoothStepUnit(
        std::clamp((in.text_elapsed - spec.detail_start) / detail_span, 0.0f, 1.0f));
    frame.detail_alpha = detail_progress;
    frame.detail_shift = (1.0f - detail_progress) * 4.0f;
    return frame;
}

// 退场起点：保留当前主副文亮度，清掉上一组文案通道；
// 退场只能从当前相位接续，起点为零会让文案瞬间消失。
inline SignalFrame SignalExitStartFrame(const SignalFrame& current) {
    SignalFrame frame = current;
    frame.prev_title_alpha = 0.0f;
    frame.prev_detail_alpha = 0.0f;
    frame.prev_title_shift = 0.0f;
    frame.prev_detail_shift = 0.0f;
    return frame;
}

inline SignalFrame SampleSignalExit(float elapsed, const SignalFrame& start, bool animate) {
    if (!animate) {
        SignalFrame frame;
        frame.resident_alpha = 1.0f;
        frame.title_alpha = 0.0f;
        frame.detail_alpha = 0.0f;
        return frame;
    }
    SignalFrame frame;
    const float u = elapsed / kSignalExitSeconds;
    frame.title_alpha =
        start.title_alpha * (1.0f - SignalSmoothStepUnit(std::min(1.0f, u / 0.42f)));
    frame.detail_alpha =
        start.detail_alpha * (1.0f - SignalSmoothStepUnit(std::min(1.0f, u / 0.36f)));
    const float resident_in = std::clamp((u - 0.45f) / 0.55f, 0.0f, 1.0f);
    frame.resident_alpha =
        start.resident_alpha + (1.0f - start.resident_alpha) * SignalSmoothStepUnit(resident_in);
    frame.prev_title_alpha = 0.0f;
    frame.prev_detail_alpha = 0.0f;
    frame.prev_title_shift = 0.0f;
    frame.prev_detail_shift = 0.0f;
    frame.title_shift = 0.0f;
    frame.detail_shift = 0.0f;
    return frame;
}

inline float SignalSettleSeconds(CaptureKind kind) {
    return SignalGestureFor(kind).settle();
}

inline bool SignalActiveSettled(float enter_elapsed,
                                float text_elapsed,
                                CaptureKind kind) {
    return enter_elapsed >= kSignalEnterSeconds &&
           text_elapsed >= SignalGestureFor(kind).detail_end;
}

inline float SignalEnterTotalSeconds(float text_start_offset, CaptureKind kind) {
    return std::max(kSignalEnterSeconds,
                    text_start_offset + SignalGestureFor(kind).detail_end);
}

inline float SignalHandoffOverlayAlpha(float elapsed) {
    return 1.0f - SignalSmoothStepUnit(elapsed / kSignalHandoffOutSeconds);
}

inline float SignalHandoffResidentAlpha(float elapsed, float start_resident_alpha) {
    const float fade = SignalSmoothStepUnit(
        (elapsed - kSignalHandoffResidentDelay) / kSignalHandoffResidentDuration);
    return std::max(start_resident_alpha, fade);
}

inline float PeekFormProgress(float current_width, float base_width, float peek_width) {
    const float span = peek_width - base_width;
    if (!(span > 0.0f)) {
        return current_width >= peek_width ? 1.0f : 0.0f;
    }
    return std::clamp((current_width - base_width) / span, 0.0f, 1.0f);
}

// 约定传入正的暂停时长，返回扣除后的补偿起点
inline float CompensateMarqueeStart(double started, double paused_seconds) {
    return static_cast<float>(started - paused_seconds);
}

struct SignalSnapshot {
    float layout_width{0.0f};
    float resident_alpha{0.0f};
    float prev_title_alpha{0.0f};
    float prev_detail_alpha{0.0f};
    float prev_title_shift{0.0f};
    float prev_detail_shift{0.0f};
    float title_alpha{0.0f};
    float detail_alpha{0.0f};
    float title_shift{0.0f};
    float detail_shift{0.0f};
    SignalText prev_text{};
    SignalText text{};
};

struct SignalArrivalInput {
    bool visible{false};
    SignalPresence presence{SignalPresence::Hidden};
    bool quitting{false};
    bool immersive_suppressed{false};
    IslandState state{IslandState::Compact};
    bool morphing{false};
    bool entrance_active{false};
    bool drag_out_active{false};
    bool drop_active{false};
    bool hidden_dock{false};
    SignalPhase phase{SignalPhase::Idle};
    bool same_text{false};
    float seconds_since_gesture{0.0f};
    bool failure_toast_active{false};
};

enum class SignalAction {
    Drop,
    Defer,
    DropInDrop,
    HeaderGestureOnly,
    HeaderToast,
    ResumeFromExit,
    MergeExtend,
    MergeSwap,
    Wake,
    Start,
};

struct SignalArrival {
    SignalAction action{SignalAction::Drop};
    bool light_pulse{false};
};

inline SignalArrival DecideSignalArrival(const SignalArrivalInput& input) {
    SignalArrival result;
    if (!input.visible || input.quitting || input.immersive_suppressed ||
        input.presence == SignalPresence::Hidden ||
        input.presence == SignalPresence::Leaving) {
        result.action = SignalAction::Drop;
        return result;
    }
    if (input.drag_out_active) {
        result.action = SignalAction::Defer;
        return result;
    }
    if (input.state == IslandState::Expanded) {
        if (input.drop_active) {
            result.action = SignalAction::DropInDrop;
        } else if (input.failure_toast_active) {
            result.action = SignalAction::HeaderGestureOnly;
        } else {
            result.action = SignalAction::HeaderToast;
        }
        return result;
    }
    if (input.failure_toast_active) {
        // 胶囊态失败提示优先：成功提示延后排队，超过新鲜度后自然丢弃，
        // 不以成功信号覆盖尚未读完的失败文案
        result.action = SignalAction::Defer;
        return result;
    }
    if (input.phase == SignalPhase::Exiting) {
        result.action = SignalAction::ResumeFromExit;
        return result;
    }
    if (input.state == IslandState::Peek || input.morphing || input.entrance_active ||
        input.presence == SignalPresence::Appearing) {
        result.action = SignalAction::Defer;
        return result;
    }
    if (input.phase != SignalPhase::Idle) {
        if (input.same_text) {
            result.action = SignalAction::MergeExtend;
            result.light_pulse = input.seconds_since_gesture >= kSignalRepeatGapSeconds;
        } else {
            result.action = SignalAction::MergeSwap;
        }
        return result;
    }
    if (input.hidden_dock) {
        result.action = SignalAction::Wake;
        return result;
    }
    result.action = SignalAction::Start;
    return result;
}

inline bool PendingSignalFresh(double now, double received, float max_age_seconds) {
    const double elapsed = now - received;
    return elapsed >= 0.0 && elapsed <= static_cast<double>(max_age_seconds);
}

struct SignalPendingSlot {
    bool has{false};
    CaptureNotice notice{};
    double received{0.0};

    inline void Offer(const CaptureNotice& value, double now) {
        has = true;
        notice = value;
        received = now;
    }

    inline bool Take(double now, float max_age_seconds, CaptureNotice* out) {
        if (!has) {
            return false;
        }
        const CaptureNotice value = notice;
        const bool fresh = PendingSignalFresh(now, received, max_age_seconds);
        Clear();
        if (!fresh) {
            return false;
        }
        if (out != nullptr) {
            *out = value;
        }
        return true;
    }

    inline void Clear() {
        has = false;
        notice = CaptureNotice{};
        received = 0.0;
    }
};

// 提示退场后的快速回隐：因提示被唤出、用户未交互、指针不在岛内且仍处于胶囊态才收回。
// 媒体播放期属于常驻展示，回隐必须让位，否则每次提示退场都会把壳体收起，
// 与播放期常驻形成"收起↔唤出"的来回拉扯。
inline bool ShouldQuickRetract(bool woke_for_signal,
                               bool interacted,
                               bool cursor_inside,
                               bool state_is_compact,
                               bool media_resident) {
    return woke_for_signal && !interacted && !cursor_inside && state_is_compact &&
           !media_resident;
}

}  // namespace gw
