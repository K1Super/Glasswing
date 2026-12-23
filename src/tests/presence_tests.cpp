// 呈现状态机转换表测试：逐行覆盖 D3.3 全函数表与 7.1-1 登记行为。
// 纯函数驱动，不创建窗口；时间轴由用例显式给出。
#include "ui/core/window/presence_controller.h"

#include <cmath>
#include <iostream>

using namespace gw;

struct PresenceTestSummary {
    int checks{0};
    int failures{0};
};

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

void CheckNear(float actual, float expected, float tolerance, const char* message) {
    Check(std::abs(actual - expected) <= tolerance, message);
}

ShowRequest RevealRequest(POINT anchor, float start_scale, bool scale, float duration) {
    RevealSpec spec;
    spec.anchor = anchor;
    spec.start_scale = start_scale;
    spec.scale_content = scale;
    spec.duration_seconds = duration;
    ShowRequest request;
    request.motion = spec;
    return request;
}

ShowRequest SlideRequest(int hide_offset_px, float duration) {
    SlideSpec spec;
    spec.hide_offset_px = hide_offset_px;
    spec.duration_seconds = duration;
    ShowRequest request;
    request.motion = spec;
    return request;
}

void TestRevealEntrance() {
    PresenceController controller;
    const ShowRequest request = RevealRequest(POINT{40, 60}, 0.5f, true, 0.2f);
    const PresenceOutcome outcome = controller.Show(request, 0.0);
    Check(controller.state() == PresenceState::Entering, "Reveal 入场进入 Entering");
    Check(controller.motion() == MotionKind::Reveal, "Reveal 入场运动为 Reveal");
    CheckNear(controller.reveal_progress(), 0.5f, 1e-6f, "Reveal 入场从起始缩放开始");
    CheckNear(controller.reveal_alpha(), 0.0f, 1e-6f, "Reveal 入场不透明度从零开始");
    Check(HasEffect(outcome.effects, PresenceEffect::PositionFirstFrame),
          "Reveal 入场先定位首帧");
    Check(HasEffect(outcome.effects, PresenceEffect::ShowWindow), "Reveal 入场显示窗口");
    Check(HasEffect(outcome.effects, PresenceEffect::RequestFrames), "Reveal 入场请求帧");
    Check(!controller.interactive(), "Reveal 入场途中不可交互");
    Check(controller.presented(), "Reveal 入场途中逻辑可见");

    const PresenceStep mid = controller.Step(0.1);
    Check(mid.animating, "Reveal 入场中帧继续");
    const float unit = motion::EaseOutCubic(0.5f);
    CheckNear(controller.reveal_progress(), 0.5f + 0.5f * unit, 1e-4f,
              "Reveal 入场进度按 EaseOutCubic 推进");
    CheckNear(controller.reveal_alpha(), motion::ClampUnit(unit / motion::timing::kRevealFadeAt),
              1e-4f, "Reveal 入场不透明度先于缩放到 1");

    const PresenceStep done = controller.Step(0.2);
    Check(done.reveal_completed, "Reveal 入场完成发射 RevealCompleted");
    Check(controller.state() == PresenceState::Shown, "Reveal 完成后进入 Shown");
    Check(controller.motion() == MotionKind::None, "Reveal 完成后运动归零");
    CheckNear(controller.reveal_progress(), 1.0f, 1e-6f, "Reveal 完成后进度为完整形态");
    Check(controller.interactive(), "Reveal 完成后可交互");
}

void TestRevealFadeEntrance() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{10, 20}, 1.0f, false, 0.2f), 0.0);
    CheckNear(controller.reveal_progress(), 1.0f, 1e-6f, "纯淡入全程完整尺寸");
    controller.Step(0.1);
    CheckNear(controller.reveal_progress(), 1.0f, 1e-6f, "纯淡入中途几何不变");
    Check(controller.reveal_alpha() > 0.0f && controller.reveal_alpha() <= 1.0f,
          "纯淡入只改变不透明度");
    controller.Step(0.2);
    Check(controller.state() == PresenceState::Shown, "纯淡入完成进入 Shown");
}

