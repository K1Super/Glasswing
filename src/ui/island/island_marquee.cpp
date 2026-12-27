// 灵动岛长标题轮播呈现职责：合成器条带的接管裁决、表面栅格化、相位接续与后端自愈。
// 标题归属在绘制帧由轮播协作者登记请求并返回绘制态，本文件负责把请求落地到条带层；
// 条带不可用时标题静态呈现，不产生任何整窗逐帧重绘。
#include "ui/island/island_marquee.h"
#include "ui/island/island_window.h"

#include "base/log.h"
#include "base/win_util.h"
#include "ui/core/composition/composition_strip_math.h"
#include "ui/core/composition/composition_surface.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/render/graphics_device_rules.h"
#include "ui/core/render/painter.h"
#include "ui/core/composition/surface_policy.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>
#include <cmath>

namespace gw {
using namespace island_draw;

namespace {

bool SameDrawColor(const D2D1_COLOR_F& left, const D2D1_COLOR_F& right) {
    return left.r == right.r && left.g == right.g && left.b == right.b && left.a == right.a;
}

}

bool IslandMarquee::StripReady() {
    CompositorSurface* surface = host_.compositor_surface();
    return surface != nullptr && surface->strip_load() == CompositorStrip::Load::Ready;
}

bool IslandMarquee::MarqueeStripStable() const {
    // 条带只在稳定胶囊/速览态接管标题：形变、入场退场、复制截图提示、
    // 自动收起位移与拖出模态期间由相位感知的静态回落承接同一相位，
    // 呈现方式切换不跳字
    return domains_.presentation.visible_ && !domains_.presentation.immersive_suppressed_ && host_.interactive() &&
           !domains_.presentation.entrance_.active() && !domains_.presentation.exit_slide_pending_ && !domains_.presentation.morphing_ &&
           (domains_.presentation.state_ == IslandState::Compact || domains_.presentation.state_ == IslandState::Peek) &&
           !domains_.signal.morph_from_signal_ && domains_.signal.signal_phase_ == SignalPhase::Idle &&
           MarqueeStripTracksDock(domains_.presentation.dock_hidden_) &&
           !domains_.drop.drag_out_active_;
}

HRESULT IslandMarquee::DrawCompositorLayers(Painter& painter) {
    CompositorSurface* surface = host_.compositor_surface();
    const double now = AnimationClockSeconds();
    if (surface == nullptr) {
        domains_.marquee.marquee_strip_running_ = false;
        FreezePhase(now);
        return S_OK;
    }
    HRESULT result = S_OK;
    if (domains_.marquee.marquee_request_.visible) {
        // 先按未呈现登记：只有 ApplyResult::Applied 才撤销，任何失败/跳过都补一拍静态回落
        domains_.marquee.marquee_static_repaint_ = true;
        result = ApplyMarqueeStrip(painter);
    } else {
        surface->HideStrip();
        domains_.marquee.marquee_strip_running_ = false;
        // 本帧没有静态相位回落意图（无标题/后端不可用/被提示接管）时冻结相位
        if (!domains_.marquee.marquee_phase_keep_) {
            FreezePhase(now);
        }
    }
    UpdateMarqueePoll();
    return result;
}

HRESULT IslandMarquee::ApplyMarqueeStrip(Painter& painter) {
    CompositorSurface* surface = host_.compositor_surface();
    if (surface == nullptr) {
        return S_OK;
    }
    const MarqueeStripRequest& request = domains_.marquee.marquee_request_;
    const unsigned dpi = host_.monitor_dpi() > 0 ? host_.monitor_dpi() : 96;
    const float dpi_value = static_cast<float>(dpi);
    const float scale = dpi_value / 96.0f;
    // 单份像素宽按 DIP×缩放取整，条带表面容纳三份同相内容：
    // 任意起播相位都能覆盖视口，循环回绕前后画面完全一致
    const MarqueeStripGeometry geometry = ComputeMarqueeStripGeometry(
        request.text_width, metric::kIslandMarqueeSpeedDipPerSecond, metric::kIslandMarqueeGapDip);
    const float cycle_units = geometry.cycle_dip;
    const int copy_px = std::max(1, static_cast<int>(std::lround(cycle_units * scale)));
    const int height_px =
        std::max(1, static_cast<int>(std::lround(request.height * scale)));
    const int width_px = copy_px * kMarqueeStripCopies;
    bool created = false;
    if (!surface->EnsureStripSurface(width_px, height_px, &created)) {
        // 条带表面分配失败属于条带后端失败：降级静态呈现，不升级为整窗设备重建
        surface->FailStrip();
        domains_.marquee.marquee_strip_running_ = false;
        ResetPhase(AnimationClockSeconds());
        return S_OK;
    }
    const float cycle_dip = static_cast<float>(copy_px) * 96.0f / dpi_value;
    const float strip_height_dip = static_cast<float>(height_px) * 96.0f / dpi_value;
    const double now = AnimationClockSeconds();
    // 条带周期与相位时钟共用同一取整结果，长时间滚动不产生漂移；
    // DPI 变化引起的周期切换只重定基，不重置可见相位
    RetunePhaseCycle(cycle_dip, now);
    const bool title_changed = !domains_.marquee.marquee_content_valid_ ||
                               domains_.marquee.marquee_raster_title_ != request.title ||
                               domains_.marquee.marquee_raster_cycle_ != cycle_dip;
    const bool restart = !domains_.marquee.marquee_strip_running_ || created || title_changed;
    const bool content_dirty =
        created || title_changed || domains_.marquee.marquee_raster_width_ != request.text_width ||
        domains_.marquee.marquee_raster_height_ != request.height || domains_.marquee.marquee_raster_dpi_ != dpi ||
        domains_.marquee.marquee_raster_lead_ != request.lead_dip ||
        !SameDrawColor(domains_.marquee.marquee_raster_color_, request.color);
    if (content_dirty) {
        ID2D1DeviceContext* context = nullptr;
        POINT offset{};
        const HRESULT begin = surface->BeginStripDraw(&context, &offset);
        if (FAILED(begin) || context == nullptr) {
            const HRESULT failure = FAILED(begin) ? begin : E_FAIL;
            surface->HideStrip();
            domains_.marquee.marquee_strip_running_ = false;
            if (IsDeviceLostResult(failure)) {
                return failure;
            }
            Log::Warn("条带绘制开始失败 hr=" + WideToUtf8(FormatHResult(failure)) +
                      "，标题静态呈现");
            surface->FailStrip();
            return S_OK;
        }
        context->SetDpi(dpi_value, dpi_value);
        context->SetTransform(D2D1::Matrix3x2F::Translation(SurfaceOffsetToDip(offset.x, dpi),
                                                             SurfaceOffsetToDip(offset.y, dpi)));
        context->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        context->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        const bool bound = painter.BeginFrame(context, host_.graphics_generation());
        if (bound) {
            // 三份同相内容按静止前缀整体右移：每份起点等于前缀加单份像素宽折算的 DIP，
            // 与动画位移严格闭合，接管瞬间与静态标题左轴重合
            for (int copy = 0; copy < kMarqueeStripCopies; ++copy) {
                const float left =
                    request.lead_dip + cycle_dip * static_cast<float>(copy);
                painter.DrawText(request.title, TextStyle::BodyStrong, request.color,
                                 {left, 0.0f, left + request.text_width, request.height},
                                 DWRITE_TEXT_ALIGNMENT_LEADING,
                                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
            }
        }
        context->Release();
        const HRESULT end = surface->EndStripDraw();
        // 条带上下文已结束：立即解绑 Painter，避免目标句柄在帧末悬垂
        painter.EndFrame();
        if (!bound) {
            Log::Warn("条带绘制上下文绑定失败，标题静态呈现");
            surface->FailStrip();
            domains_.marquee.marquee_strip_running_ = false;
            return S_OK;
        }
        if (FAILED(end)) {
            surface->HideStrip();
            domains_.marquee.marquee_strip_running_ = false;
            if (IsDeviceLostResult(end)) {
                return end;
            }
            Log::Warn("条带绘制提交失败 hr=" + WideToUtf8(FormatHResult(end)) +
                      "，标题静态呈现");
            surface->FailStrip();
            return S_OK;
        }
        domains_.marquee.marquee_content_valid_ = true;
        domains_.marquee.marquee_raster_title_ = request.title;
        domains_.marquee.marquee_raster_width_ = request.text_width;
        domains_.marquee.marquee_raster_cycle_ = cycle_dip;
        domains_.marquee.marquee_raster_height_ = request.height;
        domains_.marquee.marquee_raster_lead_ = request.lead_dip;
        domains_.marquee.marquee_raster_dpi_ = dpi;
        domains_.marquee.marquee_raster_color_ = request.color;
    }
    // 相位由标题身份与统一相位时钟决定：换曲时已归零，
    // 其余中断冻结后从冻结值接续，条带与静态回落切换不跳字
    const float start_phase = PresentationPhaseDip(now);
    CompositorStrip::Frame frame;
    frame.viewport_left = request.left;
    frame.viewport_top = request.top;
    frame.viewport_width = request.width;
    frame.viewport_height = request.height;
    frame.corner_radius = 0.0f;
    frame.fade_dip = request.fade_dip;
    frame.cycle_dip = cycle_dip;
    frame.strip_width_dip = cycle_dip * static_cast<float>(kMarqueeStripCopies);
    frame.strip_height_dip = strip_height_dip;
    frame.speed_dip_per_second = metric::kIslandMarqueeSpeedDipPerSecond;
    frame.start_phase_dip = start_phase;
    frame.restart_animation = restart;
    frame.opacity = request.opacity;
    switch (surface->ApplyStrip(frame)) {
        case CompositorStrip::ApplyResult::Applied:
            // 已在当前相位起播：条带占据标题，整片路径不再绘制文字
            domains_.marquee.marquee_strip_running_ = true;
            domains_.marquee.marquee_static_repaint_ = false;
            if (restart) {
                // 起播相位成为新的时钟锚点：条带动画与静态相位从同一点推进；
                // 周期切换时该值已是重定基后的可见相位，不属于归零重置
                MarqueePhaseClock& clock = domains_.marquee.marquee_phase_clock_;
                clock.phase_dip = start_phase;
                clock.started_seconds = now;
                clock.running = true;
            } else {
                EnsurePhaseRunning(now);
            }
            break;
        case CompositorStrip::ApplyResult::Skipped:
            // 前置条件不满足（几何退化）：本帧由静态回落按当前相位继续呈现；
            // 若本帧没有静态相位意图，则冻结相位等待下一次接续
            domains_.marquee.marquee_strip_running_ = false;
            if (!domains_.marquee.marquee_phase_keep_) {
                FreezePhase(now);
            }
            break;
        case CompositorStrip::ApplyResult::Failed:
            // 真正的合成失败：标记后端失败并交给退避重建，降级为静态省略号；
            // 相位归零与省略号起点对齐，避免重建前后的位置跳变
            surface->FailStrip();
            domains_.marquee.marquee_strip_running_ = false;
            ResetPhase(now);
            break;
    }
    return S_OK;
}

void IslandMarquee::UpdateMarqueePoll() {
    CompositorSurface* surface = host_.compositor_surface();
    if (surface == nullptr) {
        StopMarqueePoll();
        return;
    }
    // 渲染帧只登记退避与布防：视觉树改动一律落在定时器回调，渲染过程中不重建条带层
    surface->AdvanceStripRetry(false);
    if (domains_.marquee.marquee_static_repaint_) {
        domains_.marquee.marquee_static_repaint_ = false;
        // 本帧条带未真正呈现：按最短间隔补一拍，让标题立即回落为静态省略号
        ArmMarqueePoll(island_timers::kStripRepaintPollMs);
        return;
    }
    const CompositorStrip::Load load = surface->strip_load();
    if (load == CompositorStrip::Load::Ready) {
        // 本帧已由条带接管或静态呈现，没有待办轮询
        StopMarqueePoll();
        return;
    }
    if (domains_.marquee.marquee_poll_armed_) {
        // 已按截止时刻布防：剩余时长随渲染时刻缩短不构成重新布防的理由
        return;
    }
    if (load == CompositorStrip::Load::Pending) {
        // 遮罩工厂编译中：标题此刻由静态省略号承担，只按短间隔查询加载态
        ArmMarqueePoll(island_timers::kStripFactoryPollMs);
        return;
    }
    if (!surface->StripRetryAvailable()) {
        // 诊断开关或合成会话缺失：标题按静态省略号呈现，不布防轮询
        StopMarqueePoll();
        return;
    }
    ArmMarqueePoll(static_cast<unsigned>(surface->StripRetryWaitMs()));
}

void IslandMarquee::ArmMarqueePoll(unsigned interval) {
    if (interval == 0 || host_.window_handle() == nullptr) {
        StopMarqueePoll();
        return;
    }
    if (domains_.marquee.marquee_poll_armed_ && domains_.marquee.marquee_poll_ms_ == interval) {
        // 同间隔保持原定时器：系统会按该间隔重复投递，不重复装箱
        return;
    }
    domains_.marquee.marquee_poll_armed_ = true;
    domains_.marquee.marquee_poll_ms_ = interval;
    SetTimer(host_.window_handle(), island_timers::kStripPoll, interval, nullptr);
}

void IslandMarquee::StopMarqueePoll() {
    if (domains_.marquee.marquee_poll_armed_ && host_.window_handle() != nullptr) {
        KillTimer(host_.window_handle(), island_timers::kStripPoll);
    }
    domains_.marquee.marquee_poll_armed_ = false;
    domains_.marquee.marquee_poll_ms_ = 0;
}

void IslandMarquee::CompensateMarqueeFreeze(double now) {
    (void)now;
    if (!domains_.signal.signal_marquee_frozen_) {
        return;
    }
    // 条带停止时相位已经冻结；这里只清冻结标志，恢复从冻结值接续，
    // 不再用时间补偿把相位推到后台空转后的位置
    domains_.signal.signal_marquee_frozen_ = false;
    domains_.signal.marquee_freeze_started_ = 0.0;
}

float IslandMarquee::PresentationPhaseDip(double now) const {
    return MarqueeClockPhaseAt(domains_.marquee.marquee_phase_clock_, now,
                               metric::kIslandMarqueeSpeedDipPerSecond);
}

bool IslandMarquee::PhaseAwareTitleReady(const std::wstring& title,
                                         float static_span,
                                         float viewport_width,
                                         bool settling) {
    if (!AnimationsEnabled() || domains_.marquee.marquee_title_ != title ||
        !(domains_.marquee.marquee_text_width_ > 0.0f)) {
        return false;
    }
    if (!settling &&
        !MarqueeTitleOverflows(domains_.marquee.marquee_text_width_, static_span)) {
        return false;
    }
    if (!MarqueeFadeValid(viewport_width, PeekTitleFadeDip(viewport_width))) {
        return false;
    }
    return StripReady();
}

float IslandMarquee::StaticTitleWidth() const {
    return domains_.marquee.marquee_text_width_;
}

float IslandMarquee::StaticCycleDip() const {
    return domains_.marquee.marquee_phase_clock_.cycle_dip;
}

void IslandMarquee::FreezePhase(double now) {
    MarqueeClockFreeze(domains_.marquee.marquee_phase_clock_, now,
                       metric::kIslandMarqueeSpeedDipPerSecond);
}

void IslandMarquee::ResetPhase(double now) {
    domains_.marquee.ResetPhase(now);
}

void IslandMarquee::SuspendForSession(double now) {
    CompositorSurface* surface = host_.compositor_surface();
    if (surface != nullptr) {
        surface->HideStrip();
    }
    domains_.marquee.marquee_strip_running_ = false;
    FreezePhase(now);
}

void IslandMarquee::EnsurePhaseRunning(double now) {
    MarqueeClockResume(domains_.marquee.marquee_phase_clock_, now);
}

void IslandMarquee::RetunePhaseCycle(float cycle_dip, double now) {
    MarqueeClockRebaseCycle(domains_.marquee.marquee_phase_clock_, cycle_dip, now,
                            metric::kIslandMarqueeSpeedDipPerSecond);
}

void IslandMarquee::BeginFrame() {
    // 条带请求每帧重新登记：本帧未显式登记即视为不显示条带
    domains_.marquee.marquee_request_ = {};
    domains_.marquee.marquee_static_repaint_ = false;
    domains_.marquee.marquee_phase_keep_ = false;
}

bool IslandMarquee::RegisterFrameRequest(Painter& painter,
                                        const std::wstring& title,
                                        const RectF& viewport,
                                        float lead,
                                        float static_span,
                                        float content,
                                        bool freeze_marquee,
                                        float opacity,
                                        bool settling) {
    if (!freeze_marquee && domains_.marquee.marquee_title_ != title) {
        // 曲目变化：重新测宽并从起点开始滚动，长标题循环展示
        domains_.marquee.marquee_title_ = title;
        domains_.marquee.marquee_text_width_ = painter.MeasureText(title, TextStyle::BodyStrong);
        ResetPhase(AnimationClockSeconds());
    }
    const float measured_width =
        freeze_marquee && domains_.marquee.marquee_title_ != title
            ? painter.MeasureText(title, TextStyle::BodyStrong)
            : domains_.marquee.marquee_text_width_;
    if (freeze_marquee) {
        // 提示/换曲/在场交接期：标题由整片路径按冻结相位呈现，不登记条带请求
        FreezePhase(AnimationClockSeconds());
        return false;
    }
    if (domains_.presentation.dock_hidden_ >= kDockTitleHiddenProgress) {
        // 完全收进顶端边缘条后标题不可见：相位停在离开位置，
        // 再唤出时从同一点继续，不因后台空转时间产生位移
        FreezePhase(AnimationClockSeconds());
        return false;
    }
    // 溢出判据以静态标题带宽度为准：静态放不下就必须滚动，
    // 避免出现“超出静态带宽却达不到滚动门槛”的永久省略区间
    const float span = std::max(0.0f, viewport.width());
    const float clamped_lead = std::clamp(lead, 0.0f, span);
    const bool overflow =
        AnimationsEnabled() && MarqueeTitleOverflows(measured_width, static_span);
    // 羽化必须与视口几何同时成立：无效时标题走静态省略号，
    // 避免二值硬裁上屏或补拍轮询空转；相位归零与省略号起点对齐
    const float fade = PeekTitleFadeDip(span);
    if (!MarqueeFadeValid(span, fade)) {
        ResetPhase(AnimationClockSeconds());
        return false;
    }
    const bool strip_ready = StripReady();
    const double now = AnimationClockSeconds();
    const bool settling_title = AnimationsEnabled() && settling;
    if (!overflow) {
        // 起点锚定的完整标题：稳定态直接归零，避免下次溢出时从旧中间相位续跑；
        // 形变交叉淡化期且条带可呈现时保留相位，让滚动副本淡出；
        // 条带不可用时只剩起点省略号，必须归零对齐
        if (settling_title && strip_ready) {
            FreezePhase(now);
        } else {
            ResetPhase(now);
        }
        return false;
    }
    if (!strip_ready) {
        // 条带不可用时只有起点省略号可呈现，相位必须与起点对齐
        ResetPhase(now);
        return false;
    }
    // 相位推进条件：长标题、动效开启、条带后端就绪。条带未接管
    // （形变、自动收起、入场退场、提示交接）时由相位感知的静态回落继续呈现，
    // 因此这里保持相位推进，而不是把时间锚点留在后台空转。
    const unsigned dpi = host_.monitor_dpi() > 0 ? host_.monitor_dpi() : 96;
    // DPI/显示器档位切换只重定基周期与相位：可见偏移保持不变，绝不归零
    RetunePhaseCycle(QuantizeMarqueeCycleDip(measured_width + metric::kIslandMarqueeGapDip, dpi),
                     now);
    EnsurePhaseRunning(now);
    domains_.marquee.marquee_phase_keep_ = true;
    // 标题只能由合成器条带或相位一致的静态回落呈现：稳定形态且条带就绪时接管，
    // 其余过渡期由整片路径按同一相位绘制
    const bool owns = MarqueeStripOwnsTitle(overflow, AnimationsEnabled(),
                                            MarqueeStripStable(), strip_ready);
    if (!owns) {
        return false;
    }
    MarqueeStripRequest request;
    request.visible = true;
    request.title = title;
    request.text_width = measured_width;
    request.left = viewport.left;
    request.top = viewport.top;
    request.width = span;
    request.height = viewport.height();
    request.lead_dip = clamped_lead;
    request.fade_dip = fade;
    request.color = ScaleAlpha(domains_.appearance.island_.text_primary, content);
    // 媒体退场期条带继续承载标题，整体透明度由合成器视口承担，不重栅格化文字
    request.opacity = std::clamp(opacity, 0.0f, 1.0f);
    domains_.marquee.marquee_request_ = std::move(request);
    return true;
}

void IslandMarquee::OnStripPollTimer() {
    // WM_TIMER 周期投递：先停表，把每次轮询收敛为显式一次唤醒
    StopMarqueePoll();
    CompositorSurface* surface = host_.compositor_surface();
    if (surface == nullptr) {
        return;
    }

    const CompositorStrip::Load load = surface->strip_load();
    if (load == CompositorStrip::Load::Failed) {
        if (surface->AdvanceStripRetry(true)) {
            // 退避到点：在定时器里重建条带层，避免渲染过程中改动视觉树；
            // 旧表面内容随层释放，必须让下一次绘制重新栅格化。
            // 相位归零与静态省略号起点对齐，重建接管时不跳字。
            domains_.marquee.marquee_content_valid_ = false;
            domains_.marquee.marquee_strip_running_ = false;
            ResetPhase(AnimationClockSeconds());
            ArmMarqueePoll(island_timers::kStripRepaintPollMs);
            host_.Invalidate();
            return;
        }
        // 未到点或重建失败：补一拍让标题回落静态，再按剩余等待布防
        host_.Invalidate();
        if (!domains_.marquee.marquee_poll_armed_) {
            ArmMarqueePoll(static_cast<unsigned>(surface->StripRetryWaitMs()));
        }
        return;
    }
    if (load == CompositorStrip::Load::Pending) {
        // 编译中只查询加载态，不重绘：标题此刻由静态省略号承担
        ArmMarqueePoll(island_timers::kStripFactoryPollMs);
        return;
    }
    if (load == CompositorStrip::Load::Ready) {
        // 后端可用：补一拍重绘，条带在该次绘制里接管标题
        host_.Invalidate();
    }
}

}  // namespace gw
