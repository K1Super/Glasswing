// 灵动岛长标题轮播呈现职责：合成器条带的接管裁决、表面栅格化、相位接续与后端回退轮询。
// 标题归属在绘制帧由轮播协作者登记请求并返回绘制态，本文件负责把请求落地到条带层。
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

MarqueeBackend IslandMarquee::MarqueeBackendState() {
    CompositorSurface* surface = owner_.compositor_surface();
    if (surface == nullptr) {
        return MarqueeBackend::Unavailable;
    }
    switch (surface->strip_load()) {
        case CompositorStrip::Load::Ready:
            return MarqueeBackend::Ready;
        case CompositorStrip::Load::Failed:
            return MarqueeBackend::Unavailable;
        default:
            return MarqueeBackend::Pending;
    }
}

bool IslandMarquee::MarqueeStripStable() const {
    // 条带只在稳定胶囊/速览态接管标题：形变、入场退场、复制截图提示、
    // 自动收起位移与拖出模态期间一律由整片绘制路径负责
    return owner_.visible_ && !owner_.immersive_suppressed_ && owner_.presence() == IslandWindow::Presence::Shown &&
           !owner_.entrance_.active() && !owner_.exit_slide_pending_ && !owner_.morphing_ &&
           (owner_.state_ == IslandState::Compact || owner_.state_ == IslandState::Peek) &&
           !owner_.morph_from_signal_ && owner_.signal_phase_ == SignalPhase::Idle &&
           owner_.dock_hidden_ <= 0.0001f && !owner_.drag_out_active_;
}

HRESULT IslandMarquee::DrawCompositorLayers(Painter& painter) {
    CompositorSurface* surface = owner_.compositor_surface();
    if (surface == nullptr) {
        owner_.marquee_strip_running_ = false;
        return S_OK;
    }
    HRESULT result = S_OK;
    if (owner_.marquee_request_.visible) {
        result = owner_.marquee_.ApplyMarqueeStrip(painter);
    } else {
        surface->HideStrip();
        owner_.marquee_strip_running_ = false;
        // 提示结束本应接续冻结相位，但当前未进入稳定条带态（如自动收起）：放弃接续
        if (owner_.marquee_signal_resume_ && owner_.signal_phase_ == SignalPhase::Idle) {
            owner_.marquee_signal_resume_ = false;
        }
    }
    owner_.marquee_.UpdateMarqueePoll();
    return result;
}

