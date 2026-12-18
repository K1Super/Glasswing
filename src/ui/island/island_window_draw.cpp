// 灵动岛绘制职责：外壳、三态内容、形变内容交接、页签与反馈提示。
// 交互几何只从 island_layout 读取，绘制层不自行推导命中区域。
#include "ui/island/island_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/core/motion.h"
#include "ui/core/painter.h"
#include "ui/island/island_draw_util.h"

#include <algorithm>
#include <cmath>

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
                          bool media,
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
    const float anchor = media ? pad + 14.0f : pad + 12.0f;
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

}  // namespace

void IslandWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    // 轮播需求只在本次绘制里由媒体条重新裁决，避免离开胶囊后仍占着帧循环
    marquee_overflow_ = false;
    // 壳体全程按完整形态绘制：入场时它正从屏幕顶部滑入，透明度只作用于内容
    DrawShell(painter, width_dip, height_dip);
    const EntrancePhases entrance = entrance_.Sample(AnimationClockSeconds());
    const RectF content_bounds{metric::kWindowPad, metric::kWindowPad,
                               std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                               std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    const bool layered =
        entrance.content < 0.999f && painter.PushOpacity(content_bounds, entrance.content);
    // 信号提示只在入场内容完全可见时绘制，交叉淡化全部使用逐元素透明度而非嵌套不透明度层
    if (signal_phase_ != SignalPhase::Idle && state_ == IslandState::Compact && !morphing_ &&
        entrance.content >= 0.999f) {
        DrawSignal(painter);
    } else if (morph_from_signal_ && morphing_) {
        if (IsPeekLadder()) {
            const double now = AnimationClockSeconds();
            const float elapsed = static_cast<float>(now - signal_handoff_started_);
            const float compact_width = MetricsFor(IslandState::Compact).width;
            const float peek_width = MetricsFor(IslandState::Peek).width;
            const float t = PeekFormProgress(metrics_.width, compact_width, peek_width);
            DrawPeekMorph(painter, t, 0.0f,
                          SignalHandoffResidentAlpha(elapsed, signal_snapshot_.resident_alpha),
                          1.0f, true, metrics_.width, true, marquee_freeze_started_);
            DrawSignalTextOverlay(painter, signal_snapshot_,
                                  SignalHandoffOverlayAlpha(elapsed));
        } else {
            const float outgoing = ContentOutAlpha(morph_t_);
            const float incoming = ContentInAlpha(morph_t_);
            if (outgoing > 0.004f) {
                DrawSignalSnapshot(painter, signal_snapshot_, outgoing, true);
            }
            if (incoming > 0.004f) {
                DrawState(painter, IslandState::Expanded, incoming, true);
            }
        }
    } else if (IsPeekLadder()) {
        DrawPeekMorph(painter, PeekFormT(), 0.0f);
    } else if (morphing_ && from_state_ != to_state_) {
        const float outgoing = ContentOutAlpha(morph_t_);
        const float incoming = ContentInAlpha(morph_t_);
        // 旧内容退场与新内容入场在时间上分离，避免两个完整布局叠画产生重影
        if (outgoing > 0.004f) {
            DrawState(painter, from_state_, outgoing, false);
        }
        if (incoming > 0.004f) {
            DrawState(painter, to_state_, incoming, true);
        }
    } else {
        DrawState(painter, state_, 1.0f, false);
    }
    if (layered) {
        painter.PopOpacity();
    }
}

