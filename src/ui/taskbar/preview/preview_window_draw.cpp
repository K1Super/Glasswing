#include "ui/taskbar/preview/preview_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/render/painter.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

D2D1_COLOR_F ScaleAlpha(const D2D1_COLOR_F& color, float factor) {
    return D2D1_COLOR_F{color.r, color.g, color.b,
                        std::clamp(color.a * factor, 0.0f, 1.0f)};
}

// 悬停时发丝边向高对比白过渡，避免引入额外的语义色
D2D1_COLOR_F MixColor(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to, float unit) {
    const float t = std::clamp(unit, 0.0f, 1.0f);
    return D2D1_COLOR_F{from.r + (to.r - from.r) * t, from.g + (to.g - from.g) * t,
                        from.b + (to.b - from.b) * t, from.a + (to.a - from.a) * t};
}

}  // namespace

void PreviewWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    DrawGlass(painter, width_dip, height_dip);
    DrawCards(painter);
}

void PreviewWindow::DrawGlass(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                        std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    painter.FillRounded(content, metric::kPreviewRadius, palette_.glass_overlay);
    if (palette_.grain_alpha > 0.0f) {
        painter.FillGrain(content, metric::kPreviewRadius, palette_.grain_color,
                          palette_.grain_alpha);
    }
    if (palette_.rim_glow.a > 0.0005f) {
        painter.DrawGlassRim(content, metric::kPreviewRadius, palette_.rim_glow);
    }
    painter.DrawRoundedHairline(content, metric::kPreviewRadius, palette_.glass_border);
    if (palette_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + metric::kPreviewRadius, content.bottom - 0.5f,
                         content.right - metric::kPreviewRadius, content.bottom - 0.5f,
                         palette_.inner_shade, 1.0f);
    }
}

void PreviewWindow::DrawCards(Painter& painter) {
    marquee_active_ = false;
    const double now = AnimationClockSeconds();
    for (const auto& card : layout_.cards) {
        if (card.window_index < 0 ||
            card.window_index >= static_cast<int>(windows_.size())) {
            continue;
        }
        const float hover = hover_.Alpha(card.window_index + 1);

        // 卡片材质：缩略图宿主使用同源底色，缩略图尚未就绪或不可用时
        // 都由这块材质接管，不会露出玻璃或桌面
        painter.FillRounded(card.well, 0.0f, palette_.well);

        // 缩略图由独立宿主叠加；发丝边画在画面区外侧，保证画面比例不被内缩改变
        const D2D1_COLOR_F border =
            MixColor(palette_.glass_border,
                     ScaleAlpha(palette_.text_primary, 0.34f), hover);
        const RectF border_rect{card.well.left - 1.0f, card.well.top - 1.0f,
                                card.well.right + 1.0f, card.well.bottom + 1.0f};
        painter.StrokeRounded(border_rect, 0.0f, border, 1.0f);

        // 标题行：窗口图标 + 标题，关闭只在悬停时出现，保持静止画面的洁净
        if (app_.icon) {
            painter.DrawImage(app_.icon, card.icon, 1.0f,
                              metric::kPreviewTitleIconRadius);
        } else {
            painter.FillRounded(card.icon, metric::kPreviewTitleIconRadius,
                                palette_.selected);
            const std::wstring letter =
                app_.name.empty() ? L"?" : app_.name.substr(0, 1);
            painter.DrawText(letter, TextStyle::CaptionStrong, palette_.text_primary,
                             card.icon, DWRITE_TEXT_ALIGNMENT_CENTER,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        }

        const std::wstring& title =
            windows_[static_cast<size_t>(card.window_index)].title;
        bool scrolling = false;
        if (hover_window_ == card.window_index && AnimationsEnabled()) {
            const unsigned current_dpi = dpi() > 0 ? dpi() : 96;
            if (PreviewMarqueeNeedsMeasure(marquee_window_, marquee_text_, marquee_dpi_,
                                           card.window_index, title, current_dpi)) {
                // 窗口切换、标题变化或 DPI 变化：重新测宽并从起点开始轮播
                marquee_window_ = card.window_index;
                marquee_text_ = title;
                marquee_text_width_ = painter.MeasureText(title, TextStyle::BodyStrong);
                marquee_dpi_ = current_dpi;
                marquee_started_ = now;
            }
            scrolling = marquee_text_width_ > card.title.width() + 1.0f;
        }
        if (scrolling) {
            marquee_active_ = true;
            const float cycle = marquee_text_width_ + 28.0f;
            const float travelled = static_cast<float>(std::fmod(
                std::max(0.0, now - marquee_started_) * 26.0, cycle));
            const float draw_x = card.title.left - travelled;
            // 严格裁剪在标题行内：轮播文字永远不会压到右上角关闭按钮
            if (painter.PushAxisClip(card.title)) {
                for (int copy = 0; copy < 2; ++copy) {
                    const float left = draw_x + cycle * static_cast<float>(copy);
                    painter.DrawText(
                        title, TextStyle::BodyStrong, palette_.text_primary,
                        {left, card.title.top, left + marquee_text_width_, card.title.bottom},
                        DWRITE_TEXT_ALIGNMENT_LEADING,
                        DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false);
                }
                painter.PopAxisClip();
            }
        } else if (painter.PushAxisClip(card.title)) {
            // 双重保险：即使文本裁剪失效，也不会越过标题行压到关闭按钮
            painter.DrawText(title, TextStyle::BodyStrong, palette_.text_primary,
                             card.title, DWRITE_TEXT_ALIGNMENT_LEADING,
                             DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
            painter.PopAxisClip();
        }
    }
    // 面板级关闭按钮：只在指针进入预览面板后淡入，悬浮图标时保持隐藏
    const float close_alpha = panel_hover_.Alpha(1);
    if (close_alpha > 0.01f) {
        DrawCloseGlyph(painter, close_alpha);
    }
}

void PreviewWindow::DrawCloseGlyph(Painter& painter, float alpha) {
    const float center_x = (layout_.close.left + layout_.close.right) * 0.5f;
    const float center_y = (layout_.close.top + layout_.close.bottom) * 0.5f;
    // 圆形选中背景：指针压在关闭按钮上时出现，与按钮一起淡入淡出
    const float selected = close_hover_.Alpha(1);
    if (selected > 0.01f) {
        const float radius = metric::kPreviewCloseHit * 0.5f;
        painter.FillGlassEllipse(center_x, center_y, radius, radius, palette_.selected,
                                 palette_.chip, selected * alpha);
    }
    const D2D1_COLOR_F color = ScaleAlpha(
        hover_close_ ? palette_.danger : palette_.text_secondary, alpha);
    const float half = metric::kPreviewCloseGlyph * 0.5f;
    painter.DrawLine(center_x - half, center_y - half, center_x + half, center_y + half,
                     color, 1.3f);
    painter.DrawLine(center_x - half, center_y + half, center_x + half, center_y - half,
                     color, 1.3f);
}

}  // namespace gw