HRESULT IslandMarquee::ApplyMarqueeStrip(Painter& painter) {
    CompositorSurface* surface = owner_.compositor_surface();
    if (surface == nullptr) {
        return S_OK;
    }
    const MarqueeStripRequest& request = owner_.marquee_request_;
    const unsigned dpi = owner_.dpi_ > 0 ? owner_.dpi_ : 96;
    const float dpi_value = static_cast<float>(dpi);
    const float scale = dpi_value / 96.0f;
    // 单份像素宽按 DIP×缩放取整，条带表面容纳三份同相内容：
    // 任意起播相位都能覆盖视口，循环回绕前后画面完全一致
    const MarqueeStripGeometry geometry = ComputeMarqueeStripGeometry(
        request.text_width, island_timing::kMarqueeSpeedDipPerSecond, island_timing::kMarqueeGapDip);
    const float cycle_units = geometry.cycle_dip;
    const int copy_px = std::max(1, static_cast<int>(std::lround(cycle_units * scale)));
    const int height_px =
        std::max(1, static_cast<int>(std::lround(request.height * scale)));
    const int width_px = copy_px * kMarqueeStripCopies;
    bool created = false;
    if (!surface->EnsureStripSurface(width_px, height_px, &created)) {
        // 条带表面分配失败属于条带后端失败：降级整窗回退，不升级为整窗设备重建
        surface->FailStrip();
        owner_.marquee_strip_running_ = false;
        return S_OK;
    }
    const float cycle_dip = static_cast<float>(copy_px) * 96.0f / dpi_value;
    const float strip_height_dip = static_cast<float>(height_px) * 96.0f / dpi_value;
    const bool title_changed = !owner_.marquee_content_valid_ ||
                               owner_.marquee_raster_title_ != request.title ||
                               owner_.marquee_raster_cycle_ != cycle_dip;
    const bool restart = !owner_.marquee_strip_running_ || created || title_changed;
    const bool content_dirty =
        created || title_changed || owner_.marquee_raster_width_ != request.text_width ||
        owner_.marquee_raster_height_ != request.height || owner_.marquee_raster_dpi_ != dpi ||
        !SameDrawColor(owner_.marquee_raster_color_, request.color);
    if (content_dirty) {
        ID2D1DeviceContext* context = nullptr;
        POINT offset{};
        const HRESULT begin = surface->BeginStripDraw(&context, &offset);
        if (FAILED(begin) || context == nullptr) {
            const HRESULT failure = FAILED(begin) ? begin : E_FAIL;
            surface->HideStrip();
            owner_.marquee_strip_running_ = false;
            if (IsDeviceLostResult(failure)) {
                return failure;
            }
            Log::Warn("条带绘制开始失败 hr=" + WideToUtf8(FormatHResult(failure)) +
                      "，回退整窗轮播");
            surface->FailStrip();
            return S_OK;
        }
        context->SetDpi(dpi_value, dpi_value);
        context->SetTransform(D2D1::Matrix3x2F::Translation(SurfaceOffsetToDip(offset.x, dpi),
                                                             SurfaceOffsetToDip(offset.y, dpi)));
        context->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
        context->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        const bool bound = painter.BeginFrame(context, owner_.graphics_.generation());
        if (bound) {
            // 三份同相内容：每份起点等于单份像素宽折算的 DIP，与动画位移严格闭合
            for (int copy = 0; copy < kMarqueeStripCopies; ++copy) {
                const float left = cycle_dip * static_cast<float>(copy);
                painter.DrawText(request.title, TextStyle::BodyStrong, request.color,
                                 {left, 0.0f, left + request.text_width, request.height},
                                 DWRITE_TEXT_ALIGNMENT_LEADING,
                                 DWRITE_PARAGRAPH_ALIGNMENT_FAR, false);
            }
        }
        context->Release();
        const HRESULT end = surface->EndStripDraw();
        if (!bound) {
            Log::Warn("条带绘制上下文绑定失败，回退整窗轮播");
            surface->FailStrip();
            owner_.marquee_strip_running_ = false;
            return S_OK;
        }
        if (FAILED(end)) {
            surface->HideStrip();
            owner_.marquee_strip_running_ = false;
            if (IsDeviceLostResult(end)) {
                return end;
            }
            Log::Warn("条带绘制提交失败 hr=" + WideToUtf8(FormatHResult(end)) +
                      "，回退整窗轮播");
            surface->FailStrip();
            return S_OK;
        }
        owner_.marquee_content_valid_ = true;
        owner_.marquee_raster_title_ = request.title;
        owner_.marquee_raster_width_ = request.text_width;
        owner_.marquee_raster_cycle_ = cycle_dip;
        owner_.marquee_raster_height_ = request.height;
        owner_.marquee_raster_dpi_ = dpi;
        owner_.marquee_raster_color_ = request.color;
    }
    float start_phase = 0.0f;
    if (restart && owner_.marquee_signal_resume_) {
        // 提示结束回到条带：从冻结相位接续，冻结期相位基准与合成器动画同源
        const double elapsed = std::max(0.0, AnimationClockSeconds() - owner_.marquee_started_);
        const double cycle_value = static_cast<double>(cycle_dip);
        if (cycle_value > 0.0) {
            start_phase = static_cast<float>(
                std::fmod(elapsed * island_timing::kMarqueeSpeedDipPerSecond, cycle_value));
            start_phase = std::clamp(start_phase, 0.0f, cycle_dip);
        }
    }
    CompositorStrip::Frame frame;
    frame.viewport_left = request.left;
    frame.viewport_top = request.top;
    frame.viewport_width = request.width;
    frame.viewport_height = request.height;
    frame.corner_radius = 0.0f;
    frame.fade_dip = PeekTitleFadeDip(request.width);
    frame.cycle_dip = cycle_dip;
    frame.strip_width_dip = cycle_dip * static_cast<float>(kMarqueeStripCopies);
    frame.strip_height_dip = strip_height_dip;
    frame.speed_dip_per_second = island_timing::kMarqueeSpeedDipPerSecond;
    frame.start_phase_dip = start_phase;
    frame.restart_animation = restart;
    if (surface->ApplyStrip(frame)) {
        if (restart) {
            const double now = AnimationClockSeconds();
            // 冻结相位基准与合成器起播同源：提示冻结直接按该基准取相位
            owner_.marquee_started_ =
                now - static_cast<double>(start_phase) /
                          static_cast<double>(island_timing::kMarqueeSpeedDipPerSecond);
            owner_.marquee_signal_resume_ = false;
            owner_.marquee_strip_running_ = true;
        }
    } else {
        // 条带应用失败（含 Apply 内部异常标记 Failed）：降级整窗回退，不升级为整窗设备重建
        surface->FailStrip();
        owner_.marquee_strip_running_ = false;
    }
    return S_OK;
}

