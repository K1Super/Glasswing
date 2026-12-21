#pragma once

#include <d2d1.h>

#include <cstdint>
#include <string>

namespace gw {

enum class ThemeKind { Glass, Frost, Adaptive, Reflection };
// 材质明度极性：Dark 为深色材质配浅墨，Light 为浅色材质配深墨。
enum class Tone { Dark, Light };
// 同一主题在不同表面使用不同内容密度与遮盖上限，绘制层只消费解析后的令牌。
enum class SurfaceRole { Dock, IslandCapsule, IslandPanel, Menu, Tooltip, Preview };

// 窗口外沿环带的环境光样本：分位值均为线性相对亮度。
struct SceneSample {
    float p10{0.0f};
    float p50{0.5f};
    float p90{1.0f};
    float spread{0.0f};
    bool valid{false};
    // 取得该样本的毫秒时钟：仅用于诊断与日志，不再驱动任何过期回退
    std::uint64_t stamp_ms{0};
};

struct SurfaceTokens {
    D2D1_COLOR_F glass;
    D2D1_COLOR_F border;
    D2D1_COLOR_F inner_shade;
    // 预览缩略图宿主使用的不透明底色：GDI 背景刷不能带透明度。
    D2D1_COLOR_F well;
    D2D1_COLOR_F grain_color;
    float grain_alpha{0.0f};
    bool blur{false};
    // 当前材质在场景上的有效亮度，用于应用图标对比底片判定。
    float luminance{0.5f};
    // 浮影主题：任务栏无背景时，图标下方的镜像倒影强度与高度比例。
    float reflection_alpha{0.0f};
    float reflection_height{0.0f};
};

struct InkTokens {
    D2D1_COLOR_F primary;
    D2D1_COLOR_F secondary;
    D2D1_COLOR_F tertiary;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F success;
};

struct InteractionTokens {
    D2D1_COLOR_F hover;
    D2D1_COLOR_F pressed;
    D2D1_COLOR_F selected;
    D2D1_COLOR_F indicator;
    float indicator_min_alpha{0.42f};
};

struct IslandTokens {
    D2D1_COLOR_F surface;
    D2D1_COLOR_F border;
    D2D1_COLOR_F fill;
    D2D1_COLOR_F fill_strong;
    D2D1_COLOR_F separator;
};

struct ThemeTokens {
    ThemeKind kind{ThemeKind::Adaptive};
    Tone tone{Tone::Dark};
    SurfaceTokens surface;
    InkTokens ink;
    InteractionTokens interaction;
    IslandTokens island;
};

// 绘制视图：由 ThemeTokens 派生，保留绘制层稳定的字段名，绝不作为主题来源。
struct Palette {
    D2D1_COLOR_F glass;
    D2D1_COLOR_F glass_overlay;
    D2D1_COLOR_F glass_border;
    D2D1_COLOR_F text_primary;
    D2D1_COLOR_F text_secondary;
    D2D1_COLOR_F text_tertiary;
    D2D1_COLOR_F hover;
    D2D1_COLOR_F pressed;
    D2D1_COLOR_F selected;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F success;
    D2D1_COLOR_F inner_shade;
    D2D1_COLOR_F grain_color;
    D2D1_COLOR_F well;
    float grain_alpha{0.0f};
    D2D1_COLOR_F indicator;
    float indicator_min_alpha{0.42f};
    float reflection_alpha{0.0f};
    float reflection_height{0.0f};
};

struct IslandPalette {
    D2D1_COLOR_F glass;
    D2D1_COLOR_F surface;
    D2D1_COLOR_F border;
    D2D1_COLOR_F fill;
    D2D1_COLOR_F fill_strong;
    D2D1_COLOR_F text_primary;
    D2D1_COLOR_F text_secondary;
    D2D1_COLOR_F text_tertiary;
    D2D1_COLOR_F separator;
    D2D1_COLOR_F danger;
    D2D1_COLOR_F success;
    D2D1_COLOR_F inner_shade;
    D2D1_COLOR_F grain_color;
    float grain_alpha{0.0f};
};

Palette MakeWindowPalette(const ThemeTokens& tokens);
IslandPalette MakeIslandPaletteView(const ThemeTokens& tokens);

// 纯函数解析：同一输入必须得到同一令牌；preferred_tone 提供滞回基准。
ThemeTokens ResolveTheme(ThemeKind kind,
                         Tone system_tone,
                         SurfaceRole role,
                         const SceneSample& sample,
                         Tone preferred_tone);

// 令牌签名：决定可见结果的最小完备量——色调、表面有效亮度、实绘玻璃透明度。
// 所有墨角色都由有效亮度推导，因此只看签名即可判定“是否真的看得到变化”。
struct ThemeSignature {
    Tone tone{Tone::Dark};
    float background{0.5f};
    // 实际绘制到屏幕的玻璃透明度；透明表面为 0，不参与稳态判定
    float glass_alpha{0.0f};
};

ThemeSignature ResolveThemeSignature(ThemeKind kind,
                                     Tone system_tone,
                                     SurfaceRole role,
                                     const SceneSample& sample,
                                     Tone preferred_tone);
Tone DetectSystemTone();
// 系统透明效果关闭时背板模糊不可用，磨砂需要切换到哑光材质。
bool SystemTransparencyEnabled();
// 模糊运行期失败时使用同一令牌的哑光退路：提高材质密度并略增颗粒。
ThemeTokens MatteFallback(const ThemeTokens& tokens);
bool SameTokens(const ThemeTokens& first, const ThemeTokens& second);

const wchar_t* ThemeDisplayName(ThemeKind kind);
const wchar_t* ThemePreferenceValue(ThemeKind kind);
bool ParseThemePreference(const std::wstring& value, ThemeKind* out);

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

// 窗口预览：一个窗口一张紧凑卡片，标题行在上、缩略图占满其余面积。
constexpr float kPreviewPad = 6.0f;
constexpr float kPreviewRadius = 12.0f;
constexpr float kPreviewCardWidth = 192.0f;
constexpr float kPreviewWellHeight = 112.0f;
constexpr float kPreviewTitleHeight = 24.0f;
constexpr float kPreviewTitleIcon = 14.0f;
constexpr float kPreviewTitleIconInset = 4.0f;
constexpr float kPreviewTitleIconGap = 6.0f;
constexpr float kPreviewTitleIconRadius = 3.5f;
constexpr float kPreviewTitleGap = 4.0f;
constexpr float kPreviewCardGap = 6.0f;
constexpr float kPreviewDockGap = 12.0f;
constexpr float kPreviewScreenMargin = 24.0f;
constexpr float kPreviewCloseHit = 26.0f;
constexpr float kPreviewCloseGlyph = 9.0f;
// 与原生任务栏一致：同屏最多四张缩略图，更多窗口用滚轮横向查看
constexpr int kPreviewMaxVisible = 4;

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
inline constexpr wchar_t kPreviewClass[] = L"GlasswingPreview";
inline constexpr wchar_t kPreviewThumbClass[] = L"GlasswingPreviewThumb";
inline constexpr wchar_t kHostClass[] = L"GlasswingHost";

// 单一宽体字族：中文界面字族同时包含拉丁字形，避免多字族混排。
inline constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";

}  // namespace gw
