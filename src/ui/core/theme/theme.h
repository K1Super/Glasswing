#pragma once

// 布局度量已迁至 ui/core/metrics/layout_metrics.h；此处保留包含作为迁移桥，
// 使既有 metric:: 调用点无需同时改动。新代码应直接包含度量头文件。
#include "ui/core/metrics/layout_metrics.h"

#include <d2d1.h>

#include <cstdint>
#include <string>

namespace gw {

enum class ThemeKind { Glass, Frost, Adaptive, Reflection, Prism };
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

// 玻璃胶囊质感令牌：三段渐变（起点高光 → 状态底色 → 终点染色）与内沿上下高光。
// 非玻璃胶囊主题的高光与染色保持全透明，绘制层退化为平色填充，不做主题判断。
struct ChipTokens {
    D2D1_COLOR_F lead;
    D2D1_COLOR_F tail;
    D2D1_COLOR_F rim_top;
    D2D1_COLOR_F rim_bottom;
};

struct SurfaceTokens {
    D2D1_COLOR_F glass;
    D2D1_COLOR_F border;
    D2D1_COLOR_F inner_shade;
    // 内沿柔光：玻璃外沿内侧的一圈低透明度发光带，非该质感主题为全透明。
    D2D1_COLOR_F rim_glow;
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
    ChipTokens chip;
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

// 令牌字段单一遍历源：比较、混合与全字段一致性用例都以此为唯一字段清单。
// 新增令牌字段只在这里登记一次，禁止在 SameTokens/MixTokens 各自维护副本。
#define GW_THEME_TOKEN_FIELDS(VISIT)  \
    VISIT(kind)                       \
    VISIT(tone)                       \
    VISIT(surface.glass)              \
    VISIT(surface.border)             \
    VISIT(surface.inner_shade)        \
    VISIT(surface.rim_glow)           \
    VISIT(surface.well)               \
    VISIT(surface.grain_color)        \
    VISIT(surface.grain_alpha)        \
    VISIT(surface.blur)               \
    VISIT(surface.luminance)          \
    VISIT(surface.reflection_alpha)   \
    VISIT(surface.reflection_height)  \
    VISIT(ink.primary)                \
    VISIT(ink.secondary)              \
    VISIT(ink.tertiary)               \
    VISIT(ink.danger)                 \
    VISIT(ink.success)                \
    VISIT(interaction.hover)          \
    VISIT(interaction.pressed)        \
    VISIT(interaction.selected)       \
    VISIT(interaction.indicator)      \
    VISIT(interaction.indicator_min_alpha) \
    VISIT(interaction.chip.lead)      \
    VISIT(interaction.chip.tail)      \
    VISIT(interaction.chip.rim_top)   \
    VISIT(interaction.chip.rim_bottom) \
    VISIT(island.surface)             \
    VISIT(island.border)              \
    VISIT(island.fill)                \
    VISIT(island.fill_strong)         \
    VISIT(island.separator)

template <typename Visitor>
void VisitThemeTokens(ThemeTokens& tokens, Visitor&& visitor) {
#define GW_VISIT_ONE(FIELD) visitor(tokens.FIELD);
    GW_THEME_TOKEN_FIELDS(GW_VISIT_ONE)
#undef GW_VISIT_ONE
}

template <typename Visitor>
void VisitThemeTokens(const ThemeTokens& tokens, Visitor&& visitor) {
#define GW_VISIT_CONST(FIELD) visitor(tokens.FIELD);
    GW_THEME_TOKEN_FIELDS(GW_VISIT_CONST)
#undef GW_VISIT_CONST
}

template <typename Visitor>
void VisitThemeTokens(const ThemeTokens& first, const ThemeTokens& second, Visitor&& visitor) {
#define GW_VISIT_PAIR(FIELD) visitor(first.FIELD, second.FIELD);
    GW_THEME_TOKEN_FIELDS(GW_VISIT_PAIR)
#undef GW_VISIT_PAIR
}

template <typename Visitor>
void VisitThemeTokens(const ThemeTokens& first,
                      const ThemeTokens& second,
                      ThemeTokens& out,
                      Visitor&& visitor) {
#define GW_VISIT_TRIPLE(FIELD) visitor(first.FIELD, second.FIELD, out.FIELD);
    GW_THEME_TOKEN_FIELDS(GW_VISIT_TRIPLE)
#undef GW_VISIT_TRIPLE
}

#undef GW_THEME_TOKEN_FIELDS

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
    D2D1_COLOR_F rim_glow;
    ChipTokens chip;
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
    D2D1_COLOR_F rim_glow;
    ChipTokens chip;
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

inline constexpr wchar_t kAppName[] = L"Glasswing";

// 单一宽体字族：中文界面字族同时包含拉丁字形，避免多字族混排。
inline constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";

}  // namespace gw