void IslandMarquee::UpdateMarqueePoll() {
    CompositorSurface* surface = owner_.compositor_surface();
    const CompositorStrip::Load load =
        surface != nullptr ? surface->strip_load() : CompositorStrip::Load::Failed;
    if (load == CompositorStrip::Load::Pending) {
        if (!owner_.marquee_poll_armed_ && owner_.hwnd() != nullptr) {
            owner_.marquee_poll_armed_ = true;
            SetTimer(owner_.hwnd(), IslandWindow::kStripPollTimer, 20, nullptr);
        }
        return;
    }
    if (load == CompositorStrip::Load::Failed) {
        if (owner_.marquee_overflow_ && !owner_.frames_running()) {
            // 条带后端失败且本帧已走整窗回退路径：立即启动逐帧轮播，功能不降级
            owner_.StartFrames();
        } else if (!owner_.marquee_overflow_) {
            if (owner_.marquee_poll_armed_) {
                // 保留一拍定时器回投：下一次重绘切入整窗回退路径并启动帧循环
                return;
            }
            if (owner_.marquee_request_.visible && owner_.hwnd() != nullptr) {
                // 本帧刚登记条带请求但后端已失败：补发一拍定时器回投，
                // 下一次重绘改走整窗回退路径，避免标题停留在缺失状态
                owner_.marquee_poll_armed_ = true;
                SetTimer(owner_.hwnd(), IslandWindow::kStripPollTimer, 20, nullptr);
                return;
            }
        }
    }
    if (owner_.marquee_poll_armed_) {
        owner_.marquee_.StopMarqueePoll();
    }
}

void IslandMarquee::StopMarqueePoll() {
    if (owner_.marquee_poll_armed_ && owner_.hwnd() != nullptr) {
        KillTimer(owner_.hwnd(), IslandWindow::kStripPollTimer);
    }
    owner_.marquee_poll_armed_ = false;
}

void IslandMarquee::CompensateMarqueeFreeze(double now) {
    if (!owner_.signal_marquee_frozen_) {
        return;
    }
    const double paused = now - owner_.marquee_freeze_started_;
    if (paused > 0.0) {
        // 冻结期间相位停在冻结起点，恢复时把暂停时长补回起点以保持连续
        owner_.marquee_started_ += paused;
    }
    owner_.signal_marquee_frozen_ = false;
    owner_.marquee_freeze_started_ = 0.0;
}

void IslandMarquee::BeginFrame() {
    // 轮播需求只在本次绘制里由媒体条重新裁决，避免离开胶囊后仍占着帧循环
    owner_.marquee_overflow_ = false;
    // 条带请求每帧重新登记：本帧未显式登记即视为不显示条带
    owner_.marquee_request_ = {};
}

double IslandMarquee::FreezeStarted() const {
    return owner_.marquee_freeze_started_;
}

