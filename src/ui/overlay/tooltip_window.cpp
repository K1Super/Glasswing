#include "ui/overlay/tooltip_window.h"
#include "base/window_classes.h"

#include "base/win_util.h"
#include "ui/core/render/painter.h"

#include <d2d1helper.h>

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

float MeasureWidth(Graphics& graphics, const std::wstring& text) {
    if (graphics.dwrite() == nullptr || graphics.format(TextStyle::CaptionStrong) == nullptr) {
        return 0.0f;
    }
    Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
    if (FAILED(graphics.dwrite()->CreateTextLayout(
            text.c_str(), static_cast<UINT32>(text.size()),
            graphics.format(TextStyle::CaptionStrong), 640.0f, 40.0f, &layout)) ||
        !layout) {
        return 0.0f;
    }
    DWRITE_TEXT_METRICS metrics{};
    if (FAILED(layout->GetMetrics(&metrics))) {
        return 0.0f;
    }
    return metrics.widthIncludingTrailingWhitespace;
}

}  // namespace

TooltipWindow::TooltipWindow(Graphics& graphics)
    : CompositedWindow(graphics, kTooltipClass) {
    SetThemeTokens(ResolveTheme(ThemeKind::Glass, Tone::Dark, SurfaceRole::Tooltip,
                                SceneSample{}, Tone::Dark),
                   false);
    palette_ = MakeWindowPalette(theme_tokens());
}

bool TooltipWindow::CreateInstance() {
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) {
        return false;
    }
    SetGlassFrameInset(metric::kWindowPad, metric::kTooltipRadius);
    return true;
}

void TooltipWindow::ShowTip(const std::wstring& text, const RECT& anchor_screen,
                            HMONITOR monitor) {
    if (text.empty()) {
        HideTip();
        return;
    }
    RECT work{};
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(monitor, &info)) {
        work = info.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    const unsigned dpi = GetMonitorDpi(monitor);
    const float scale = static_cast<float>(dpi) / 96.0f;
    float text_width = MeasureWidth(graphics_, text);
    if (text_width <= 0.0f) {
        text_width = 90.0f;
    }
    text_width = std::clamp(text_width, 24.0f, 320.0f);
    const float width_dip = text_width + metric::kTooltipPadX * 2.0f;
    const float height_dip = metric::kTooltipHeight;
    const int width_px = static_cast<int>(std::lround((width_dip + metric::kWindowPad * 2.0f) *
                                                      scale));
    const int height_px = static_cast<int>(std::lround((height_dip + metric::kWindowPad * 2.0f) *
                                                       scale));
    const int center_x = (anchor_screen.left + anchor_screen.right) / 2;
    int x = center_x - width_px / 2;
    int y = anchor_screen.top - static_cast<int>(std::lround(metric::kTooltipGap * scale)) -
            height_px;
    if (y < work.top + 4) {
        y = anchor_screen.bottom + static_cast<int>(std::lround(metric::kTooltipGap * scale));
    }
    x = ClampAxis(x, work.left + 4, work.right - width_px - 4);
    y = ClampAxis(y, work.top + 4, work.bottom - height_px - 4);
    text_ = text;
    SetGlassFrameInset(metric::kWindowPad, metric::kTooltipRadius, x, y, width_px, height_px);
    if (presented()) {
        Refresh();
        return;
    }
    POINT anchor{x + width_px / 2, y + height_px};
    Show(MakeRevealRequest(anchor, 1.0f, false, 0.14f));
}

void TooltipWindow::HideTip() {
    if (presented() || leaving()) {
        Exit(MakeExitRequest(MotionKind::Reveal));
    }
}

void TooltipWindow::OnThemeApplied(const ThemeTokens& tokens) {
    palette_ = MakeWindowPalette(tokens);
}

void TooltipWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width_dip - metric::kWindowPad),
                        std::max(metric::kWindowPad, height_dip - metric::kWindowPad)};
    painter.FillRounded(content, metric::kTooltipRadius, palette_.glass_overlay);
    if (palette_.grain_alpha > 0.0f) {
        painter.FillGrain(content, metric::kTooltipRadius, palette_.grain_color,
                          palette_.grain_alpha);
    }
    if (palette_.rim_glow.a > 0.0005f) {
        painter.DrawGlassRim(content, metric::kTooltipRadius, palette_.rim_glow);
    }
    painter.DrawRoundedHairline(content, metric::kTooltipRadius, palette_.glass_border);
    if (palette_.inner_shade.a > 0.0f) {
        painter.DrawLine(content.left + metric::kTooltipRadius, content.bottom - 0.5f,
                         content.right - metric::kTooltipRadius, content.bottom - 0.5f,
                         palette_.inner_shade, 1.0f);
    }
    RectF text_rect = content;
    text_rect.left += metric::kTooltipPadX;
    text_rect.right -= metric::kTooltipPadX;
    painter.DrawText(text_, TextStyle::CaptionStrong, palette_.text_primary, text_rect,
                     DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
}

}  // namespace gw