void TestSlideEntranceAndMarkShown() {
    PresenceController controller;
    const PresenceOutcome outcome = controller.Show(SlideRequest(80, 0.2f), 0.0);
    Check(controller.state() == PresenceState::Entering, "Slide 入场进入 Entering");
    Check(controller.motion() == MotionKind::Slide, "Slide 入场运动为 Slide");
    CheckNear(controller.slide_offset(), 1.0f, 1e-6f, "Slide 从完全隐藏位置开始");
    Check(HasEffect(outcome.effects, PresenceEffect::ShowWindow), "Slide 入场显示窗口");
    Check(HasEffect(outcome.effects, PresenceEffect::RequestFrames), "Slide 入场请求帧");
    Check(controller.interactive(), "Slide 入场立即可交互");

    const PresenceOutcome marked = controller.MarkShown(0.0);
    Check(marked.state_changed, "MarkShown 改变状态");
    Check(controller.state() == PresenceState::Shown, "MarkShown 后为 Shown");
    Check(controller.motion() == MotionKind::Slide, "MarkShown 保留滑动继续推进");

    controller.Step(0.1);
    Check(controller.slide_offset() > 0.0f && controller.slide_offset() < 0.4f,
          "滑动中途从当前位置推进");
    const PresenceStep done = controller.Step(0.2);
    Check(!done.slide_completed, "MarkShown 后完成不再发射 SlideCompleted");
    Check(controller.motion() == MotionKind::None, "滑动完成后运动归零");
    CheckNear(controller.slide_offset(), 0.0f, 1e-6f, "滑动完成收敛到既定位置");
}

void TestEnteringRepeatShow() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.4f), 0.0);
    controller.Step(0.2);
    const float progress = controller.reveal_progress();
    const float alpha = controller.reveal_alpha();
    const PresenceOutcome repeat =
        controller.Show(RevealRequest(POINT{12, 12}, 0.4f, true, 0.4f), 0.2);
    CheckNear(controller.reveal_progress(), progress, 1e-6f,
              "7.1-1：Entering 内重复 Show 不重置进度");
    CheckNear(controller.reveal_alpha(), alpha, 1e-6f,
              "7.1-1：Entering 内重复 Show 不重置不透明度");
    Check(controller.state() == PresenceState::Entering, "重复 Show 保持 Entering");
    Check(HasEffect(repeat.effects, PresenceEffect::PositionFirstFrame),
          "重复 Show 只跟随新锚点");
    Check(controller.reveal_anchor().x == 12 && controller.reveal_anchor().y == 12,
          "重复 Show 更新锚点");
    // 时长重算不应造成位置跳变：同一时刻进度保持连续
    const PresenceStep step = controller.Step(0.2);
    CheckNear(controller.reveal_progress(), progress, 1e-5f, "时长更新后进度连续");
    Check(step.changed || step.animating, "重复 Show 后帧继续推进");
}

void TestMotionSwitch() {
    PresenceController reveal_then_slide;
    reveal_then_slide.Show(RevealRequest(POINT{0, 0}, 0.5f, true, 0.2f), 0.0);
    reveal_then_slide.Step(0.1);
    const float p = 1.0f - reveal_then_slide.normalized_progress();
    const PresenceOutcome switched = reveal_then_slide.Show(SlideRequest(90, 0.2f), 0.1);
    Check(reveal_then_slide.motion() == MotionKind::Slide, "Entering 内切换为 Slide");
    CheckNear(reveal_then_slide.slide_offset(), p, 1e-4f, "切换运动按完成度映射位移");
    Check(HasEffect(switched.effects, PresenceEffect::RequestFrames), "切换运动后继续推进");

    PresenceController slide_then_reveal;
    slide_then_reveal.Show(SlideRequest(90, 0.2f), 0.0);
    slide_then_reveal.Step(0.1);
    const float slide_progress = slide_then_reveal.normalized_progress();
    slide_then_reveal.Show(RevealRequest(POINT{0, 0}, 0.5f, true, 0.2f), 0.1);
    Check(slide_then_reveal.motion() == MotionKind::Reveal, "Entering 内切换为 Reveal");
    CheckNear(slide_then_reveal.reveal_progress(), 0.5f + 0.5f * slide_progress, 1e-4f,
              "切回 Reveal 按完成度映射进度");
}