MarqueeDrawState IslandMarquee::RegisterFrameRequest(Painter& painter,
                                                     const std::wstring& title,
                                                     float text_left,
                                                     float text_span,
                                                     const RectF& title_band,
                                                     float content,
                                                     bool media,
                                                     bool freeze_marquee,
                                                     double frozen_clock) {
    if (!freeze_marquee && owner_.marquee_title_ != title) {
        // 曲目变化：重新测宽并从起点开始轮播，长标题循环展示
        owner_.marquee_title_ = title;
        owner_.marquee_text_width_ = painter.MeasureText(title, TextStyle::BodyStrong);
        owner_.marquee_started_ = AnimationClockSeconds();
    }
    const float measured_width =
        freeze_marquee && owner_.marquee_title_ != title
            ? painter.MeasureText(title, TextStyle::BodyStrong)
            : owner_.marquee_text_width_;
    const float cycle = measured_width + island_timing::kMarqueeGapDip;
    const double clock = freeze_marquee ? frozen_clock : AnimationClockSeconds();
    double elapsed = std::max(0.0, clock - owner_.marquee_started_);
    const bool overflow = AnimationsEnabled() && measured_width > text_span + 1.0f;
    const bool playing = media && owner_.content_controller_.DisplayPlaying();
    // 合成器条带路径：稳定形态下标题交给条带视觉滚动，形变/入场/提示等
    // 过渡期由整片路径绘制静态省略号，避免两套文字叠画与相位跳变
    const MarqueeBackend backend =
        freeze_marquee ? MarqueeBackend::Unavailable : owner_.marquee_.MarqueeBackendState();
    MarqueeDrawState state;
    state.measured_width = measured_width;
    state.cycle = cycle;
    state.elapsed = elapsed;
    if (backend != MarqueeBackend::Unavailable) {
        state.strip = true;
        const bool owns = MarqueeStripOwnsTitle(overflow, AnimationsEnabled(),
                                                owner_.marquee_.MarqueeStripStable(),
                                                backend == MarqueeBackend::Ready);
        state.strip_owns = owns;
        if (owns) {
            MarqueeStripRequest request;
            request.visible = true;
            request.title = title;
            request.text_width = measured_width;
            request.left = text_left;
            request.top = title_band.top;
            request.width = text_span;
            request.height = title_band.height();
            request.color = ScaleAlpha(owner_.island_.text_primary, content);
            owner_.marquee_request_ = std::move(request);
        }
    } else {
        // 整窗回退路径（合成器不可用或提示冻结快照）：保留逐帧轮播与整循环预算，
        // 播放期常驻滚动不设预算，非播放态按预算收敛避免长期逐帧重绘
        const bool scroll = MarqueeScrollAllowed(
            overflow, playing, elapsed, cycle, island_timing::kMarqueeCycleBudget);
        if (!freeze_marquee) {
            // 滚动状态由关变开时重新锚定起点：封面槽让位会改变可用带宽，
            // 不重锚的话位移会按标题首次出现的时刻取模，标题将从字符串中段开始滚动
            if (scroll && !owner_.marquee_scrolling_) {
                owner_.marquee_started_ = clock;
                elapsed = 0.0;
            }
            owner_.marquee_scrolling_ = scroll;
            // 壳体已收进屏幕顶端时不再推进轮播帧循环
            owner_.marquee_overflow_ = scroll && owner_.dock_hidden_ < 0.5f;
        }
        state.scroll = scroll;
        state.elapsed = elapsed;
    }
    return state;
}

void IslandMarquee::OnStripPollTimer() {
    // 条带效果工厂编译期间短轮询：解析完成后停表并刷新一次，
    // 让标题在条带滚动与整窗回退之间切换到位
    CompositorSurface* surface = owner_.compositor_surface();
    const bool pending = surface != nullptr &&
                         surface->strip_load() == CompositorStrip::Load::Pending;
    if (!pending) {
        owner_.marquee_.StopMarqueePoll();
    }
    owner_.Refresh();
}

}  // namespace gw
