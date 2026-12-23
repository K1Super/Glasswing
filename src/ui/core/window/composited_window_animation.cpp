// 合成窗口动画职责：原点呈现、竖直滑动、整体不透明度与帧时钟推进。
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

void CompositedWindow::RevealIn(POINT anchor_screen,
                                float start_scale,
                                float duration_seconds) {
    BeginReveal(anchor_screen, start_scale, duration_seconds, true);
}

void CompositedWindow::RevealFadeIn(POINT anchor_screen, float duration_seconds) {
    BeginReveal(anchor_screen, 1.0f, duration_seconds, false);
}

void CompositedWindow::BeginReveal(POINT anchor_screen,
                                   float start_scale,
                                   float duration_seconds,
                                   bool scale_content) {
    if (hwnd_ == nullptr) {
        return;
    }
    reveal_anchor_ = anchor_screen;
    reveal_scale_ = scale_content;
    if (presence_ == Presence::Shown) {
        // 已呈现的浮层只跟随新的锚点与尺寸，不重复入场
        ApplyRevealBounds();
        return;
    }
    reveal_duration_ =
        duration_seconds > 0.0f ? duration_seconds : motion::timing::kRevealInSeconds;
    if (presence_ != Presence::Leaving) {
        reveal_progress_ = scale_content ? start_scale : 1.0f;
        reveal_alpha_ = 0.0f;
    } else if (!scale_content) {
        // 纯淡入表面在退场途中重新出现：若退场已进入收缩形态，从当前缩放接续生长，
        // 避免瞬间跳回完整尺寸；几何未收缩时只衔接不透明度
        if (reveal_progress_ < 1.0f) {
            reveal_scale_ = true;
        } else {
            reveal_progress_ = 1.0f;
        }
    }
    // 退场途中重新展开时从当前形态接续，避免跳回起点
    reveal_from_ = reveal_progress_;
    reveal_alpha_from_ = reveal_alpha_;
    presence_ = Presence::Appearing;
    reveal_started_ = AnimationClockSeconds();
    // 先以起始形态完成首帧绘制再显示，避免以完整尺寸闪现
    StepReveal();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    StartFrames();
}

void CompositedWindow::RevealOut() {
    if (hwnd_ == nullptr || presence_ == Presence::Hidden || presence_ == Presence::Leaving) {
        return;
    }
    if (!IsWindowVisible(hwnd_)) {
        presence_ = Presence::Hidden;
        return;
    }
    // 展开途中收起时从当前形态接续
    reveal_from_ = reveal_progress_;
    reveal_alpha_from_ = reveal_alpha_;
    presence_ = Presence::Leaving;
    reveal_started_ = AnimationClockSeconds();
    StartFrames();
}

void CompositedWindow::RevealOutNow() {
    if (hwnd_ == nullptr) {
        return;
    }
    // 与退场动画自然结束保持一致：停止帧循环、复位呈现状态并通知外部释放资源
    StopFrames();
    presence_ = Presence::Hidden;
    slide_ = Slide::Rest;
    slide_offset_ = 0.0f;
    reveal_progress_ = 1.0f;
    reveal_alpha_ = 1.0f;
    reveal_from_ = 1.0f;
    reveal_alpha_from_ = 1.0f;
    render_alpha_ = 1.0f;
    effective_dpi_ = dpi_;
    bounds_pending_ = false;
    tracking_mouse_ = false;
    ShowWindow(hwnd_, SW_HIDE);
    OnRevealEnded();
}

void CompositedWindow::SlideIn(int hide_offset_px, float duration_seconds) {
    if (hwnd_ == nullptr) {
        return;
    }
    slide_hide_offset_ = hide_offset_px;
    slide_duration_ = duration_seconds > 0.0f ? duration_seconds
                                              : motion::timing::kSlideInSeconds;
    if (slide_ == Slide::Entering) {
        return;
    }
    if (slide_ == Slide::Rest && IsWindowVisible(hwnd_)) {
        return;
    }
    // 滑出途中重新显示时从当前位置接续，不跳回屏幕外
    slide_from_ = slide_ == Slide::Leaving ? slide_offset_ : 1.0f;
    // 首帧必须从起始偏移呈现：直接同步到 from，避免显示在终点后再跳回
    slide_offset_ = slide_from_;
    slide_ = Slide::Entering;
    slide_started_ = AnimationClockSeconds();
    ApplySlide();
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
    StartFrames();
}

void CompositedWindow::SlideOut(float duration_seconds, int hide_offset_px) {
    if (hwnd_ == nullptr || slide_ == Slide::Leaving) {
        return;
    }
    slide_duration_ = duration_seconds > 0.0f ? duration_seconds
                                              : motion::timing::kSlideOutSeconds;
    if (hide_offset_px != 0) {
        // 退场行程可以大于入场：任务栏必须完全滑出工作区，不能停在半隐位置
        slide_hide_offset_ = hide_offset_px;
    }
    if (!IsWindowVisible(hwnd_)) {
        slide_ = Slide::Rest;
        return;
    }
    // 滑入途中隐藏时从当前位置接续
    slide_from_ = slide_ == Slide::Entering ? slide_offset_ : 0.0f;
    slide_ = Slide::Leaving;
    slide_started_ = AnimationClockSeconds();
    StartFrames();
}

