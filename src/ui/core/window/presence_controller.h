#pragma once

#include "ui/core/motion/motion.h"

#include <windows.h>

#include <variant>

namespace gw {

// 呈现三轴：状态、运动类型与进度互相正交，禁止用多个布尔表达同一边沿。
// 契约见 docs/presence-controller-contract.md（T2.0 冻结，阶段 2 实现）。
enum class PresenceState { Hidden, Entering, Shown, Leaving };
enum class MotionKind { None, Reveal, Slide };

struct PresenceAxes {
    PresenceState state{PresenceState::Hidden};
    MotionKind motion{MotionKind::None};
    // 仅 Reveal 使用：1 为完整形态，起点由 RevealSpec::start_scale 决定
    float reveal_progress{1.0f};
    // 仅 Slide 使用：1 为完全隐藏位置，0 为既定位置
    float slide_offset{0.0f};
    // 自动收起等长期位移：不改变 presence，也不参与交互资格
    float hold_offset{0.0f};
};

struct RevealSpec {
    POINT anchor{};
    float start_scale{motion::timing::kRevealStartScale};
    // false 为纯淡入：几何全程完整尺寸，避免逐帧缩放导致内容重栅格化
    bool scale_content{true};
    float duration_seconds{motion::timing::kRevealInSeconds};
};

struct SlideSpec {
    int hide_offset_px{0};
    float duration_seconds{motion::timing::kSlideInSeconds};
};

struct ShowRequest {
    std::variant<RevealSpec, SlideSpec> motion;
    bool immediate{false};
};

struct ExitSpec {
    // 同时压缩 Reveal 与 Slide 的本次时长，用于沉浸抑制快速收回
    float duration_scale{1.0f};
    // 非正值按运动类型取默认时长
    float duration_seconds{0.0f};
    int hide_offset_px{0};
    bool immediate{false};
    // 当前没有运动时的退场方式：旧 RevealOut/SlideOut 由调用方选择，不能靠推断
    MotionKind motion_hint{MotionKind::Reveal};
};

// 事件构造辅助：调用方只描述呈现意图，时长默认值集中在 motion::timing。
inline ShowRequest MakeRevealRequest(POINT anchor,
                                     float start_scale,
                                     bool scale_content,
                                     float duration_seconds) {
    RevealSpec spec;
    spec.anchor = anchor;
    spec.start_scale = start_scale;
    spec.scale_content = scale_content;
    spec.duration_seconds = duration_seconds;
    ShowRequest request;
    request.motion = spec;
    return request;
}

inline ShowRequest MakeSlideRequest(int hide_offset_px, float duration_seconds) {
    SlideSpec spec;
    spec.hide_offset_px = hide_offset_px;
    spec.duration_seconds = duration_seconds;
    ShowRequest request;
    request.motion = spec;
    return request;
}

inline ExitSpec MakeExitRequest(MotionKind motion,
                                float duration_seconds = 0.0f,
                                int hide_offset_px = 0,
                                bool immediate = false) {
    ExitSpec exit;
    exit.motion_hint = motion;
    exit.duration_seconds = duration_seconds;
    exit.hide_offset_px = hide_offset_px;
    exit.immediate = immediate;
    return exit;
}

enum class PresenceEffect : unsigned {
    None = 0,
    PositionFirstFrame = 1u << 0,
    ShowWindow = 1u << 1,
    HideWindow = 1u << 2,
    RequestFrames = 1u << 3,
    StopFrames = 1u << 4,
    ApplyBounds = 1u << 5,
    ResetMouseTracking = 1u << 6,
    RestoreEffectiveDpi = 1u << 7,
    NotifyHidden = 1u << 8,
};

constexpr PresenceEffect operator|(PresenceEffect first, PresenceEffect second) {
    return static_cast<PresenceEffect>(static_cast<unsigned>(first) |
                                       static_cast<unsigned>(second));
}

constexpr PresenceEffect& operator|=(PresenceEffect& first, PresenceEffect second) {
    first = first | second;
    return first;
}

constexpr bool HasEffect(PresenceEffect set, PresenceEffect effect) {
    return (static_cast<unsigned>(set) & static_cast<unsigned>(effect)) != 0;
}

struct PresenceOutcome {
    PresenceEffect effects{PresenceEffect::None};
    bool state_changed{false};
};

struct PresenceStep {
    bool animating{false};
    bool reveal_completed{false};
    bool slide_completed{false};
    bool changed{false};
    PresenceEffect effects{PresenceEffect::None};
};

// 纯呈现状态机：不持 HWND、不调系统 API、不换算几何。
// 宿主把事件翻译为调用，并按返回的副作用执行窗口动作；所有事件显式传入时间。
class PresenceController {
public:
    PresenceController() = default;