void TestShownTransitions() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.1f), 0.0);
    controller.Step(0.1);
    Check(controller.state() == PresenceState::Shown, "准备 Shown 状态");

    const PresenceOutcome follow = controller.Show(RevealRequest(POINT{5, 5}, 0.4f, true, 0.1f), 1.0);
    Check(HasEffect(follow.effects, PresenceEffect::ApplyBounds), "Shown 内 Show 只跟随锚点/尺寸");
    Check(!HasEffect(follow.effects, PresenceEffect::RequestFrames), "Shown 内 Show 不重播入场");

    const PresenceOutcome resume = controller.Resume(1.0);
    Check(resume.effects == PresenceEffect::None, "Shown 内 Resume 忽略");

    const PresenceOutcome hide = controller.Hide(ExitSpec{}, 1.0);
    Check(controller.state() == PresenceState::Leaving, "Shown 退场进入 Leaving");
    Check(HasEffect(hide.effects, PresenceEffect::RequestFrames), "退场请求帧");
    const PresenceOutcome hide_again = controller.Hide(ExitSpec{}, 1.1);
    Check(hide_again.effects == PresenceEffect::None && !hide_again.state_changed,
          "Leaving 内重复 Hide 幂等");
    const PresenceOutcome quit = controller.QuitBegin(1.2);
    Check(quit.effects == PresenceEffect::None, "Leaving 内 QuitBegin 不改写状态");
    Check(controller.state() == PresenceState::Leaving, "QuitBegin 后仍为 Leaving");
}

void TestRevealExitCompletion() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.1f), 0.0);
    controller.Step(0.1);
    controller.Hide(ExitSpec{}, 1.0);
    const PresenceStep mid = controller.Step(1.05);
    Check(mid.animating, "退场中帧继续");
    Check(controller.leaving(), "退场期标记 leaving");
    Check(!controller.interactive(), "退场期不可交互");
    const PresenceStep done = controller.Step(1.2);
    Check(done.reveal_completed, "退场完成发射 RevealCompleted");
    Check(controller.state() == PresenceState::Hidden, "退场完成回到 Hidden");
    Check(HasEffect(done.effects, PresenceEffect::HideWindow), "退场完成隐藏窗口");
    Check(HasEffect(done.effects, PresenceEffect::NotifyHidden), "退场完成通知宿主");
    Check(HasEffect(done.effects, PresenceEffect::StopFrames), "退场完成停帧");
    CheckNear(controller.reveal_progress(), 1.0f, 1e-6f, "Hidden 后进度复位");
    Check(controller.motion() == MotionKind::None, "Hidden 后运动归零");
}

void TestSlideExitCompletion() {
    PresenceController controller;
    controller.Show(SlideRequest(80, 0.05f), 0.0);
    controller.MarkShown(0.0);
    controller.Step(0.05);
    const PresenceOutcome hide = controller.Hide(ExitSpec{1.0f, 0.0f, 80, false, MotionKind::Slide}, 1.0);
    Check(controller.motion() == MotionKind::Slide, "运动结束后 SlideOut 仍按滑动退场");
    Check(HasEffect(hide.effects, PresenceEffect::RequestFrames), "滑动退场请求帧");
    controller.Step(1.1);
    Check(controller.slide_offset() > 0.0f, "滑动退场产生位移");
    const PresenceStep done = controller.Step(1.2);
    Check(done.slide_completed, "滑动退场完成发射 SlideCompleted");
    Check(controller.state() == PresenceState::Hidden, "滑动退场完成回到 Hidden");
    Check(HasEffect(done.effects, PresenceEffect::NotifyHidden), "滑动退场完成通知宿主");
}

