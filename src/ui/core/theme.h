#pragma once

#include <d2d1.h>
#include <string>

namespace gw {

enum class Theme { Dark, Light };

// 无色中性玻璃：只保留明度与透明度，不携带任何色相。
// 浅色外观提高透光率，深色外观加深玻璃，文字始终保持冷白高对比。
struct Palette {
    // 透明玻璃：任务栏与灵动岛共用，不铺任何底色，桌面内容由合成器实时透出
    D2D1_COLOR_F glass;
    // 浮层玻璃：菜单与提示内容密度高，用更高遮盖保证文字可读
    D2D1_COLOR_F glass_overlay;
    D2D1_COLOR_F glass_border;
    D2D1_COLOR_F glass_top_hairline;
    D2D1_COLOR_F text_primary;
    D2D1_COLOR_F text_secondary;
    D2D1_COLOR_F text_tertiary;
    D2D1_COLOR_F hover;
    D2D1_COLOR_F pressed;
    D2D1_COLOR_F selected;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F success;
};

// 灵动岛色板：由同一玻璃语义派生，保证岛与任务栏材质完全一致。
struct IslandPalette {
    D2D1_COLOR_F glass;
    // 灵动岛表面：极淡中性烟灰，让圆角玻璃在任何应用窗口之上都成立
    D2D1_COLOR_F surface;
    D2D1_COLOR_F border;
    D2D1_COLOR_F specular;
    D2D1_COLOR_F fill;
    D2D1_COLOR_F fill_strong;
    D2D1_COLOR_F text_primary;
    D2D1_COLOR_F text_secondary;
    D2D1_COLOR_F text_tertiary;
    D2D1_COLOR_F separator;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F success;
};

Palette MakePalette(Theme theme);
IslandPalette MakeIslandPalette(Theme theme);
Theme DetectSystemTheme();

namespace metric {

// 浮层窗口四周保留的抗锯齿边距，玻璃只覆盖内层圆角区域。
constexpr float kWindowPad = 4.0f;

constexpr float kDockHeight = 48.0f;
constexpr float kDockRadius = 22.0f;
constexpr float kDockBottomGap = 60.0f;
constexpr float kDockSideMargin = 24.0f;
constexpr float kDockPadX = 8.0f;
constexpr float kBrandCell = 40.0f;
constexpr float kAppCell = 40.0f;
constexpr float kAppIcon = 28.0f;
constexpr float kAppIconRadius = 7.0f;
constexpr float kCellGap = 2.0f;

constexpr float kTooltipHeight = 26.0f;
constexpr float kTooltipRadius = 8.0f;
constexpr float kTooltipGap = 8.0f;
constexpr float kTooltipPadX = 10.0f;

constexpr float kMenuWidth = 220.0f;
constexpr float kMenuRadius = 10.0f;
constexpr float kMenuItemHeight = 30.0f;
constexpr float kMenuPad = 6.0f;
constexpr float kMenuSeparatorHeight = 7.0f;

constexpr float kIslandCompactW = 156.0f;
constexpr float kIslandCompactH = 36.0f;
constexpr float kIslandCompactRadius = 18.0f;
constexpr float kIslandPeekW = 332.0f;
constexpr float kIslandPeekH = 58.0f;
constexpr float kIslandPeekRadius = 22.0f;
constexpr float kIslandExpandedW = 400.0f;
constexpr float kIslandExpandedH = 304.0f;
constexpr float kIslandExpandedRadius = 26.0f;
constexpr float kIslandTop = 10.0f;
constexpr float kIslandPad = 14.0f;

}  // namespace metric

inline constexpr wchar_t kAppName[] = L"Glasswing";
inline constexpr wchar_t kDockClass[] = L"GlasswingDock";
inline constexpr wchar_t kIslandClass[] = L"GlasswingIsland";
inline constexpr wchar_t kTooltipClass[] = L"GlasswingTooltip";
inline constexpr wchar_t kMenuClass[] = L"GlasswingMenu";
inline constexpr wchar_t kHostClass[] = L"GlasswingHost";

// 单一宽体字族：中文界面字族同时包含拉丁字形，避免多字族混排。
inline constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";

}  // namespace gw
