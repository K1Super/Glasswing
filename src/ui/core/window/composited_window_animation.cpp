// 合成窗口动画职责：原点呈现、竖直滑动、整体不透明度与帧时钟推进。
// 呈现三轴与时间推进由 PresenceController 独占，本文件只把呈现事件翻译为窗口动作。
#include "ui/core/window/composited_window.h"

#include "base/log.h"
#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"
#include "ui/core/render/painter.h"

#include <d2d1helper.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace gw {

void CompositedWindow::Show(const ShowRequest& request) {
    ApplyPresenceOutcome(presence_controller_.Show(request, AnimationClockSeconds()));
}

void CompositedWindow::Exit(const ExitSpec& exit) {
    ApplyPresenceOutcome(presence_controller_.Hide(exit, AnimationClockSeconds()));
}

bool CompositedWindow::presented() const {
    return presence_controller_.presented();
}

bool CompositedWindow::leaving() const {
    return presence_controller_.leaving();
}

void CompositedWindow::ApplyPresenceOutcome(const PresenceOutcome& outcome, bool notify) {
    const PresenceEffect effects = outcome.effects;
    // 顺序固定：先停帧与复位瞬时状态，再定位/绘制，最后显示与启动帧循环
    if (HasEffect(effects, PresenceEffect::StopFrames)) {
        StopFrames();
    }
    if (HasEffect(effects, PresenceEffect::RestoreEffectiveDpi)) {
        effective_dpi_ = dpi_;
        bounds_pending_ = false;
        render_alpha_ = 1.0f;
    }
    if (HasEffect(effects, PresenceEffect::ResetMouseTracking)) {
        tracking_mouse_ = false;
    }
    if (HasEffect(effects, PresenceEffect::PositionFirstFrame)) {
        ApplyPresenceGeometry();
    }
    if (HasEffect(effects, PresenceEffect::ShowWindow) && hwnd_ != nullptr) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        RefreshGlassRegion();
        if (glass_blur_ && !blur_applied_) {
            ApplyRegionBlur();
        }
    }
    if (HasEffect(effects, PresenceEffect::ApplyBounds)) {
        ApplyPresenceGeometry();
    }
    if (HasEffect(effects, PresenceEffect::HideWindow)) {
        DisableRegionBlur();
        if (hwnd_ != nullptr) {
            ShowWindow(hwnd_, SW_HIDE);
        }
    }
    if (notify && HasEffect(effects, PresenceEffect::NotifyHidden)) {
        OnRevealEnded();
    }
    if (HasEffect(effects, PresenceEffect::RequestFrames)) {
        StartFrames();
    }
}

void CompositedWindow::DrawNow(DrawDirty dirty) {
    frame_driver_.RequestDraw(dirty);
    StepDraw();
}

void CompositedWindow::StepDraw() {
    // 重入时 Step 返回 false 并保留脏标记，由本帧末尾或下一帧统一兑现
    frame_driver_.Step([this]() { Render(); });
}

void CompositedWindow::ApplyPresenceGeometry() {
    if (hwnd_ == nullptr) {
        return;
    }
    switch (presence_controller_.motion()) {
        case MotionKind::Reveal:
            ApplyRevealBounds();
            return;
        case MotionKind::Slide:
            ApplySlide();
            return;
        case MotionKind::None:
            ApplyFinalBounds();
            return;
    }
}

void CompositedWindow::ApplyFinalBounds() {
    RECT current{};
    GetWindowRect(hwnd_, &current);
    if (current.left != final_rect_.left || current.top != final_rect_.top ||
        current.right - current.left != final_rect_.right - final_rect_.left ||
        current.bottom - current.top != final_rect_.bottom - final_rect_.top) {
        SetWindowPos(hwnd_, nullptr, final_rect_.left, final_rect_.top,
                     final_rect_.right - final_rect_.left,
                     final_rect_.bottom - final_rect_.top,
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING);
    }
    RefreshGlassRegion();
    DrawNow(DrawDirty::Content);
}

void CompositedWindow::StartFrames() {
    if (hwnd_ == nullptr || frames_running_) {
        return;
    }
    frames_running_ = true;
    frame_last_ = AnimationClockSeconds();
    frame_clock_subscription_ = FrameClock::Instance().Subscribe(hwnd_);
    if (!frame_clock_subscription_.active()) {
        // 合成器节拍线程不可用时退回定时器推进
        timer_frames_ = true;
        SetTimer(hwnd_, window_timers::kFrame, 10, nullptr);
    }
}

void CompositedWindow::StopFrames() {
    if (!frames_running_) {
        return;
    }
    frames_running_ = false;
    frame_last_ = 0.0;
    // 停表后不再有统一渲染机会，未兑现的脏标记一并作废：
    // 下一次 Refresh 在无帧状态下会立即渲染
    frame_driver_.ClearPending();
    if (timer_frames_) {
        KillTimer(hwnd_, window_timers::kFrame);
        timer_frames_ = false;
    } else {
        frame_clock_subscription_.Reset();
    }
}