void IslandWindow::DrawState(Painter& painter,
                             IslandState state,
                             float alpha,
                             bool incoming) {
    const IslandMetrics metrics = MetricsFor(state);
    // 入场内容从略低处回落、退场内容向上淡出，给几何变化一个方向
    const float y_offset = morphing_
                               ? (incoming ? (1.0f - alpha) * 6.0f : -(1.0f - alpha) * 4.0f)
                               : 0.0f;
    const RectF bounds{metric::kWindowPad, metric::kWindowPad,
                       std::max(metric::kWindowPad, metrics_.width - metric::kWindowPad),
                       std::max(metric::kWindowPad, metrics_.height - metric::kWindowPad)};
    const bool layered = alpha < 0.999f && painter.PushOpacity(bounds, alpha);
    if (state == IslandState::Expanded) {
        painter.SetOffset((metrics_.width - metrics.width) * 0.5f, y_offset);
        // 形变期间整体内容由外层不透明度层交接，页内回落位移不再叠加
        DrawExpanded(painter, !layered);
        painter.SetOffset(0.0f, 0.0f);
    } else {
        // DrawPeekMorph 自带速览坐标系的水平偏移，垂直方向沿用形变方向偏移
        DrawPeekMorph(painter, state == IslandState::Peek ? 1.0f : 0.0f, y_offset);
    }
    if (layered) {
        painter.PopOpacity();
    }
}

void IslandWindow::DrawShell(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                        std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    // 与任务栏同款的透明玻璃，再压一层极淡中性烟灰：
    // 面板浮在任意应用窗口之上时轮廓与表面都必须成立。
    painter.FillRounded(content, metrics_.radius, island_.surface);
    if (island_.grain_alpha > 0.0f) {
        painter.FillGrain(content, metrics_.radius, island_.grain_color,
                          island_.grain_alpha);
    }
    painter.DrawRoundedHairline(
        content, metrics_.radius,
        drop_active_ && drop_acceptable_ ? WithAlpha(island_.text_primary, 0.34f)
                                         : island_.border);
    const float inset = std::min(metrics_.radius, content.width() * 0.5f);
    if (island_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + inset, content.bottom - 0.5f,
                         content.right - inset, content.bottom - 0.5f,
                         island_.inner_shade, 1.0f);
    }
}

bool IslandWindow::IsPeekLadder() const {
    if (state_ != IslandState::Compact && state_ != IslandState::Peek) {
        return false;
    }
    if (!morphing_) {
        return true;
    }
    const auto ladder = [](IslandState value) {
        return value == IslandState::Compact || value == IslandState::Peek;
    };
    return ladder(from_state_) && ladder(to_state_);
}

float IslandWindow::PeekFormT() const {
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const float span = peek.width - compact.width;
    if (!(span > 0.0f)) {
        return state_ == IslandState::Peek ? 1.0f : 0.0f;
    }
    return std::clamp((metrics_.width - compact.width) / span, 0.0f, 1.0f);
}