void CompositedWindow::StartFrames() {
    if (hwnd_ == nullptr || frames_running_) {
        return;
    }
    frames_running_ = true;
    frame_last_ = AnimationClockSeconds();
    if (!FrameClock::Instance().Attach(hwnd_)) {
        // 合成器节拍线程不可用时退回定时器推进
        timer_frames_ = true;
        SetTimer(hwnd_, kFrameTimerId, 10, nullptr);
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
    render_pending_ = false;
    if (timer_frames_) {
        KillTimer(hwnd_, kFrameTimerId);
        timer_frames_ = false;
    } else {
        FrameClock::Instance().Detach(hwnd_);
    }
}

void CompositedWindow::AdvanceFrame() {
    if (hwnd_ == nullptr || !IsWindowVisible(hwnd_)) {
        // 不可见的窗口不推进任何动画：帧循环只服务屏幕上的内容，隐藏即停表
        render_pending_ = false;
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
    const bool busy =
        StepReveal() | StepSlide() | StepThemeTransition(now) | OnFrame(delta);
    // 推迟的窗口尺寸变化必须先绘制新尺寸内容，再由 Render 统一写入窗口并提交
    if (bounds_pending_) {
        render_pending_ = true;
    }
    // 帧内累计的脏标记在此统一兑现：一帧最多一次整面绘制
    if (render_pending_) {
        render_pending_ = false;
        Render();
    }
    if (!busy) {
        StopFrames();
    }
}

bool CompositedWindow::StepReveal() {
    if (presence_ != Presence::Appearing && presence_ != Presence::Leaving) {
        return false;
    }
    const float elapsed = static_cast<float>(AnimationClockSeconds() - reveal_started_);
    bool finished;
    if (presence_ == Presence::Appearing) {
        const float unit = motion::EaseOutCubic(
            motion::ElapsedUnit(elapsed, reveal_duration_));
        // 纯淡入表面不做任何几何变化，内容始终以完整尺寸呈现
        reveal_progress_ = reveal_scale_
                               ? reveal_from_ + (1.0f - reveal_from_) * unit
                               : 1.0f;
        // 内容先于形态完成淡入，缩放后段只做形态收尾
        reveal_alpha_ = reveal_alpha_from_ + (1.0f - reveal_alpha_from_) *
                        motion::ClampUnit(unit / motion::timing::kRevealFadeAt);
        finished = unit >= 1.0f;
    } else {
        // 退场加速收回入口，不与入场对称拖尾
        const float unit = motion::EaseInCubic(
            motion::ElapsedUnit(elapsed, motion::timing::kRevealOutSeconds));
        const float rest = 1.0f - unit;
        reveal_progress_ = reveal_scale_ ? reveal_from_ * rest : 1.0f;
        // 退场不透明度从收起瞬间的实际值衰减到 0，入场途中收起不跳变
        reveal_alpha_ = motion::RevealAlpha(reveal_alpha_from_, unit);
        finished = unit >= 1.0f;
    }
    ApplyRevealBounds();
    if (finished) {
        if (presence_ == Presence::Leaving) {
            presence_ = Presence::Hidden;
            tracking_mouse_ = false;
            ShowWindow(hwnd_, SW_HIDE);
            OnRevealEnded();
        } else {
            presence_ = Presence::Shown;
        }
        return false;
    }
    return true;
}

void CompositedWindow::ApplyRevealBounds() {
    // 几何按连续进度换算为像素矩形，窗口逐帧以像素步进生长；
    // 有效 DPI 只用于命中测试换算，不再作为几何量化中间量——否则高 DPI 下
    // 缩放会以整数 DPI 为档位整段停顿再跳变，呈现台阶与抖动感。
    const float min_scale = dpi_ > 0 ? 8.0f / static_cast<float>(dpi_) : 0.05f;
    const float scale = std::clamp(reveal_progress_, min_scale, 1.0f);
    effective_dpi_ = static_cast<unsigned>(
        std::max(8L, std::lround(static_cast<float>(dpi_) * scale)));
    const float width = static_cast<float>(final_rect_.right - final_rect_.left);
    const float height = static_cast<float>(final_rect_.bottom - final_rect_.top);
    const float anchor_x = static_cast<float>(reveal_anchor_.x - final_rect_.left);
    const float anchor_y = static_cast<float>(reveal_anchor_.y - final_rect_.top);
    const int x = reveal_anchor_.x - static_cast<int>(std::lround(anchor_x * scale));
    const int y = reveal_anchor_.y - static_cast<int>(std::lround(anchor_y * scale));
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
    render_alpha_ = reveal_alpha_;
    Render();
    OnRevealFrame(scale, reveal_alpha_);
}

bool CompositedWindow::StepSlide() {
    if (slide_ == Slide::Rest) {
        return false;
    }
    const float elapsed = static_cast<float>(AnimationClockSeconds() - slide_started_);
    bool finished;
    if (slide_ == Slide::Entering) {
        const float unit = motion::ElapsedUnit(elapsed, slide_duration_);
        slide_offset_ = slide_from_ * (1.0f - motion::EaseOutCubic(unit));
        finished = unit >= 1.0f;
    } else {
        const float unit = motion::ElapsedUnit(elapsed, slide_duration_);
        // 退场用两端平滑曲线：EaseIn 末段速度峰值会让最后几帧一次跨十几像素，
        // 观感是「先迟滞、后突跳」；两端导数都为零的曲线才连续
        slide_offset_ = slide_from_ + (1.0f - slide_from_) * motion::SmoothStepUnit(unit);
        finished = unit >= 1.0f;
    }
    ApplySlide();
    if (!finished) {
        return true;
    }
    if (slide_ == Slide::Leaving) {
        ShowWindow(hwnd_, SW_HIDE);
        tracking_mouse_ = false;
    }
    slide_ = Slide::Rest;
    return false;
}

void CompositedWindow::ApplySlide() {
    const int offset = static_cast<int>(std::lround(slide_offset_ * slide_hide_offset_));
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
