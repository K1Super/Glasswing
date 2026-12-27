// 灵动岛绘制职责：外壳、三态内容、形变内容交接、页签与反馈提示。
// 交互几何只从 island_layout 读取，绘制层不自行推导命中区域。
#include "ui/island/island_renderer.h"
#include "ui/island/island_window.h"

#include "platform/media/media_source.h"
#include "platform/media/media_timeline.h"
#include "base/i18n/strings.h"
#include "base/win_util.h"
#include "ui/core/composition/composition_strip_math.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"
#include "ui/core/motion/spectrum_motion.h"
#include "ui/core/render/painter.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_clipboard_text.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>

namespace gw {
using namespace island_draw;

namespace {

constexpr float kTabIconSize = 18.0f;
constexpr float kTabLogoSize = 20.0f;
constexpr float kTabIconStroke = 1.2f;

float SmoothStep(float edge0, float edge1, float value) {
    if (!(edge1 > edge0)) {
        return value >= edge1 ? 1.0f : 0.0f;
    }
    const float unit = std::clamp((value - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return unit * unit * (3.0f - 2.0f * unit);
}

float Lerp(float from, float to, float unit) {
    return from + (to - from) * unit;
}

void DrawSignalTextLayers(Painter& painter,
                          const IslandPalette& island,
                          float content_width,
                          float content_height,
                          float pad,
                          const SignalText& prev_text,
                          float prev_title_alpha,
                          float prev_detail_alpha,
                          float prev_title_shift,
                          float prev_detail_shift,
                          const SignalText& text,
                          float title_alpha,
                          float detail_alpha,
                          float title_shift,
                          float detail_shift,
                          float alpha) {
    // 与常驻徽记同源锚点：提示与媒体内容切换时文案左轴不跳
    const float anchor = pad + 14.0f;
    const float title_left = anchor + 18.0f + 11.0f;
    const float content_right = pad + std::max(content_width, 0.0f);
    const float title_right = content_right - 28.0f;
    const float detail_left = title_left + 6.0f;
    if (!prev_text.title.empty() && prev_title_alpha * alpha > 0.004f) {
        const float shift = prev_title_shift * alpha;
        painter.DrawText(prev_text.title, TextStyle::BodyStrong,
                         ScaleAlpha(island.success, prev_title_alpha * alpha),
                         {title_left, pad + shift, title_right,
                          pad + content_height + shift},
                         DWRITE_TEXT_ALIGNMENT_TRAILING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
    if (!prev_text.detail.empty() && prev_detail_alpha * alpha > 0.004f) {
        const float shift = prev_detail_shift * alpha;
        painter.DrawText(prev_text.detail, TextStyle::Micro,
                         ScaleAlpha(island.text_tertiary, prev_detail_alpha * alpha),
                         {detail_left, pad + shift, content_right - 16.0f,
                          pad + content_height + shift},
                         DWRITE_TEXT_ALIGNMENT_TRAILING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
    if (!text.title.empty() && title_alpha * alpha > 0.004f) {
        const float shift = title_shift * alpha;
        painter.DrawText(text.title, TextStyle::BodyStrong,
                         ScaleAlpha(island.success, title_alpha * alpha),
                         {title_left, pad + shift, title_right,
                          pad + content_height + shift},
                         DWRITE_TEXT_ALIGNMENT_TRAILING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
    if (!text.detail.empty() && detail_alpha * alpha > 0.004f) {
        const float shift = detail_shift * alpha;
        painter.DrawText(text.detail, TextStyle::Micro,
                         ScaleAlpha(island.text_tertiary, detail_alpha * alpha),
                         {detail_left, pad + shift, content_right - 16.0f,
                          pad + content_height + shift},
                         DWRITE_TEXT_ALIGNMENT_TRAILING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
}

// G1 页签笔画图标：剪贴板为板夹轮廓加书写线，暂存为下沉箭头落入托盘。
void DrawClipboardTabIcon(Painter& painter, const D2D1_COLOR_F& color, const RectF& icon) {
    const float x = icon.left;
    const float y = icon.top;
    painter.StrokeRounded({x + 2.0f, y + 3.5f, x + 16.0f, y + 17.0f}, 2.5f, color,
                          kTabIconStroke);
    painter.FillRounded({x + 6.5f, y + 1.5f, x + 11.5f, y + 5.5f}, 1.5f, color);
    painter.DrawLine(x + 5.8f, y + 9.2f, x + 12.2f, y + 9.2f, color, kTabIconStroke);
    painter.DrawLine(x + 5.8f, y + 12.4f, x + 10.8f, y + 12.4f, color, kTabIconStroke);
}

void DrawStagingTabIcon(Painter& painter, const D2D1_COLOR_F& color, const RectF& icon) {
    const float x = icon.left;
    const float y = icon.top;
    painter.DrawLine(x + 9.0f, y + 2.0f, x + 9.0f, y + 7.4f, color, kTabIconStroke);
    painter.DrawLine(x + 5.6f, y + 4.0f, x + 9.0f, y + 7.4f, color, kTabIconStroke);
    painter.DrawLine(x + 12.4f, y + 4.0f, x + 9.0f, y + 7.4f, color, kTabIconStroke);
    painter.StrokeRounded({x + 2.5f, y + 10.0f, x + 15.5f, y + 16.5f}, 2.5f, color,
                          kTabIconStroke);
}

// 截图页签：取景框四角，纯笔画，不引入方形底色或装饰块。
void DrawScreenshotTabIcon(Painter& painter, const D2D1_COLOR_F& color, const RectF& icon) {
    const float x = icon.left;
    const float y = icon.top;
    constexpr float kArm = 4.0f;
    painter.DrawLine(x + 2.0f, y + 2.0f + kArm, x + 2.0f, y + 2.0f, color, kTabIconStroke);
    painter.DrawLine(x + 2.0f, y + 2.0f, x + 2.0f + kArm, y + 2.0f, color, kTabIconStroke);
    painter.DrawLine(x + 16.0f - kArm, y + 2.0f, x + 16.0f, y + 2.0f, color, kTabIconStroke);
    painter.DrawLine(x + 16.0f, y + 2.0f, x + 16.0f, y + 2.0f + kArm, color, kTabIconStroke);
    painter.DrawLine(x + 2.0f, y + 16.0f - kArm, x + 2.0f, y + 16.0f, color, kTabIconStroke);
    painter.DrawLine(x + 2.0f, y + 16.0f, x + 2.0f + kArm, y + 16.0f, color, kTabIconStroke);
    painter.DrawLine(x + 16.0f - kArm, y + 16.0f, x + 16.0f, y + 16.0f, color,
                     kTabIconStroke);
    painter.DrawLine(x + 16.0f, y + 16.0f - kArm, x + 16.0f, y + 16.0f, color,
                     kTabIconStroke);
}

}

void IslandRenderer::Draw(Painter& painter, float width_dip, float height_dip) {
    peers_.marquee->BeginFrame();
    // 壳体全程按完整形态绘制：入场时它正从屏幕顶部滑入，透明度只作用于内容
    peers_.renderer->DrawShell(painter, width_dip, height_dip);
    const EntrancePhases entrance = domains_.presentation.entrance_.Sample(AnimationClockSeconds());
    const RectF content_bounds{metric::kWindowPad, metric::kWindowPad,
                               std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                               std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    const bool layered =
        entrance.content < 0.999f && painter.PushOpacity(content_bounds, entrance.content);
    // 信号提示只在入场内容完全可见时绘制，交叉淡化全部使用逐元素透明度而非嵌套不透明度层
    if (domains_.signal.signal_phase_ != SignalPhase::Idle && domains_.presentation.state_ == IslandState::Compact && !domains_.presentation.morphing_ &&
        entrance.content >= 0.999f) {
        peers_.renderer->DrawSignal(painter);
    } else if (domains_.signal.morph_from_signal_ && domains_.presentation.morphing_) {
        if (peers_.renderer->IsPeekLadder()) {
            const double now = AnimationClockSeconds();
            const float elapsed = static_cast<float>(now - domains_.signal.signal_handoff_started_);
            const float compact_width = MetricsFor(IslandState::Compact).width;
            const float peek_width = MetricsFor(IslandState::Peek).width;
            const float t = PeekFormProgress(domains_.presentation.metrics_.width, compact_width, peek_width);
            peers_.renderer->DrawPeekMorph(painter, t, 0.0f,
                          SignalHandoffResidentAlpha(elapsed, domains_.signal.signal_snapshot_.resident_alpha),
                          1.0f, true, domains_.presentation.metrics_.width, true);
            peers_.renderer->DrawSignalTextOverlay(painter, domains_.signal.signal_snapshot_,
                                  SignalHandoffOverlayAlpha(elapsed));
        } else {
            const float outgoing = ContentOutAlpha(domains_.presentation.morph_t_);
            const float incoming = ContentInAlpha(domains_.presentation.morph_t_);
            if (outgoing > 0.004f) {
                peers_.renderer->DrawSignalSnapshot(painter, domains_.signal.signal_snapshot_, outgoing, true);
            }
            if (incoming > 0.004f) {
                peers_.renderer->DrawState(painter, IslandState::Expanded, incoming, true);
            }
        }
    } else if (peers_.renderer->IsPeekLadder()) {
        peers_.renderer->DrawPeekMorph(painter, peers_.renderer->PeekFormT(), 0.0f);
    } else if (domains_.presentation.morphing_ && domains_.presentation.from_state_ != domains_.presentation.to_state_) {
        const float outgoing = ContentOutAlpha(domains_.presentation.morph_t_);
        const float incoming = ContentInAlpha(domains_.presentation.morph_t_);
        // 旧内容退场与新内容入场在时间上分离，避免两个完整布局叠画产生重影
        if (outgoing > 0.004f) {
            peers_.renderer->DrawState(painter, domains_.presentation.from_state_, outgoing, false);
        }
        if (incoming > 0.004f) {
            peers_.renderer->DrawState(painter, domains_.presentation.to_state_, incoming, true);
        }
    } else {
        peers_.renderer->DrawState(painter, domains_.presentation.state_, 1.0f, false);
    }
    if (layered) {
        painter.PopOpacity();
    }
}

void IslandRenderer::DrawState(Painter& painter,
                             IslandState state,
                             float alpha,
                             bool incoming) {
    const IslandMetrics metrics = MetricsFor(state);
    // 入场内容从略低处回落、退场内容向上淡出，给几何变化一个方向
    const float y_offset = domains_.presentation.morphing_
                               ? (incoming ? (1.0f - alpha) * 6.0f : -(1.0f - alpha) * 4.0f)
                               : 0.0f;
    const RectF bounds{metric::kWindowPad, metric::kWindowPad,
                       std::max(metric::kWindowPad, domains_.presentation.metrics_.width - metric::kWindowPad),
                       std::max(metric::kWindowPad, domains_.presentation.metrics_.height - metric::kWindowPad)};
    const bool layered = alpha < 0.999f && painter.PushOpacity(bounds, alpha);
    if (state == IslandState::Expanded) {
        painter.SetOffset((domains_.presentation.metrics_.width - metrics.width) * 0.5f, y_offset);
        // 形变期间整体内容由外层不透明度层交接，页内回落位移不再叠加
        peers_.renderer->DrawExpanded(painter, !layered);
        painter.SetOffset(0.0f, 0.0f);
    } else {
        // DrawPeekMorph 自带速览坐标系的水平偏移，垂直方向沿用形变方向偏移
        peers_.renderer->DrawPeekMorph(painter, state == IslandState::Peek ? 1.0f : 0.0f, y_offset);
    }
    if (layered) {
        painter.PopOpacity();
    }
}

void IslandRenderer::DrawShell(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                        std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    // 与任务栏同款的透明玻璃，再压一层极淡中性烟灰：
    // 面板浮在任意应用窗口之上时轮廓与表面都必须成立。
    painter.FillRounded(content, domains_.presentation.metrics_.radius, domains_.appearance.island_.surface);
    if (domains_.appearance.island_.grain_alpha > 0.0f) {
        painter.FillGrain(content, domains_.presentation.metrics_.radius, domains_.appearance.island_.grain_color,
                          domains_.appearance.island_.grain_alpha);
    }
    if (domains_.appearance.island_.rim_glow.a > 0.0005f) {
        painter.DrawGlassRim(content, domains_.presentation.metrics_.radius, domains_.appearance.island_.rim_glow);
    }
    painter.DrawRoundedHairline(
        content, domains_.presentation.metrics_.radius,
        domains_.drop.drop_active_ && domains_.drop.drop_acceptable_ ? WithAlpha(domains_.appearance.island_.text_primary, 0.34f)
                                         : domains_.appearance.island_.border);
    const float inset = std::min(domains_.presentation.metrics_.radius, content.width() * 0.5f);
    if (domains_.appearance.island_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + inset, content.bottom - 0.5f,
                         content.right - inset, content.bottom - 0.5f,
                         domains_.appearance.island_.inner_shade, 1.0f);
    }
}

bool IslandRenderer::IsPeekLadder() const {
    if (domains_.presentation.state_ != IslandState::Compact && domains_.presentation.state_ != IslandState::Peek) {
        return false;
    }
    if (!domains_.presentation.morphing_) {
        return true;
    }
    const auto ladder = [](IslandState value) {
        return value == IslandState::Compact || value == IslandState::Peek;
    };
    return ladder(domains_.presentation.from_state_) && ladder(domains_.presentation.to_state_);
}

float IslandRenderer::PeekFormT() const {
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const float span = peek.width - compact.width;
    if (!(span > 0.0f)) {
        return domains_.presentation.state_ == IslandState::Peek ? 1.0f : 0.0f;
    }
    return std::clamp((domains_.presentation.metrics_.width - compact.width) / span, 0.0f, 1.0f);
}

bool IslandRenderer::DrawStaticMarquee(Painter& painter, const std::wstring& title,
                                       const PeekMediaLayout& layout, float opacity) {
    return DrawStaticMarqueeTitle(painter, title, peers_.marquee->StaticTitleWidth(),
                                  peers_.marquee->StaticCycleDip(),
                                  peers_.marquee->PresentationPhaseDip(AnimationClockSeconds()),
                                  layout, opacity, kMarqueeStripCopies);
}

bool IslandRenderer::DrawStaticMarqueeTitle(Painter& painter, const std::wstring& title,
                                            float text_width, float cycle_dip, float phase_dip,
                                            const PeekMediaLayout& layout, float opacity,
                                            int copies) {
    if (!(text_width > 0.0f) || !(cycle_dip > 0.0f) || copies <= 0) {
        return false;
    }
    const float fade = PeekTitleFadeDip(layout.marquee.width());
    if (!painter.PushHorizontalFade(layout.marquee, fade, fade)) {
        return false;
    }
    const D2D1_COLOR_F color =
        ScaleAlpha(domains_.appearance.island_.text_primary, opacity);
    for (int copy = 0; copy < copies; ++copy) {
        const float left = layout.marquee.left + layout.marquee_lead - phase_dip +
                           cycle_dip * static_cast<float>(copy);
        painter.DrawText(title, TextStyle::BodyStrong, color,
                         {left, layout.marquee.top, left + text_width, layout.marquee.bottom},
                         DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
    }
    painter.PopHorizontalFade();
    return true;
}

void IslandRenderer::DrawPeekMorph(Painter& painter, float t, float y_offset,
                                 float content_alpha, float brand_alpha, bool draw_brand,
                                 float layout_width, bool freeze_marquee) {
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const float unit = std::clamp(t, 0.0f, 1.0f);
    const float resolved_layout_width = layout_width >= 0.0f ? layout_width : domains_.presentation.metrics_.width;
    const float content = std::clamp(content_alpha, 0.0f, 1.0f);
    const float presence = domains_.media.presence_;
    const float media_alpha =
        MediaPresenceAlpha(presence, domains_.media.presence_handoff_) * content;
    const float ambient_alpha = AmbientPresenceAlpha(presence) * content;
    const MediaSnapshot* snapshot = peers_.content_controller->MediaDisplay();
    const MediaSnapshot* previous = peers_.content_controller->MediaSwapPrevious();
    const float swap = domains_.media.content_swap_;
    const bool swap_active = previous != nullptr && swap < 0.999f;
    const float swap_out = MediaSwapOutAlpha(swap);
    const float swap_in = MediaSwapInAlpha(swap);
    const bool draw_media = snapshot != nullptr && media_alpha > 0.004f;
    const bool art_crossfade =
        swap_active && snapshot != nullptr && previous->artwork != nullptr &&
        snapshot->artwork != nullptr && previous->artwork->id != snapshot->artwork->id;
    const float center_y = metric::kWindowPad + domains_.presentation.metrics_.height * 0.5f;

    // 身份槽：有封面时封面接管徽记位置，无封面或媒体退场时回落为品牌徽记。
    // 两者在同一锚点交叉淡化，槽位几何恒定，标题左轴不随封面出现/消失移动；
    // 提示层接管身份（draw_brand=false）时只让位徽记，封面仍按媒体相位连续淡出，
    // 提示徽记叠加其上，槽位内容不出现瞬间硬切
    painter.SetOffset(0.0f, y_offset);
    {
        const PeekBrandLayout brand = ComputePeekBrandLayout(unit);
        const float slot_top = center_y - brand.size * 0.5f;
        const RectF slot{brand.x, slot_top, brand.x + brand.size, slot_top + brand.size};
        const float span = std::clamp(domains_.media.artwork_span_, 0.0f, 1.0f);
        const ImageRef* cover =
            snapshot != nullptr && snapshot->artwork != nullptr ? &snapshot->artwork : nullptr;
        const ImageRef* previous_cover =
            previous != nullptr && previous->artwork != nullptr ? &previous->artwork : nullptr;
        // 封面覆盖率：媒体在场 × 封面接管进度；媒体退场或封面缺失时徽记自然回场
        const bool cover_present = cover != nullptr || (swap_active && previous_cover != nullptr);
        const float cover_alpha = cover_present ? media_alpha * span : 0.0f;
        const float logo_alpha = brand_alpha * (1.0f - cover_alpha);
        if (draw_brand && logo_alpha > 0.004f) {
            painter.DrawLogo(brand.x, slot_top, brand.size, logo_alpha,
                             domains_.presentation.logo_motion_.energy());
        }
        if (cover_alpha > 0.004f) {
            // 封面圆角按槽位等比：18dip 槽位约 5dip，与系统圆角方块观感一致
            const float radius = brand.size * 0.28f;
            if (art_crossfade) {
                painter.DrawImage(*previous_cover, slot, cover_alpha * swap_out, radius);
                painter.DrawImage(*cover, slot, cover_alpha * swap_in, radius);
            } else if (cover != nullptr) {
                painter.DrawImage(*cover, slot, cover_alpha, radius);
            } else {
                // 新曲暂无封面：旧封面随封面接管进度收束淡出，徽记同步回场
                painter.DrawImage(*previous_cover, slot, cover_alpha * swap_out, radius);
            }
        }
    }

    // 环境内容围绕壳体中心收合；媒体条固定左对齐。两族各用自己的坐标轴，
    // 在场交接期间可以同时存在而不互相推挤。
    const float ambient_offset = (resolved_layout_width - peek.width) * 0.5f;
    if (ambient_alpha > 0.004f) {
        painter.SetOffset(ambient_offset, y_offset);
        // 胶囊右端刻度先退场，给速览内容让出空间
        const float ticks = 1.0f - SmoothStep(0.0f, 0.28f, unit);
        if (ticks > 0.01f) {
            const D2D1_COLOR_F color =
                ScaleAlpha(domains_.appearance.island_.text_primary,
                           0.30f * ticks * ambient_alpha);
            const float dots_x = metric::kWindowPad + compact.width - 16.0f +
                                 (peek.width - compact.width) * 0.5f;
            for (int i = -1; i <= 1; ++i) {
                const float x = dots_x + static_cast<float>(i) * 4.0f;
                painter.FillRect({x, center_y - 0.5f, x + 1.0f, center_y + 0.5f}, color);
            }
        }
    }

    if (draw_media) {
        painter.SetOffset(0.0f, y_offset);
        // 媒体条几何全部来自纯函数：身份槽接管徽记位置，标题左轴与封面无关
        const PeekMediaLayout media_layout = ComputePeekMediaLayout(
            unit, resolved_layout_width, domains_.presentation.metrics_.height);

        // 标题由内容控制器按快照与语言缓存，绘制层只读，避免逐帧清洗与字符串分配
        const std::wstring& title = peers_.content_controller->DisplayTitle();
        // 形变交叉淡化：标题在胶囊放不下、速览放得下时，滚动副本随标题带变宽
        // 淡出，起点完整标题淡入；副本与完整标题各自使用自己的相位策略，
        // 溢出翻转那一帧不会从滚动中间位置跳回起点
        PeekMorphTitleAlphas title_alphas{};
        const bool ladder_morph =
            domains_.presentation.morphing_ && !freeze_marquee && IsPeekLadder();
        if (ladder_morph && !swap_active) {
            const PeekMediaLayout compact_layout = ComputePeekMediaLayout(
                0.0f, compact.width, domains_.presentation.metrics_.height);
            const PeekMediaLayout peek_layout = ComputePeekMediaLayout(
                1.0f, peek.width, domains_.presentation.metrics_.height);
            title_alphas = ComputePeekMorphTitleAlphas(
                painter.MeasureText(title, TextStyle::BodyStrong),
                media_layout.title.width(), compact_layout.title.width(),
                peek_layout.title.width());
        }
        const bool settling = ladder_morph && !swap_active && title_alphas.settling;
        // 出现/换曲期间冻结条带：标题由相位一致的静态回落呈现，收敛后条带
        // 从冻结相位接续；退场期间条带继续承载，以视口不透明度整体淡出
        const bool presence_appearing =
            domains_.media.presence_target_ > 0.5f && presence < 0.999f;
        const bool strip_frozen = freeze_marquee || swap_active || presence_appearing;
        const bool strip_owns = peers_.marquee->RegisterFrameRequest(
            painter, title, media_layout.marquee, media_layout.marquee_lead,
            media_layout.title.width(), content, strip_frozen, media_alpha, settling);
        if (!strip_owns && domains_.presentation.dock_hidden_ < kDockTitleHiddenProgress) {
            // 条带未接管时优先按同一相位绘制静态回落：形变、自动收起、
            // 入场退场都不会把标题拉回起点，呈现方式切换不跳字。
            // 完全收进边缘条后标题不可见，不再为屏外内容创建淡出层。
            bool drawn = false;
            if (settling && media_alpha > 0.004f) {
                const float text_width = peers_.marquee->StaticTitleWidth();
                const float cycle_dip = peers_.marquee->StaticCycleDip();
                const float phase_dip =
                    peers_.marquee->PresentationPhaseDip(AnimationClockSeconds());
                if (title_alphas.scroll > 0.004f &&
                    peers_.marquee->PhaseAwareTitleReady(
                        title, media_layout.title.width(), media_layout.marquee.width(),
                        true)) {
                    drawn = DrawStaticMarqueeTitle(
                        painter, title, text_width, cycle_dip, phase_dip, media_layout,
                        media_alpha * title_alphas.scroll, kMarqueeStripCopies);
                }
                if (title_alphas.full > 0.004f) {
                    const bool full_drawn = DrawStaticMarqueeTitle(
                        painter, title, text_width, cycle_dip, 0.0f, media_layout,
                        media_alpha * title_alphas.full, 1);
                    drawn = drawn || full_drawn;
                }
            } else if (!swap_active && media_alpha > 0.004f &&
                       peers_.marquee->PhaseAwareTitleReady(
                           title, media_layout.title.width(), media_layout.marquee.width(),
                           false)) {
                drawn = DrawStaticMarquee(painter, title, media_layout, media_alpha);
            }
            bool swap_drawn = false;
            if (!settling && swap_active && media_alpha > 0.004f) {
                const std::wstring& previous_title =
                    peers_.content_controller->SwapPreviousTitle();
                if (peers_.marquee->PhaseAwareTitleReady(
                        previous_title, media_layout.title.width(),
                        media_layout.marquee.width(), false)) {
                    const unsigned dpi =
                        host_.monitor_dpi() > 0 ? host_.monitor_dpi() : 96;
                    const float old_width =
                        painter.MeasureText(previous_title, TextStyle::BodyStrong);
                    const float new_width =
                        painter.MeasureText(title, TextStyle::BodyStrong);
                    const float old_cycle = QuantizeMarqueeCycleDip(
                        old_width + metric::kIslandMarqueeGapDip, dpi);
                    const float new_cycle = QuantizeMarqueeCycleDip(
                        new_width + metric::kIslandMarqueeGapDip, dpi);
                    const float old_phase = peers_.marquee->PresentationPhaseDip(
                        AnimationClockSeconds());
                    // 旧标题从冻结相位退场，新标题从起点入场，交叉淡化不改变各自位置；
                    // 旧标题仍溢出时保留重复副本，避免宽视口下副本瞬间消失
                    if (DrawStaticMarqueeTitle(
                            painter, previous_title, old_width, old_cycle, old_phase,
                            media_layout, media_alpha * swap_out,
                            MarqueeTitleOverflows(old_width, media_layout.title.width())
                                ? kMarqueeStripCopies
                                : 1)) {
                        swap_drawn = true;
                    }
                    if (DrawStaticMarqueeTitle(painter, title, new_width, new_cycle,
                                               0.0f, media_layout,
                                               media_alpha * swap_in, 1)) {
                        swap_drawn = true;
                    }
                }
            }
            if (!drawn && !swap_drawn) {
                const std::wstring& previous_title =
                    peers_.content_controller->SwapPreviousTitle();
                const bool title_changed = swap_active && previous_title != title;
                if (title_changed) {
                    painter.DrawText(previous_title, TextStyle::BodyStrong,
                                     ScaleAlpha(domains_.appearance.island_.text_primary,
                                                media_alpha * swap_out),
                                     media_layout.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                    painter.DrawText(title, TextStyle::BodyStrong,
                                     ScaleAlpha(domains_.appearance.island_.text_primary,
                                                media_alpha * swap_in),
                                     media_layout.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                } else if (media_alpha > 0.004f) {
                    painter.DrawText(title, TextStyle::BodyStrong,
                                     ScaleAlpha(domains_.appearance.island_.text_primary, media_alpha),
                                     media_layout.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                }
            }
        }

        const float subtitle_base = SmoothStep(0.45f, 0.95f, unit);
        if (subtitle_base * media_alpha > 0.01f) {
            const std::wstring artist =
                MediaSecondaryLabel(snapshot->artist, snapshot->source_app);
            const bool artist_changed =
                swap_active &&
                MediaSecondaryLabel(previous->artist, previous->source_app) != artist;
            if (artist_changed) {
                painter.DrawText(MediaSecondaryLabel(previous->artist, previous->source_app),
                                 TextStyle::Micro,
                                 ScaleAlpha(domains_.appearance.island_.text_tertiary,
                                            subtitle_base * media_alpha * swap_out),
                                 media_layout.subtitle, DWRITE_TEXT_ALIGNMENT_LEADING,
                                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
                painter.DrawText(artist, TextStyle::Micro,
                                 ScaleAlpha(domains_.appearance.island_.text_tertiary,
                                            subtitle_base * media_alpha * swap_in),
                                 media_layout.subtitle, DWRITE_TEXT_ALIGNMENT_LEADING,
                                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            } else {
                painter.DrawText(artist, TextStyle::Micro,
                                 ScaleAlpha(domains_.appearance.island_.text_tertiary,
                                            subtitle_base * media_alpha),
                                 media_layout.subtitle, DWRITE_TEXT_ALIGNMENT_LEADING,
                                 DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            }
        }

        // 胶囊右端只保留频谱指示：播放跳动、暂停静止。
        // 淡出必须早于圆形按钮入场（0.35），否则频谱与三角会同时挂在同一侧
        const float glyph = (1.0f - SmoothStep(0.08f, 0.28f, unit)) * media_alpha;
        if (glyph > 0.01f) {
            peers_.renderer->DrawSpectrumIndicator(
                painter, media_layout.indicator,
                peers_.content_controller->DisplayPlayingVisual(), 0.9f * glyph, 1.22f);
        }

        // 播放键在右侧随宽度展开后出现，尺寸一并生长，避免突然出现一个完整圆
        const float play = SmoothStep(0.35f, 0.90f, unit);
        if (play > 0.01f && media_alpha > 0.004f) {
            const RectF& final_play = media_layout.play_button;
            const float play_center_x = (final_play.left + final_play.right) * 0.5f;
            const bool pressed = peers_.input->IsPressed(IslandHit{IslandHit::Kind::PeekPlay, -1, true});
            const float play_hover = domains_.gesture.hover_.Alpha(11);
            D2D1_COLOR_F fill = domains_.appearance.island_.fill;
            if (pressed) {
                fill = domains_.appearance.island_.fill_strong;
            } else if (play_hover > 0.01f) {
                fill = MixColor(domains_.appearance.island_.fill,
                                domains_.appearance.island_.fill_strong, play_hover);
            }
            const float radius = Lerp(11.0f, 16.0f, play);
            painter.FillGlassEllipse(play_center_x, center_y, radius, radius, fill,
                                     domains_.appearance.island_.chip,
                                     play * media_alpha);
            // 完整控制键沿用三角/双竖线：这是可点击的播放控制，语义必须明确
            peers_.renderer->DrawPlayGlyph(
                painter, final_play, peers_.content_controller->DisplayPlayingVisual(),
                ScaleAlpha(snapshot->can_toggle
                               ? domains_.appearance.island_.text_primary
                               : WithAlpha(domains_.appearance.island_.text_tertiary, 0.6f),
                           play * media_alpha),
                Lerp(0.6f, 0.85f, play));
        }

        // 极简进度线：只在速览展开后出现，常驻胶囊不显示进度；
        // 时长未知（直播或元数据缺失）时不画假进度，只保留标题与播放态
        const MediaProgressSemantics progress = ResolveMediaProgress(
            snapshot->duration_seconds > 0.0, snapshot->can_seek);
        const float line = SmoothStep(0.30f, 0.75f, unit) * media_alpha;
        if (line > 0.01f && progress.track_visible) {
            const double duration = snapshot->duration_seconds;
            const double position = peers_.content_controller->DisplayPosition();
            const float fraction =
                static_cast<float>(std::clamp(position / duration, 0.0, 1.0));
            const float bar_left = media_layout.progress.left;
            const float bar_right = media_layout.progress.right;
            const float bar_y = media_layout.progress.top;
            if (bar_right - bar_left > 4.0f) {
                painter.FillRounded({bar_left, bar_y, bar_right, bar_y + 1.5f}, 0.75f,
                                    ScaleAlpha(domains_.appearance.island_.text_primary,
                                               0.16f * line));
                const float fill_right = bar_left + (bar_right - bar_left) * fraction;
                if (fraction > 0.0f && fill_right - bar_left > 0.75f) {
                    painter.FillRounded({bar_left, bar_y, fill_right, bar_y + 1.5f},
                                        0.75f,
                                        ScaleAlpha(domains_.appearance.island_.text_primary,
                                                   0.86f * line));
                }
            }
        }
    }

    // 无媒体或退场淡出期：环境文案按互补曲线回场，与媒体条不叠画
    if (ambient_alpha > 0.004f) {
        painter.SetOffset(ambient_offset, y_offset);
        std::wstring headline;
        std::wstring meta;
        if (!services_.staging.items().empty()) {
            headline = FileDisplayName(services_.staging.items().front());
            meta = i18n::Text(i18n::StringId::StagingHeader);
        } else if (!services_.clipboard.entries().empty()) {
            const ClipEntry& entry = services_.clipboard.entries().front();
            headline = island_draw::ClipboardRowPrimaryText(entry);
            std::wstring kind;
            switch (entry.kind) {
                case ClipKind::Text:
                    kind = i18n::Text(i18n::StringId::ClipKindText);
                    break;
                case ClipKind::Image:
                    kind = i18n::Text(i18n::StringId::ClipKindImage);
                    break;
                case ClipKind::Files:
                    kind = i18n::Text(i18n::StringId::ClipKindFiles);
                    break;
            }
            meta = std::wstring(i18n::Text(i18n::StringId::ClipboardRecentHeader)) + L" · " +
                   kind + L" · " + FormatClock(entry.timestamp_ms);
        } else if (!services_.screenshots.entries().empty()) {
            // 截图文件夹来源不会进入剪贴板历史：速览仍需有可见的最近截图
            const ScreenshotEntry& entry = services_.screenshots.entries().front();
            headline = std::wstring(i18n::Text(i18n::StringId::ScreenshotHeadlinePrefix)) +
                       L" " + FormatClock(entry.meta.captured_ms);
            meta = std::wstring(i18n::Text(i18n::StringId::ScreenshotRecentHeader)) + L" · " +
                   (entry.meta.source == ScreenshotSource::Folder
                        ? i18n::Text(i18n::StringId::ScreenshotSourceFolder)
                        : i18n::Text(i18n::StringId::ScreenshotSourceSystem));
        } else {
            headline = kAppName;
            meta = i18n::Text(i18n::StringId::IslandNothingRecent);
        }
        if (headline.empty()) {
            headline = kAppName;
        }

        const float text = SmoothStep(0.24f, 0.78f, unit) * ambient_alpha;
        if (text > 0.01f) {
            const float text_left = metric::kWindowPad + 48.0f;
            const float text_right = metric::kWindowPad + peek.width - 16.0f;
            painter.DrawText(meta, TextStyle::Micro,
                             ScaleAlpha(domains_.appearance.island_.text_tertiary, text),
                             {text_left, center_y - 18.0f, text_right, center_y - 4.0f},
                             DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            painter.DrawText(headline, TextStyle::BodyStrong,
                             ScaleAlpha(domains_.appearance.island_.text_primary, text),
                             {text_left, center_y - 4.0f, text_right, center_y + 18.0f},
                             DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        }
    }
    painter.SetOffset(0.0f, 0.0f);
}

void IslandRenderer::DrawSignal(Painter& painter) {
    const double now = AnimationClockSeconds();
    const bool animate = AnimationsEnabled();
    const float pad = metric::kWindowPad;
    const float content_width = domains_.presentation.metrics_.width;
    const float content_height = domains_.presentation.metrics_.height;
    const PeekBrandLayout brand = ComputePeekBrandLayout(0.0f);
    if (domains_.signal.signal_phase_ == SignalPhase::Waking) {
        // 唤醒下滑途中只显示常驻胶囊内容，文案尚未入场
        peers_.renderer->DrawPeekMorph(painter, 0.0f, 0.0f, 1.0f, 1.0f, false, content_width, false);
        const float center_y = pad + content_height * 0.5f;
        painter.DrawLogo(brand.x, center_y - brand.size * 0.5f, brand.size, 1.0f,
                         domains_.presentation.logo_motion_.energy());
        return;
    }
    SignalFrame frame;
    SignalText prev_text;
    SignalText text;
    if (domains_.signal.signal_phase_ == SignalPhase::Exiting) {
        frame = SampleSignalExit(static_cast<float>(now - domains_.signal.signal_exit_started_),
                                 domains_.signal.signal_exit_start_, animate);
        prev_text = domains_.signal.signal_prev_text_;
        text = domains_.signal.signal_text_;
    } else {
        frame = SampleSignalActive(peers_.signal_presenter->SignalActiveInputAt(now));
        prev_text = domains_.signal.signal_prev_text_;
        text = domains_.signal.signal_text_;
    }
    if (frame.resident_alpha > 0.004f) {
        peers_.renderer->DrawPeekMorph(painter, 0.0f, 0.0f, frame.resident_alpha, 1.0f, false,
                      content_width, true);
    }
    const float center_y = pad + content_height * 0.5f;
    painter.DrawLogo(brand.x, center_y - brand.size * 0.5f, brand.size, 1.0f,
                     domains_.presentation.logo_motion_.energy());
    DrawSignalTextLayers(painter, domains_.appearance.island_, content_width, content_height, pad,
                         prev_text, frame.prev_title_alpha, frame.prev_detail_alpha,
                         frame.prev_title_shift, frame.prev_detail_shift, text,
                         frame.title_alpha, frame.detail_alpha, frame.title_shift,
                         frame.detail_shift, 1.0f);
}

void IslandRenderer::DrawSignalTextOverlay(Painter& painter,
                                         const SignalSnapshot& snapshot,
                                         float alpha) {
    if (alpha <= 0.004f || snapshot.layout_width <= 0.0f) {
        return;
    }
    DrawSignalTextLayers(painter, domains_.appearance.island_, snapshot.layout_width,
                         domains_.presentation.metrics_.height, metric::kWindowPad,
                         snapshot.prev_text,
                         snapshot.prev_title_alpha, snapshot.prev_detail_alpha,
                         snapshot.prev_title_shift, snapshot.prev_detail_shift,
                         snapshot.text, snapshot.title_alpha, snapshot.detail_alpha,
                         snapshot.title_shift, snapshot.detail_shift, alpha);
}

void IslandRenderer::DrawSignalSnapshot(Painter& painter,
                                      const SignalSnapshot& snapshot,
                                      float alpha,
                                      bool include_brand) {
    if (alpha <= 0.004f || snapshot.layout_width <= 0.0f) {
        return;
    }
    if (snapshot.resident_alpha > 0.004f) {
        peers_.renderer->DrawPeekMorph(painter, 0.0f, 0.0f, snapshot.resident_alpha * alpha, 1.0f, false,
                      snapshot.layout_width, true);
    }
    if (include_brand) {
        const PeekBrandLayout brand = ComputePeekBrandLayout(0.0f);
        const float center_y = metric::kWindowPad + domains_.presentation.metrics_.height * 0.5f;
        painter.DrawLogo(brand.x, center_y - brand.size * 0.5f, brand.size, alpha,
                         domains_.presentation.logo_motion_.energy());
    }
    DrawSignalTextLayers(painter, domains_.appearance.island_, snapshot.layout_width, domains_.presentation.metrics_.height,
                         metric::kWindowPad, snapshot.prev_text,
                         snapshot.prev_title_alpha, snapshot.prev_detail_alpha,
                         snapshot.prev_title_shift, snapshot.prev_detail_shift,
                         snapshot.text, snapshot.title_alpha, snapshot.detail_alpha,
                         snapshot.title_shift, snapshot.detail_shift, alpha);
}

void IslandRenderer::DrawExpanded(Painter& painter, bool allow_tab_transition) {
    const IslandMetrics metrics = MetricsFor(IslandState::Expanded);
    const IslandLayout layout = ComputeLayout(
        IslandState::Expanded, domains_.content.tab_, metrics.width, metrics.height,
        static_cast<int>(services_.staging.items().size()));
    peers_.renderer->DrawHeader(painter, layout);

    // 切页时新内容从下方 6dip 回落到位。使用整体矩形位移而不是不透明度层，
    // 这样列表的圆角裁剪层不会与不透明度层嵌套。
    float rise = 0.0f;
    if (allow_tab_transition && domains_.content.tab_transition_active_) {
        const float unit = motion::EaseOutCubic(motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - domains_.content.tab_transition_started_),
            island_timing::kTabTransitionSeconds));
        rise = (1.0f - unit) * 6.0f;
    }
    if (rise > 0.01f) {
        painter.SetOffset(0.0f, rise);
    }
    switch (domains_.content.tab_) {
        case IslandTab::Media:
            peers_.content_renderer->DrawMedia(painter, layout);
            break;
        case IslandTab::Screenshots:
            peers_.content_renderer->DrawScreenshots(painter, layout);
            break;
        case IslandTab::Clipboard:
            peers_.content_renderer->DrawClipboard(painter, layout);
            break;
        case IslandTab::Files:
            peers_.content_renderer->DrawFiles(painter, layout);
            break;
    }
    if (rise > 0.01f) {
        painter.SetOffset(0.0f, 0.0f);
    }
}

void IslandRenderer::DrawHeader(Painter& painter, const IslandLayout& layout) {
    // G1 展开态导航：四枚图标页签，媒体页使用品牌徽记，其余三页使用笔画图标。
    for (int i = 0; i < kIslandTabCount; ++i) {
        const bool selected = static_cast<int>(domains_.content.tab_) == i;
        const bool pressed = peers_.input->IsPressed(IslandHit{IslandHit::Kind::Tab, i, true});
        const float hover_alpha = domains_.gesture.hover_.Alpha(1 + i);
        const RectF& button = layout.tab[i];
        if (i == static_cast<int>(IslandTab::Media)) {
            // 与任务栏品牌区一致：不绘制悬停 / 选中 / 按压底色，交互反馈全部由徽记动效承担
            const float logo_left = button.left + (button.width() - kTabLogoSize) * 0.5f;
            const float logo_top = button.top + (button.height() - kTabLogoSize) * 0.5f;
            painter.DrawLogo(logo_left, logo_top, kTabLogoSize, 1.0f, domains_.presentation.logo_motion_.energy());
            continue;
        }
        if (selected || pressed) {
            painter.FillGlassChip(button, 9.0f, domains_.appearance.island_.fill_strong, domains_.appearance.island_.chip);
        } else if (hover_alpha > 0.01f) {
            painter.FillGlassChip(button, 9.0f, domains_.appearance.island_.fill, domains_.appearance.island_.chip,
                                  hover_alpha);
        }
        const float emphasis = std::max(selected ? 1.0f : 0.0f, hover_alpha * 0.55f);
        const D2D1_COLOR_F color =
            MixColor(domains_.appearance.island_.text_secondary, domains_.appearance.island_.text_primary, emphasis);
        const RectF icon{button.left + (button.width() - kTabIconSize) * 0.5f,
                         button.top + (button.height() - kTabIconSize) * 0.5f,
                         button.left + (button.width() + kTabIconSize) * 0.5f,
                         button.top + (button.height() + kTabIconSize) * 0.5f};
        switch (static_cast<IslandTab>(i)) {
            case IslandTab::Screenshots:
                DrawScreenshotTabIcon(painter, color, icon);
                break;
            case IslandTab::Clipboard:
                DrawClipboardTabIcon(painter, color, icon);
                break;
            case IslandTab::Files:
                DrawStagingTabIcon(painter, color, icon);
                break;
            case IslandTab::Media:
                break;
        }
    }

    peers_.renderer->DrawToast(painter, layout);
}

void IslandRenderer::DrawToast(Painter& painter, const IslandLayout& layout) {
    const float alpha = peers_.feedback->ToastAlpha();
    if (alpha <= 0.01f || domains_.feedback.toast_text_.empty()) {
        return;
    }
    // G1 状态提示：导航右侧的纯文字反馈，不使用额外浮层。
    const RectF area{layout.segmented.right + 8.0f, layout.header.top,
                     layout.content.right - 14.0f, layout.header.bottom};
    if (area.width() < 24.0f) {
        return;
    }
    const D2D1_COLOR_F color = domains_.feedback.toast_success_ ? domains_.appearance.island_.success : domains_.appearance.island_.text_secondary;
    painter.DrawText(domains_.feedback.toast_text_, TextStyle::Caption, ScaleAlpha(color, alpha), area,
                     DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                     true);
}

void IslandRenderer::DrawEmptyMedia(Painter& painter, const IslandLayout& layout, float alpha) {
    if (alpha <= 0.004f) {
        return;
    }
    const float center_x = (layout.list.left + layout.list.right) * 0.5f;
    const float center_y = layout.list.top + layout.list.height() * 0.42f;
    painter.DrawBrandMark(center_x - 15.0f, center_y - 34.0f, 30.0f, 0.85f * alpha);
    painter.DrawText(i18n::Text(i18n::StringId::MediaIdleTitle), TextStyle::BodyStrong,
                     ScaleAlpha(domains_.appearance.island_.text_primary, alpha),
                     {layout.list.left, center_y + 4.0f, layout.list.right,
                      center_y + 26.0f},
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    painter.DrawText(i18n::Text(i18n::StringId::MediaIdleHint), TextStyle::Micro,
                     ScaleAlpha(domains_.appearance.island_.text_tertiary, alpha),
                     {layout.list.left, center_y + 26.0f, layout.list.right,
                      center_y + 44.0f},
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void IslandRenderer::DrawSpectrumIndicator(Painter& painter,
                                          const RectF& rect,
                                          bool playing,
                                          float alpha,
                                          float scale) {
    if (alpha <= 0.001f) {
        return;
    }
    // 跳动能量由内容控制按真实播放态同步；尚未对齐时按调用方声明取整档。
    // 能量为 0 时各条收敛成一枚圆点，为 1 时按模型自由跳动，
    // 中间值即点阵与频谱之间的连续生长。
    const float energy = domains_.media.play_visual_valid_
                             ? std::clamp(domains_.media.play_visual_, 0.0f, 1.0f)
                             : (playing ? 1.0f : 0.0f);

    constexpr float kPeakShare = 11.0f;
    constexpr float kTotalShare = 15.0f;
    // 待机墨量：停播时点阵沉为低调圆点，播放时回到满档，
    // 静态与动态不仅是形状差异，存在感也截然不同
    constexpr float kRestInk = 0.78f;
    // 条顶提亮：每根条顶端向 crest 混合出高光端，与底端基底色构成纵向渐变；
    // 深浅极性由主题令牌决定，浅色材质的 crest 是下沉色
    constexpr float kCrestShare = 0.42f;
    // 待机提亮：能量归零时点阵在基底色上向 crest 大幅抬升，收敛成近乎白色的光点；
    // 播放展开过程中连续退回饱和基色，点与条之间不出现颜色跳变
    constexpr float kDotLift = 0.65f;
    // 播放态底高：模型谷值不会让某根条缩到接近消失，避免出现"残缺"的断点观感
    constexpr float kLiveFloor = 0.22f;
    constexpr int kBars = motion::kSpectrumBars;
    // 条宽与间隔等宽：五条在固定总宽内均分，单条足够纤细且相邻点之间
    // 仍留出一个点径的空隙；半径保持在一个物理像素以上，圆角端帽不会被抹平
    constexpr float kThicknessShare = 0.1111f;
    constexpr float kGapShare =
        (1.0f - kThicknessShare * static_cast<float>(kBars)) / static_cast<float>(kBars - 1);

    const float unit = std::clamp(scale, 0.4f, 2.0f);
    const float total = kTotalShare * unit;
    const float thickness = std::max(1.6f, total * kThicknessShare);
    const float gap = total * kGapShare;
    const float peak = kPeakShare * unit;
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float left = cx - total * 0.5f;

    float heights[kBars]{};
    const int sampled = motion::SampleSpectrumBars(AnimationClockSeconds(), kBars, heights);
    const float span = motion::kSpectrumCrest - motion::kSpectrumTrough;
    const IslandPalette& island = domains_.appearance.island_;
    const float ink =
        std::clamp(alpha, 0.0f, 1.0f) * (kRestInk + (1.0f - kRestInk) * energy);
    const float radius = thickness * 0.5f;
    for (int index = 0; index < sampled; ++index) {
        const float norm =
            span > 0.0f ? std::clamp((heights[index] - motion::kSpectrumTrough) / span, 0.0f, 1.0f)
                        : 0.5f;
        // 播放态保留两成底高：任何一根都不会缩成残点，五条始终是完整笔形；
        // 能量为 0 时才收成正圆，点阵横排待机
        const float shaped = kLiveFloor + (1.0f - kLiveFloor) * norm;
        const float height = thickness + (peak - thickness) * shaped * energy;
        const float bar_left = left + static_cast<float>(index) * (thickness + gap);
        const float top = cy - height * 0.5f;
        const float bottom = cy + height * 0.5f;
        // 五条合起来是一条完整色带：按条序从 lead 插值到 tail，
        // 顶端再向 crest 混合；底端随能量回落向 crest 抬升，待机点因此保持亮白
        const float slot =
            kBars > 1 ? static_cast<float>(index) / static_cast<float>(kBars - 1) : 0.0f;
        const D2D1_COLOR_F base = MixColor(island.spectrum_lead, island.spectrum_tail, slot);
        const D2D1_COLOR_F crest = MixColor(base, island.spectrum_crest, kCrestShare);
        const D2D1_COLOR_F foot =
            MixColor(base, island.spectrum_crest, kDotLift * (1.0f - energy));
        painter.FillGradientPin({bar_left, top, bar_left + thickness, bottom}, radius,
                                ScaleAlpha(crest, ink), ScaleAlpha(foot, ink));
    }
}

void IslandRenderer::DrawPlayGlyph(Painter& painter,
                                   const RectF& rect,
                                   bool playing,
                                   const D2D1_COLOR_F& color,
                                   float scale) {
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    if (playing) {
        const float width = std::max(2.5f, 3.0f * scale);
        const float height = std::max(8.0f, 11.0f * scale);
        painter.FillRounded({cx - width - 1.5f, cy - height * 0.5f, cx - 1.5f,
                             cy + height * 0.5f},
                            width * 0.5f, color);
        painter.FillRounded({cx + 1.5f, cy - height * 0.5f, cx + width + 1.5f,
                             cy + height * 0.5f},
                            width * 0.5f, color);
        return;
    }
    const float size = std::max(8.0f, 12.0f * scale);
    painter.FillTriangle(cx - size * 0.35f, cy - size * 0.5f, cx - size * 0.35f,
                         cy + size * 0.5f, cx + size * 0.62f, cy, color);
}

void IslandRenderer::DrawSkipGlyph(Painter& painter,
                                 const RectF& rect,
                                 bool forward,
                                 const D2D1_COLOR_F& color) {
    const float cx = (rect.left + rect.right) * 0.5f;
    const float cy = (rect.top + rect.bottom) * 0.5f;
    const float direction = forward ? 1.0f : -1.0f;
    painter.FillTriangle(cx - direction * 5.0f, cy - 5.0f, cx - direction * 5.0f, cy + 5.0f,
                         cx + direction * 3.0f, cy, color);
    painter.FillRounded({cx + direction * 4.0f - 1.0f, cy - 5.0f,
                         cx + direction * 4.0f + 1.0f, cy + 5.0f},
                        1.0f, color);
}

}  // namespace gw