    PresenceOutcome Show(const ShowRequest& request, double now);
    PresenceOutcome ShowNow(double now);
    PresenceOutcome Hide(const ExitSpec& exit, double now);
    PresenceOutcome HideNow(double now);
    // 旧 Hide()：隐藏但不结算宿主资源（不发射 NotifyHidden）
    PresenceOutcome HideSilent(double now);
    PresenceOutcome QuitBegin(double now);
    PresenceOutcome Resume(double now);
    PresenceOutcome Suppress(float time_scale, double now);
    // 旧 MarkShown()：Slide 入场的即刻可交互边沿，保留滑动继续推进
    PresenceOutcome MarkShown(double now);
    PresenceOutcome HoldOffset(float target, double now);
    PresenceOutcome HoldCompleted();
    PresenceOutcome DpiChanged();
    PresenceOutcome DisplayChanged();
    PresenceOutcome Destroy();

    // 帧推进：唯一推进入口；完成边沿只在这里发射
    PresenceStep Step(double now);

    const PresenceAxes& axes() const { return axes_; }
    PresenceState state() const { return axes_.state; }
    MotionKind motion() const { return axes_.motion; }

    bool reveal_animating() const {
        return axes_.motion == MotionKind::Reveal &&
               (axes_.state == PresenceState::Entering || axes_.state == PresenceState::Leaving);
    }
    bool slide_animating() const { return axes_.motion == MotionKind::Slide; }
    bool any_animation() const { return reveal_animating() || slide_animating(); }
    // 可交互资格：Slide 入场即刻可交互，Reveal 入场完成才可交互
    bool interactive() const {
        return axes_.state == PresenceState::Shown ||
               (axes_.state == PresenceState::Entering && axes_.motion == MotionKind::Slide);
    }
    bool presented() const {
        return axes_.state == PresenceState::Entering || axes_.state == PresenceState::Shown;
    }
    bool leaving() const { return axes_.state == PresenceState::Leaving; }

    float reveal_progress() const { return axes_.reveal_progress; }
    float reveal_alpha() const { return reveal_.alpha; }
    bool reveal_scale_content() const { return reveal_.scale_content; }
    POINT reveal_anchor() const { return reveal_.anchor; }
    float reveal_duration() const { return reveal_.duration; }
    float slide_offset() const { return axes_.slide_offset; }
    int slide_hide_offset() const { return slide_.hide_offset_px; }
    float slide_duration() const { return slide_.duration; }
    float hold_offset() const { return axes_.hold_offset; }

    // 归一化完成度：Reveal 按起点比例换算，Slide 直接取位移余量
    float normalized_progress() const;

private:
    struct RevealState {
        POINT anchor{};
        float start_scale{motion::timing::kRevealStartScale};
        bool scale_content{true};
        float duration{motion::timing::kRevealInSeconds};
        float from{1.0f};
        // 本次入场整体起点：用于运动切换时的完成度换算，不随重复 Show 重设
        float origin{1.0f};
        float alpha{1.0f};
        float alpha_from{1.0f};
        double started{0.0};
    };
    struct SlideState {
        int hide_offset_px{0};
        float duration{motion::timing::kSlideInSeconds};
        float from{0.0f};
        double started{0.0};
    };

    PresenceOutcome BeginReveal(const RevealSpec& spec, double now);
    PresenceOutcome BeginSlide(const SlideSpec& spec, double now);
    void ResetAxes();

    PresenceAxes axes_;
    RevealState reveal_;
    SlideState slide_;
};

}  // namespace gw