void CompositedWindow::AdvanceFrame() {
    if (hwnd_ == nullptr || !IsWindowVisible(hwnd_)) {
        // 不可见的窗口不推进任何动画：帧循环只服务屏幕上的内容，隐藏即停表
        frame_driver_.ClearPending();
        StopFrames();
        return;
    }
    const double now = AnimationClockSeconds();
    // 单帧时间间隔设上限，界面线程长时间停顿后过渡不因累计时间突跳
    float delta = static_cast<float>(now - frame_last_);
    frame_last_ = now;
    if (delta > 0.1f) {
        delta = 0.1f;
    }
    const PresenceState before = presence_controller_.state();
    const PresenceStep step = presence_controller_.Step(now);
    if (step.slide_completed) {
        // 滑动收敛帧：无论入场还是退场都把终点位移落到窗口（退场随后隐藏）
        ApplySlide();
    } else if (step.reveal_completed) {
        // 入场收敛帧把完整尺寸与最终不透明度落到窗口；退场收敛不补绘，避免满尺寸闪帧
        if (before == PresenceState::Entering) {
            ApplyRevealBounds();
        }
    } else if (step.animating && step.changed) {
        ApplyPresenceGeometry();
    }
    // 完成帧的副作用必须结算宿主资源：OnRevealEnded 与旧动画结束路径保持一致
    PresenceOutcome completed;
    completed.effects = step.effects;
    completed.state_changed = step.changed;
    ApplyPresenceOutcome(completed);
    const bool animating = step.animating;
    const bool theme = StepThemeTransition(now);
    const bool content = OnFrame(delta);
    // 推迟的窗口尺寸变化必须先绘制新尺寸内容，再由 Render 统一写入窗口并提交
    if (bounds_pending_) {
        frame_driver_.RequestDraw(DrawDirty::Geometry);
    }
    // 帧内累计的脏标记在此统一兑现：一帧最多一次整面绘制
    if (frame_driver_.pending()) {
        StepDraw();
    }
    FrameScene scene;
    scene.kind = frame_scene_kind();
    scene.visible = true;
    scene.reveal_active = animating && presence_controller_.motion() == MotionKind::Reveal;
    scene.slide_active = animating && presence_controller_.motion() == MotionKind::Slide;
    scene.theme_transition = theme;
    scene.content_animation = content;
    scene.dirty_pending = frame_driver_.pending();
    scene.bounds_pending = bounds_pending_;
    if (!ShouldContinueFrame(scene, now)) {
        StopFrames();
    }
}

void CompositedWindow::ApplyRevealBounds() {
    // 几何按连续进度换算为像素矩形，窗口逐帧以像素步进生长；
    // 有效 DPI 只用于命中测试换算，不再作为几何量化中间量——否则高 DPI 下
    // 缩放会以整数 DPI 为档位整段停顿再跳变，呈现台阶与抖动感。
    const POINT anchor_point = presence_controller_.reveal_anchor();
    const float progress = presence_controller_.reveal_progress();
    const float alpha = presence_controller_.reveal_alpha();
    const float min_scale = dpi_ > 0 ? 8.0f / static_cast<float>(dpi_) : 0.05f;
    const float scale = std::clamp(progress, min_scale, 1.0f);
    effective_dpi_ = static_cast<unsigned>(
        std::max(8L, std::lround(static_cast<float>(dpi_) * scale)));
    const float width = static_cast<float>(final_rect_.right - final_rect_.left);
    const float height = static_cast<float>(final_rect_.bottom - final_rect_.top);
    const float anchor_x = static_cast<float>(anchor_point.x - final_rect_.left);
    const float anchor_y = static_cast<float>(anchor_point.y - final_rect_.top);
    const int x = anchor_point.x - static_cast<int>(std::lround(anchor_x * scale));
    const int y = anchor_point.y - static_cast<int>(std::lround(anchor_y * scale));
    const int window_width = std::max(1, static_cast<int>(std::lround(width * scale)));
    const int window_height = std::max(1, static_cast<int>(std::lround(height * scale)));

    RECT current{};
    GetWindowRect(hwnd_, &current);
    if (current.left != x || current.top != y ||
        current.right - current.left != window_width ||
        current.bottom - current.top != window_height) {
        // 尺寸变化会同步触发 WM_SIZE，此处统一在其后绘制一次
        reveal_stepping_ = true;
        SetWindowPos(hwnd_, nullptr, x, y, window_width, window_height,
                     SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING);
        reveal_stepping_ = false;
    }
    RefreshGlassRegion();
    render_alpha_ = alpha;
    DrawNow(DrawDirty::Presentation);
    OnRevealFrame(scale, alpha);
}

void CompositedWindow::ApplySlide() {
    const int offset =
        static_cast<int>(std::lround(presence_controller_.slide_offset() *
                                     presence_controller_.slide_hide_offset()));
    const int x = final_rect_.left;
    const int y = final_rect_.top + offset;
    const int width = final_rect_.right - final_rect_.left;
    const int height = final_rect_.bottom - final_rect_.top;
    if (bounds_pending_) {
        // 尺寸待提交时只同步滑动后的目标位置，由 Render 绘制完成后一起写入窗口
        pending_rect_ = {x, y, x + width, y + height};
        return;
    }
    RECT current{};
    GetWindowRect(hwnd_, &current);
    if (current.left == x && current.top == y && current.right - current.left == width &&
        current.bottom - current.top == height) {
        return;
    }
    SetWindowPos(hwnd_, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
    RefreshGlassRegion();
}

}  // namespace gw
