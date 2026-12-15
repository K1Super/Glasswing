#include "ui/taskbar/preview_window.h"

#include "ui/core/painter.h"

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
    painter.DrawRoundedHairline(content, metric::kPreviewRadius, palette_.glass_border);
    // 顶部受光只画在圆角内收范围内，形成玻璃的受光面而不是一圈描边
    painter.DrawLine(content.left + metric::kPreviewRadius, content.top + 0.5f,
                     content.right - metric::kPreviewRadius, content.top + 0.5f,
                     palette_.glass_top_hairline, 1.0f);
    if (palette_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + metric::kPreviewRadius, content.bottom - 0.5f,
                         content.right - metric::kPreviewRadius, content.bottom - 0.5f,
                         palette_.inner_shade, 1.0f);
    }
}

void PreviewWindow::DrawCards(Painter& painter) {
    for (const auto& card : layout_.cards) {
        if (card.window_index < 0 ||
            card.window_index >= static_cast<int>(windows_.size())) {
            continue;
        }
        const HWND hwnd = windows_[static_cast<size_t>(card.window_index)].hwnd;
        const float hover = hover_.Alpha(card.window_index + 1);

        // 缩略图区：源画面由独立宿主叠加，面板只负责发丝边与不可用时的图标占位
        if (open_ && (!hosts_shown_ || !thumbs_.active(hwnd))) {
            DrawPlaceholder(painter, card.well);
        }
        const D2D1_COLOR_F border =
            MixColor(palette_.glass_border,
                     ScaleAlpha(palette_.text_primary, 0.34f), hover);
        painter.StrokeRounded(card.well, 0.0f, border, 1.0f);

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
        painter.DrawText(windows_[static_cast<size_t>(card.window_index)].title,
                         TextStyle::BodyStrong, palette_.text_primary, card.title,
                         DWRITE_TEXT_ALIGNMENT_LEADING,
                         DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        if (hover > 0.01f) {
            DrawCloseGlyph(painter, card, hover);
        }
    }
}

void PreviewWindow::DrawPlaceholder(Painter& painter, const RectF& well) {
    constexpr float kIconSize = 44.0f;
    const float center_x = (well.left + well.right) * 0.5f;
    const float center_y = (well.top + well.bottom) * 0.5f;
    const RectF icon_rect{center_x - kIconSize * 0.5f, center_y - kIconSize * 0.5f,
                          center_x + kIconSize * 0.5f, center_y + kIconSize * 0.5f};
    if (app_.icon) {
        painter.DrawImage(app_.icon, icon_rect, 0.9f, 12.0f);
        return;
    }
    painter.FillRounded(icon_rect, 12.0f, ScaleAlpha(palette_.selected, 0.9f));
    const std::wstring letter = app_.name.empty() ? L"?" : app_.name.substr(0, 1);
    painter.DrawText(letter, TextStyle::Title2, ScaleAlpha(palette_.text_primary, 0.9f),
                     icon_rect, DWRITE_TEXT_ALIGNMENT_CENTER,
                     DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void PreviewWindow::DrawCloseGlyph(Painter& painter, const PreviewCardLayout& card,
                                   float alpha) {
    const bool hot = hover_close_ && hover_window_ == card.window_index;
    const D2D1_COLOR_F color =
        ScaleAlpha(hot ? palette_.danger : palette_.text_tertiary, alpha);
    const float center_x = (card.close.left + card.close.right) * 0.5f;
    const float center_y = (card.close.top + card.close.bottom) * 0.5f;
    const float half = metric::kPreviewCloseGlyph * 0.5f;
    painter.DrawLine(center_x - half, center_y - half, center_x + half, center_y + half,
                     color, 1.15f);
    painter.DrawLine(center_x - half, center_y + half, center_x + half, center_y - half,
                     color, 1.15f);
}

}  // namespace gw