void TestShowNowAndHideNow() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.4f), 0.0);
    controller.Step(0.1);
    const PresenceOutcome now = controller.ShowNow(0.2);
    Check(controller.state() == PresenceState::Shown, "ShowNow 立即收敛到 Shown");
    Check(controller.motion() == MotionKind::None, "ShowNow 结束运动");
    Check(HasEffect(now.effects, PresenceEffect::StopFrames), "入场途中 ShowNow 停帧");
    Check(HasEffect(now.effects, PresenceEffect::ApplyBounds), "ShowNow 重绘完整形态");

    const PresenceOutcome hidden = controller.HideNow(0.3);
    Check(controller.state() == PresenceState::Hidden, "HideNow 立即隐藏");
    Check(HasEffect(hidden.effects, PresenceEffect::NotifyHidden), "HideNow 通知隐藏");
    Check(HasEffect(hidden.effects, PresenceEffect::HideWindow), "HideNow 隐藏窗口");
    const PresenceOutcome again = controller.HideNow(0.4);
    Check(again.effects == PresenceEffect::None, "Hidden 内 HideNow 幂等");
    const PresenceOutcome hide_hidden = controller.Hide(ExitSpec{}, 0.5);
    Check(hide_hidden.effects == PresenceEffect::None, "Hidden 内 Hide 幂等");
}

void TestLeavingReopen() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.5f, true, 0.2f), 0.0);
    controller.Step(0.2);
    controller.Hide(ExitSpec{}, 1.0);
    controller.Step(1.05);
    const float progress = controller.reveal_progress();
    const float alpha = controller.reveal_alpha();
    const PresenceOutcome reopen =
        controller.Show(RevealRequest(POINT{0, 0}, 0.5f, true, 0.2f), 1.05);
    Check(controller.state() == PresenceState::Entering, "退场途中 Show 回到 Entering");
    CheckNear(controller.reveal_progress(), progress, 1e-6f, "退场途中 Show 从当前进度接续");
    CheckNear(controller.reveal_alpha(), alpha, 1e-6f, "退场途中 Show 从当前不透明度接续");
    Check(HasEffect(reopen.effects, PresenceEffect::ShowWindow), "退场途中 Show 重新显示");
    Check(HasEffect(reopen.effects, PresenceEffect::RequestFrames), "退场途中 Show 请求帧");
}

void TestSuppress() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.1f), 0.0);
    controller.Step(0.1);
    controller.Suppress(0.5f, 1.0);
    Check(controller.state() == PresenceState::Leaving, "Suppress 触发压缩退场");
    // 默认退场 0.15s，压缩 0.5 倍后 0.075s 完成
    controller.Step(1.074);
    Check(controller.state() == PresenceState::Leaving, "压缩退场在压缩时长之前仍在进行");
    controller.Step(1.076);
    Check(controller.state() == PresenceState::Hidden, "压缩退场按压缩时长完成");

    PresenceController idle;
    idle.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.1f), 0.0);
    idle.Step(0.1);
    idle.Hide(ExitSpec{}, 1.0);
    const PresenceOutcome suppressed = idle.Suppress(0.5f, 1.1);
    Check(suppressed.effects == PresenceEffect::None, "Leaving 内 Suppress 幂等");
}

void TestMiscEvents() {
    PresenceController controller;
    Check(controller.HoldOffset(1.0f, 0.0).effects == PresenceEffect::None,
          "Hidden 时 HoldOffset 不请求帧");
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.1f), 0.0);
    Check(HasEffect(controller.HoldOffset(1.0f, 0.0).effects, PresenceEffect::RequestFrames),
          "可见时 HoldOffset 请求帧");
    CheckNear(controller.hold_offset(), 1.0f, 1e-6f, "HoldOffset 只改长期位移");
    Check(controller.state() == PresenceState::Entering, "HoldOffset 不改 presence");
    Check(controller.DpiChanged().effects == PresenceEffect::None, "DpiChanged 无副作用");
    Check(controller.DisplayChanged().effects == PresenceEffect::None, "DisplayChanged 无副作用");
    Check(controller.HoldCompleted().effects == PresenceEffect::None, "HoldCompleted 无副作用");

    PresenceController destroyed;
    destroyed.Show(SlideRequest(40, 0.1f), 0.0);
    const PresenceOutcome outcome = destroyed.Destroy();
    Check(destroyed.state() == PresenceState::Hidden, "Destroy 复位为 Hidden");
    Check(HasEffect(outcome.effects, PresenceEffect::StopFrames), "Destroy 停帧");
    Check(!HasEffect(outcome.effects, PresenceEffect::NotifyHidden), "Destroy 不结算宿主资源");
}

