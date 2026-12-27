#include "ui/overlay/tooltip_window.h"
#include "base/window_classes.h"

#include "base/win_util.h"
#include "ui/core/render/painter.h"
#include "ui/overlay/overlay_placement.h"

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

TooltipWindow::TooltipWindow(Graphics& graphics, ThemeKind kind, Tone system_tone)
    : CompositedWindow(graphics, kTooltipClass,
                       ResolveSystemTheme(kind, system_tone, SurfaceRole::Tooltip)) {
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
    text_ = text;
    anchor_screen_ = anchor_screen;
    monitor_ = monitor;
    LayoutTip();
    if (presented()) {
        Refresh();
        return;
    }
    const RECT rect = final_rect();
    POINT anchor{(rect.left + rect.right) / 2, rect.bottom};
    Show(MakeRevealRequest(anchor, 1.0f, false, 0.14f));
}

void TooltipWindow::LayoutTip() {
    RECT work{};
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor_ != nullptr && GetMonitorInfoW(monitor_, &info)) {
        work = info.rcWork;
    } else {
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    }
    const unsigned dpi = monitor_ != nullptr ? GetMonitorDpi(monitor_) : GetSystemDpi();
    const float scale = static_cast<float>(dpi) / 96.0f;
    float text_width = MeasureWidth(graphics_, text_);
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
    const RECT rect = PlaceOverlay(
        anchor_screen_, width_px, height_px, work,
        static_cast<int>(std::lround(metric::kTooltipGap * scale)),
        OverlayAnchorMode::AboveAnchor);
    SetGlassFrameInset(metric::kWindowPad, metric::kTooltipRadius, rect.left, rect.top,
                       rect.right - rect.left, rect.bottom - rect.top);
}

void TooltipWindow::OnDpiChanged(unsigned dpi) {
    (void)dpi;
    if (!presented()) {
        return;
    }
    // DPI 变化后按新缩放重测与重定位，仍夹取在当前工作区内
    LayoutTip();
    Refresh();
}

void TooltipWindow::OnDisplayChange() {
    if (!presented()) {
        return;
    }
    // 显示器拓扑可能变化：按锚点重新解析最近的显示器，再重排并夹取
    POINT center{(anchor_screen_.left + anchor_screen_.right) / 2, anchor_screen_.top};
    monitor_ = MonitorAtPoint(center);
    LayoutTip();
    Refresh();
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