void IslandWindow::DrawPeekMorph(Painter& painter, float t, float y_offset,
                                 float content_alpha, float brand_alpha, bool draw_brand,
                                 float layout_width, bool freeze_marquee, double frozen_clock) {
    const bool media = MediaPresent();
    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    const IslandMetrics peek = MetricsFor(IslandState::Peek);
    const float unit = std::clamp(t, 0.0f, 1.0f);
    const float resolved_layout_width = layout_width >= 0.0f ? layout_width : metrics_.width;
    const float content = std::clamp(content_alpha, 0.0f, 1.0f);
    // 媒体常驻胶囊与速览共用左对齐坐标系：宽度增长只是揭示更多内容，
    // 不存在第二套布局参与叠画；无媒体时胶囊内容仍围绕壳体中心连续收合。
    const float x_offset = media ? 0.0f : (resolved_layout_width - peek.width) * 0.5f;
    painter.SetOffset(x_offset, y_offset);

    const float center_y = metric::kWindowPad + metrics_.height * 0.5f;
    const float brand_x =
        media ? metric::kWindowPad + 14.0f
              : Lerp(metric::kWindowPad + 12.0f + (peek.width - compact.width) * 0.5f,
                     metric::kWindowPad + 14.0f, unit);
    const float brand_size = Lerp(18.0f, 20.0f, unit);
    // 品牌始终以当前壳体中心对齐，形变过程中不会相对表面上下漂移
    const float brand_y = center_y - brand_size * 0.5f;
    if (draw_brand) {
        painter.DrawLogo(brand_x, brand_y, brand_size, brand_alpha, logo_motion_.energy());
    }

    if (!media) {
        // 胶囊右端刻度先退场，给速览内容让出空间
        const float ticks = 1.0f - SmoothStep(0.0f, 0.28f, unit);
        if (ticks > 0.01f && content > 0.004f) {
            const D2D1_COLOR_F color =
                ScaleAlpha(island_.text_primary, 0.30f * ticks * content);
            const float dots_x = metric::kWindowPad + compact.width - 16.0f +
                                 (peek.width - compact.width) * 0.5f;
            for (int i = -1; i <= 1; ++i) {
                const float x = dots_x + static_cast<float>(i) * 4.0f;
                painter.FillRect({x, center_y - 0.5f, x + 1.0f, center_y + 0.5f}, color);
            }
        }
    }

    const MediaSnapshot* snapshot = MediaNow();
    if (media && snapshot != nullptr) {
        // 封面：常驻时与品牌徽记同尺寸，速览时生长到 34dip
        const float art_center_x =
            Lerp(metric::kWindowPad + 45.0f, metric::kWindowPad + 65.0f, unit);
        const float art_size = Lerp(18.0f, 34.0f, unit);
        const float art_radius = Lerp(5.0f, 9.0f, unit);
        const RectF art_rect{art_center_x - art_size * 0.5f, center_y - art_size * 0.5f,
                             art_center_x + art_size * 0.5f, center_y + art_size * 0.5f};
        if (snapshot->artwork) {
            painter.DrawImage(snapshot->artwork, art_rect, content, art_radius);
        } else {
            painter.FillRounded(art_rect, art_radius, ScaleAlpha(island_.fill, content));
            if (art_size > 26.0f) {
                painter.DrawBrandMark(art_rect.left + art_size * 0.23f,
                                      art_rect.top + art_size * 0.23f, art_size * 0.54f,
                                      0.55f * content);
            }
        }

        // 曲目：胶囊里单行显示，速览时标题上移、艺术家与完整播放键进入
        const float text_left =
            Lerp(metric::kWindowPad + 64.0f, metric::kWindowPad + 92.0f, unit);
        const float text_right =
            std::min(metric::kWindowPad + peek.width - 58.0f,
                     metric::kWindowPad + resolved_layout_width - 28.0f);
        const float text_span = std::max(8.0f, text_right - text_left);
        const float title_top = center_y - Lerp(9.0f, 18.0f, unit);
        const float title_bottom = center_y + Lerp(9.0f, 0.0f, unit);
        const std::wstring title =
            snapshot->title.empty() ? L"未知曲目" : snapshot->title;
        if (!freeze_marquee && marquee_title_ != title) {
            // 曲目变化：重新测宽并从起点开始轮播，长标题循环展示
            marquee_title_ = title;
            marquee_text_width_ = painter.MeasureText(title, TextStyle::BodyStrong);
            marquee_started_ = AnimationClockSeconds();
        }
        const float measured_width =
            freeze_marquee && marquee_title_ != title
                ? painter.MeasureText(title, TextStyle::BodyStrong)
                : marquee_text_width_;
        const bool scroll = AnimationsEnabled() && measured_width > text_span + 1.0f;
        if (!freeze_marquee) {
            // 壳体已收进屏幕顶端时不再推进轮播帧循环
            marquee_overflow_ = scroll && dock_hidden_ < 0.5f;
        }
        if (scroll) {
            const float cycle = measured_width + 28.0f;
            const double clock = freeze_marquee ? frozen_clock : AnimationClockSeconds();
            const float travelled = static_cast<float>(std::fmod(
                std::max(0.0, clock - marquee_started_) * 26.0, cycle));
            const float draw_x = text_left - travelled;
            if (painter.PushAxisClip({text_left, title_top, text_left + text_span,
                                      title_bottom})) {
                for (int copy = 0; copy < 2; ++copy) {
                    const float left = draw_x + cycle * static_cast<float>(copy);
                    painter.DrawText(title, TextStyle::BodyStrong,
                                     ScaleAlpha(island_.text_primary, content),
                                     {left, title_top, left + measured_width, title_bottom},
                                     DWRITE_TEXT_ALIGNMENT_LEADING,
                                     DWRITE_PARAGRAPH_ALIGNMENT_FAR, false);
                }
                painter.PopAxisClip();
            }
        } else {
            painter.DrawText(title, TextStyle::BodyStrong,
                             ScaleAlpha(island_.text_primary, content),
                             {text_left, title_top, text_left + text_span, title_bottom},
                             DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_FAR, true);
        }
        const float subtitle = SmoothStep(0.45f, 0.95f, unit) * content;
        if (subtitle > 0.01f) {
            painter.DrawText(snapshot->artist.empty() ? L"系统媒体" : snapshot->artist,
                             TextStyle::Micro, ScaleAlpha(island_.text_tertiary, subtitle),
                             {text_left, center_y, text_left + text_span, center_y + 14.0f},
                             DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
        }

        // 胶囊右端只保留一枚播放态指示，随速览展开让位给完整播放键
        const float glyph = 1.0f - SmoothStep(0.18f, 0.52f, unit);
        if (glyph > 0.01f) {
            const float glyph_center = metric::kWindowPad + resolved_layout_width - 14.0f;
            DrawPlayGlyph(painter,
                          {glyph_center - 8.0f, center_y - 8.0f, glyph_center + 8.0f,
                           center_y + 8.0f},
                          DisplayPlaying(),
                          ScaleAlpha(island_.text_secondary, 0.9f * glyph * content), 0.62f);
        }

        // 播放键在右侧随宽度展开后出现，尺寸一并生长，避免突然出现一个完整圆
        const float play = SmoothStep(0.35f, 0.90f, unit);
        if (play > 0.01f) {
            const RectF final_play = HoverPlayButton(peek);
            const float center_x = (final_play.left + final_play.right) * 0.5f;
            const bool pressed = IsPressed(IslandHit{IslandHit::Kind::PeekPlay, -1, true});
            const float play_hover = hover_.Alpha(11);
            D2D1_COLOR_F fill = island_.fill;
            if (pressed) {
                fill = island_.fill_strong;
            } else if (play_hover > 0.01f) {
                fill = MixColor(island_.fill, island_.fill_strong, play_hover);
            }
            const float radius = Lerp(11.0f, 16.0f, play);
            painter.FillEllipse(center_x, center_y, radius, radius,
                                ScaleAlpha(fill, play * content));
            DrawPlayGlyph(
                painter, final_play, DisplayPlaying(),
                ScaleAlpha(snapshot->can_toggle
                               ? island_.text_primary
                               : WithAlpha(island_.text_tertiary, 0.6f),
                           play * content),
                Lerp(0.6f, 0.85f, play));
        }

        // 极简进度线：只在速览展开后出现，常驻胶囊不显示进度
        const float line = SmoothStep(0.30f, 0.75f, unit);
        if (line > 0.01f) {
            const double duration = snapshot->duration_seconds;
            const double position = DisplayPosition();
            const float fraction =
                duration > 0.0
                    ? static_cast<float>(std::clamp(position / duration, 0.0, 1.0))
                    : 0.0f;
            const float bar_left = metric::kWindowPad + 16.0f;
            const float bar_right =
                std::min(metric::kWindowPad + peek.width - 16.0f,
                         metric::kWindowPad + resolved_layout_width - 16.0f);
            const float bar_y = metric::kWindowPad + metrics_.height - 4.5f;
            if (bar_right - bar_left > 4.0f) {
                painter.FillRounded({bar_left, bar_y, bar_right, bar_y + 1.5f}, 0.75f,
                                    ScaleAlpha(island_.text_primary, 0.16f * line * content));
                const float fill_right = bar_left + (bar_right - bar_left) * fraction;
                if (fraction > 0.0f && fill_right - bar_left > 0.75f) {
                    painter.FillRounded({bar_left, bar_y, fill_right, bar_y + 1.5f},
                                        0.75f,
                                        ScaleAlpha(island_.text_primary,
                                                   0.86f * line * content));
                }
            }
        }
        painter.SetOffset(0.0f, 0.0f);
        return;
    }

    // 无媒体：不使用前置图标，改为“类型标签 + 内容”的纯文字预览
    std::wstring headline;
    std::wstring meta;
    if (!staging_.items().empty()) {
        headline = FileDisplayName(staging_.items().front());
        meta = L"暂存文件";
    } else if (!clipboard_.entries().empty()) {
        const ClipEntry& entry = clipboard_.entries().front();
        headline = entry.preview;
        std::wstring kind;
        switch (entry.kind) {
            case ClipKind::Text:
                kind = L"文本";
                break;
            case ClipKind::Image:
                kind = L"图片";
                break;
            case ClipKind::Files:
                kind = L"文件";
                break;
        }
        meta = L"最近复制 · " + kind + L" · " + FormatClock(entry.timestamp_ms);
    } else if (!screenshots_.entries().empty()) {
        // 截图文件夹来源不会进入剪贴板历史：速览仍需有可见的最近截图
        const ScreenshotEntry& entry = screenshots_.entries().front();
        headline = L"截图 " + FormatClock(entry.meta.captured_ms);
        meta = entry.meta.source == ScreenshotSource::Folder ? L"最近截图 · 截图文件夹"
                                                             : L"最近截图 · 系统截图";
    } else {
        headline = kAppName;
        meta = L"暂无最近内容";
    }
    if (headline.empty()) {
        headline = kAppName;
    }

    const float text = SmoothStep(0.24f, 0.78f, unit) * content;
    if (text > 0.01f) {
        const float text_left = metric::kWindowPad + 48.0f;
        const float text_right = metric::kWindowPad + peek.width - 16.0f;
        painter.DrawText(meta, TextStyle::Micro,
                         ScaleAlpha(island_.text_tertiary, text),
                         {text_left, center_y - 18.0f, text_right, center_y - 4.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        painter.DrawText(headline, TextStyle::BodyStrong,
                         ScaleAlpha(island_.text_primary, text),
                         {text_left, center_y - 4.0f, text_right, center_y + 18.0f},
                         DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    }
    painter.SetOffset(0.0f, 0.0f);
}

void IslandWindow::DrawSignal(Painter& painter) {
    const double now = AnimationClockSeconds();
    const bool animate = AnimationsEnabled();
    const bool media = MediaPresent();
    const float pad = metric::kWindowPad;
    const float content_width = metrics_.width;
    const float content_height = metrics_.height;
    if (signal_phase_ == SignalPhase::Waking) {
        // 唤醒下滑途中只显示常驻胶囊内容，文案尚未入场
        DrawPeekMorph(painter, 0.0f, 0.0f, 1.0f, 1.0f, false, content_width, false, 0.0);
        const float anchor_x = media ? pad + 14.0f : pad + 12.0f;
        const float center_y = pad + content_height * 0.5f;
        painter.DrawLogo(anchor_x, center_y - 9.0f, 18.0f, 1.0f, logo_motion_.energy());
        return;
    }
    SignalFrame frame;
    SignalText prev_text;
    SignalText text;
    if (signal_phase_ == SignalPhase::Exiting) {
        frame = SampleSignalExit(static_cast<float>(now - signal_exit_started_),
                                 signal_exit_start_, animate);
        prev_text = signal_prev_text_;
        text = signal_text_;
    } else {
        frame = SampleSignalActive(SignalActiveInputAt(now));
        prev_text = signal_prev_text_;
        text = signal_text_;
    }
    if (frame.resident_alpha > 0.004f) {
        DrawPeekMorph(painter, 0.0f, 0.0f, frame.resident_alpha, 1.0f, false,
                      content_width, true, marquee_freeze_started_);
    }
    const float anchor_x = media ? pad + 14.0f : pad + 12.0f;
    const float center_y = pad + content_height * 0.5f;
    painter.DrawLogo(anchor_x, center_y - 9.0f, 18.0f, 1.0f, logo_motion_.energy());
    DrawSignalTextLayers(painter, island_, media, content_width, content_height, pad,
                         prev_text, frame.prev_title_alpha, frame.prev_detail_alpha,
                         frame.prev_title_shift, frame.prev_detail_shift, text,
                         frame.title_alpha, frame.detail_alpha, frame.title_shift,
                         frame.detail_shift, 1.0f);
}

void IslandWindow::DrawSignalTextOverlay(Painter& painter,
                                         const SignalSnapshot& snapshot,
                                         float alpha) {
    if (alpha <= 0.004f || snapshot.layout_width <= 0.0f) {
        return;
    }
    DrawSignalTextLayers(painter, island_, MediaPresent(), snapshot.layout_width,
                         metrics_.height, metric::kWindowPad, snapshot.prev_text,
                         snapshot.prev_title_alpha, snapshot.prev_detail_alpha,
                         snapshot.prev_title_shift, snapshot.prev_detail_shift,
                         snapshot.text, snapshot.title_alpha, snapshot.detail_alpha,
                         snapshot.title_shift, snapshot.detail_shift, alpha);
}

void IslandWindow::DrawSignalSnapshot(Painter& painter,
                                      const SignalSnapshot& snapshot,
                                      float alpha,
                                      bool include_brand) {
    if (alpha <= 0.004f || snapshot.layout_width <= 0.0f) {
        return;
    }
    const bool media = MediaPresent();
    if (snapshot.resident_alpha > 0.004f) {
        DrawPeekMorph(painter, 0.0f, 0.0f, snapshot.resident_alpha * alpha, 1.0f, false,
                      snapshot.layout_width, true, marquee_freeze_started_);
    }
    if (include_brand) {
        const float anchor_x = media ? metric::kWindowPad + 14.0f : metric::kWindowPad + 12.0f;
        const float center_y = metric::kWindowPad + metrics_.height * 0.5f;
        painter.DrawLogo(anchor_x, center_y - 9.0f, 18.0f, alpha, logo_motion_.energy());
    }
    DrawSignalTextLayers(painter, island_, media, snapshot.layout_width, metrics_.height,
                         metric::kWindowPad, snapshot.prev_text,
                         snapshot.prev_title_alpha, snapshot.prev_detail_alpha,
                         snapshot.prev_title_shift, snapshot.prev_detail_shift,
                         snapshot.text, snapshot.title_alpha, snapshot.detail_alpha,
                         snapshot.title_shift, snapshot.detail_shift, alpha);
}

void IslandWindow::DrawExpanded(Painter& painter, bool allow_tab_transition) {
    const IslandMetrics metrics = MetricsFor(IslandState::Expanded);
    const IslandLayout layout = ComputeLayout(
        IslandState::Expanded, tab_, metrics.width, metrics.height,
        static_cast<int>(staging_.items().size()));
    DrawHeader(painter, layout);

    // 切页时新内容从下方 6dip 回落到位。使用整体矩形位移而不是不透明度层，
    // 这样列表的圆角裁剪层不会与不透明度层嵌套。
    float rise = 0.0f;
    if (allow_tab_transition && tab_transition_active_) {
        const float unit = motion::EaseOutCubic(motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - tab_transition_started_),
            island_timing::kTabTransitionSeconds));
        rise = (1.0f - unit) * 6.0f;
    }
    if (rise > 0.01f) {
        painter.SetOffset(0.0f, rise);
    }
    switch (tab_) {
        case IslandTab::Media:
            DrawMedia(painter, layout);
            break;
        case IslandTab::Screenshots:
            DrawScreenshots(painter, layout);
            break;
        case IslandTab::Clipboard:
            DrawClipboard(painter, layout);
            break;
        case IslandTab::Files:
            DrawFiles(painter, layout);
            break;
    }
    if (rise > 0.01f) {
        painter.SetOffset(0.0f, 0.0f);
    }
}

void IslandWindow::DrawHeader(Painter& painter, const IslandLayout& layout) {
    // G1 展开态导航：四枚图标页签，媒体页使用品牌徽记，其余三页使用笔画图标。
    for (int i = 0; i < kIslandTabCount; ++i) {
        const bool selected = static_cast<int>(tab_) == i;
        const bool pressed = IsPressed(IslandHit{IslandHit::Kind::Tab, i, true});
        const float hover_alpha = hover_.Alpha(1 + i);
        const RectF& button = layout.tab[i];
        if (i == static_cast<int>(IslandTab::Media)) {
            // 与任务栏品牌区一致：不绘制悬停 / 选中 / 按压底色，交互反馈全部由徽记动效承担
            const float logo_left = button.left + (button.width() - kTabLogoSize) * 0.5f;
            const float logo_top = button.top + (button.height() - kTabLogoSize) * 0.5f;
            painter.DrawLogo(logo_left, logo_top, kTabLogoSize, 1.0f, logo_motion_.energy());
            continue;
        }
        if (selected || pressed) {
            painter.FillRounded(button, 9.0f, island_.fill_strong);
        } else if (hover_alpha > 0.01f) {
            painter.FillRounded(button, 9.0f, ScaleAlpha(island_.fill, hover_alpha));
        }
        const float emphasis = std::max(selected ? 1.0f : 0.0f, hover_alpha * 0.55f);
        const D2D1_COLOR_F color =
            MixColor(island_.text_secondary, island_.text_primary, emphasis);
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

    DrawToast(painter, layout);
}

void IslandWindow::DrawToast(Painter& painter, const IslandLayout& layout) {
    const float alpha = ToastAlpha();
    if (alpha <= 0.01f || toast_text_.empty()) {
        return;
    }
    // G1 状态提示：导航右侧的纯文字反馈，不使用额外浮层。
    const RectF area{layout.segmented.right + 8.0f, layout.header.top,
                     layout.content.right - 14.0f, layout.header.bottom};
    if (area.width() < 24.0f) {
        return;
    }
    const D2D1_COLOR_F color = toast_success_ ? island_.success : island_.text_secondary;
    painter.DrawText(toast_text_, TextStyle::Caption, ScaleAlpha(color, alpha), area,
                     DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                     true);
}

void IslandWindow::DrawEmptyMedia(Painter& painter, const IslandLayout& layout) {
    const float center_x = (layout.list.left + layout.list.right) * 0.5f;
    const float center_y = layout.list.top + layout.list.height() * 0.42f;
    painter.DrawBrandMark(center_x - 15.0f, center_y - 34.0f, 30.0f, 0.85f);
    painter.DrawText(L"未在播放", TextStyle::BodyStrong, island_.text_primary,
                     {layout.list.left, center_y + 4.0f, layout.list.right,
                      center_y + 26.0f},
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    painter.DrawText(L"播放媒体后，这里会显示曲目与进度", TextStyle::Micro,
                     island_.text_tertiary,
                     {layout.list.left, center_y + 26.0f, layout.list.right,
                      center_y + 44.0f},
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void IslandWindow::DrawPlayGlyph(Painter& painter,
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

void IslandWindow::DrawSkipGlyph(Painter& painter,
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