void TestHiddenEvents() {
    PresenceController controller;
    const PresenceOutcome show_now = controller.ShowNow(0.0);
    Check(controller.state() == PresenceState::Shown, "Hidden 直接展示进入 Shown");
    Check(HasEffect(show_now.effects, PresenceEffect::ShowWindow), "直接展示显示窗口");
    Check(!HasEffect(show_now.effects, PresenceEffect::RequestFrames), "直接展示不启动帧");

    PresenceController hidden;
    Check(hidden.Hide(ExitSpec{}, 0.0).effects == PresenceEffect::None, "Hidden 内 Hide 幂等");
    Check(hidden.HideNow(0.0).effects == PresenceEffect::None, "Hidden 内 HideNow 幂等");
    Check(hidden.QuitBegin(0.0).effects == PresenceEffect::None, "Hidden 内 QuitBegin 不动画");
    Check(hidden.state() == PresenceState::Hidden, "Hidden 事件后仍为 Hidden");
}

void TestSlideLeavingWithoutMotion() {
    // 任务栏/灵动岛滑入完成后运动归零，滑出必须仍按滑动退场（旧 SlideOut 语义）
    PresenceController controller;
    controller.Show(SlideRequest(60, 0.05f), 0.0);
    controller.MarkShown(0.0);
    controller.Step(0.05);
    Check(controller.motion() == MotionKind::None, "滑动入场完成后运动归零");
    ExitSpec exit;
    exit.motion_hint = MotionKind::Slide;
    exit.hide_offset_px = 60;
    controller.Hide(exit, 1.0);
    controller.Step(1.05);
    Check(controller.slide_offset() > 0.0f, "无运动时 SlideOut 产生滑动位移");
    CheckNear(controller.reveal_progress(), 1.0f, 1e-6f, "SlideOut 不改 Reveal 进度");
}

void TestHideSilent() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.1f), 0.0);
    controller.Step(0.1);
    const PresenceOutcome outcome = controller.HideSilent(1.0);
    Check(controller.state() == PresenceState::Hidden, "HideSilent 立即回到 Hidden");
    Check(HasEffect(outcome.effects, PresenceEffect::HideWindow), "HideSilent 隐藏窗口");
    Check(!HasEffect(outcome.effects, PresenceEffect::NotifyHidden), "HideSilent 不通知宿主");
}

void TestFadeExitKeepsGeometry() {
    // 纯淡入浮层（提示、预览）退场只降不透明度，不得收缩几何
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 1.0f, false, 0.1f), 0.0);
    controller.Step(0.1);
    Check(controller.state() == PresenceState::Shown, "纯淡入入场完成");
    controller.Hide(ExitSpec{}, 1.0);
    controller.Step(1.05);
    CheckNear(controller.reveal_progress(), 1.0f, 1e-6f, "纯淡入退场保持完整几何");
    Check(controller.reveal_alpha() < 1.0f, "纯淡入退场只降低不透明度");
}

void TestLeavingSwitchToSlide() {
    PresenceController controller;
    controller.Show(RevealRequest(POINT{0, 0}, 0.4f, true, 0.2f), 0.0);
    controller.Step(0.2);
    controller.Hide(ExitSpec{}, 1.0);
    controller.Step(1.05);
    const float p = controller.normalized_progress();
    controller.Show(SlideRequest(60, 0.2f), 1.05);
    Check(controller.state() == PresenceState::Entering, "退场中切换滑动进入 Entering");
    CheckNear(controller.slide_offset(), 1.0f - p, 1e-4f, "退场完成度映射为滑动位移");
    Check(!controller.reveal_animating(), "切换后不再有 Reveal 动画");
}

}  // namespace

PresenceTestSummary RunPresenceTests() {
    g_checks = 0;
    g_failures = 0;
    std::cout << "Presence tests\n";
    TestRevealEntrance();
    TestRevealFadeEntrance();
    TestSlideEntranceAndMarkShown();
    TestEnteringRepeatShow();
    TestMotionSwitch();
    TestShownTransitions();
    TestRevealExitCompletion();
    TestSlideExitCompletion();
    TestShowNowAndHideNow();
    TestLeavingReopen();
    TestSuppress();
    TestMiscEvents();
    TestHiddenEvents();
    TestSlideLeavingWithoutMotion();
    TestHideSilent();
    TestFadeExitKeepsGeometry();
    TestLeavingSwitchToSlide();
    PresenceTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}
