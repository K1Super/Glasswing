#pragma once

// 布局度量已迁至 ui/core/metrics/layout_metrics.h；此处保留包含作为迁移桥，
// 使既有 metric:: 调用点无需同时改动。新代码应直接包含度量头文件。
#include "ui/core/metrics/layout_metrics.h"

#include <d2d1.h>

#include <cstdint>
#include <string>

namespace gw {

// 四套静态主题：每套都是一张完整的令牌表，解析只依赖（主题、系统色调、表面角色）。
enum class ThemeKind { Glass, Frost, Prism, Reflection };
// 材质明度极性：Dark 为深色材质配浅墨，Light 为浅色材质配深墨。
enum class Tone { Dark, Light };
// 同一主题在不同表面使用不同内容密度与遮盖上限，绘制层只消费解析后的令牌。
// 灵动岛只有一个表面角色：胶囊与展开面板共用同一材质，不存在按形态切换的第二套表面。
enum class SurfaceRole { Dock, IslandCapsule, Menu, Tooltip, Preview };

// 玻璃胶囊质感令牌：三段渐变（起点高光 → 状态底色 → 终点染色）与内沿上下高光。
// 非玻璃胶囊主题的高光与染色保持全透明，绘制层退化为平色填充，不做主题判断。
struct ChipTokens {
    D2D1_COLOR_F lead;
    D2D1_COLOR_F tail;
    D2D1_COLOR_F rim_top;
    D2D1_COLOR_F rim_bottom;
};

struct SurfaceTokens {
    D2D1_COLOR_F glass{};
    D2D1_COLOR_F border{};
    D2D1_COLOR_F inner_shade{};
    // 内沿柔光：玻璃外沿内侧的一圈低透明度发光带，非该质感主题为全透明。
    D2D1_COLOR_F rim_glow{};
    // 预览缩略图宿主使用的不透明底色：GDI 背景刷不能带透明度。
    D2D1_COLOR_F well{};
    D2D1_COLOR_F grain_color{};
    float grain_alpha{0.0f};
    bool blur{false};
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
    // 播放频谱的三点色带：五根条按序从 lead 连续过渡到 tail，
    // 每根条顶端再向 crest 混合，形成条内自上而下的纵向渐变。
    // 浅色材质由 crest 下沉取深墨，极性全部交给令牌，绘制层不做明暗分支
    D2D1_COLOR_F spectrum_lead;
    D2D1_COLOR_F spectrum_tail;
    D2D1_COLOR_F spectrum_crest;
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
    ThemeKind kind{ThemeKind::Glass};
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
    VISIT(surface.reflection_alpha)   \
    VISIT(surface.reflection_height)  \
    VISIT(ink.primary)                \
    VISIT(ink.secondary)              \
    VISIT(ink.tertiary)               \
    VISIT(ink.danger)                 \
    VISIT(ink.success)                \
    VISIT(ink.spectrum_lead)          \
    VISIT(ink.spectrum_tail)          \
    VISIT(ink.spectrum_crest)         \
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
    // 常驻胶囊右端的频谱色带：lead → tail 横跨五条，crest 提亮条顶
    D2D1_COLOR_F spectrum_lead;
    D2D1_COLOR_F spectrum_tail;
    D2D1_COLOR_F spectrum_crest;
    D2D1_COLOR_F inner_shade;
    D2D1_COLOR_F rim_glow;
    ChipTokens chip;
    D2D1_COLOR_F grain_color;
    float grain_alpha{0.0f};
};

Palette MakeWindowPalette(const ThemeTokens& tokens);
IslandPalette MakeIslandPaletteView(const ThemeTokens& tokens);

// 纯函数解析：同一输入必须得到同一令牌；不含任何运行时采样或推断。
ThemeTokens ResolveTheme(ThemeKind kind, Tone system_tone, SurfaceRole role);

// 高对比系统色快照：唯一来源为 Windows 系统颜色，作为纯函数输入。
// 来源清单：COLOR_WINDOW（背景）、COLOR_WINDOWTEXT（主墨）、COLOR_GRAYTEXT（次级墨）；
// 系统高亮色不参与映射——高对比下状态不以背景填色表达，避免与固定图标或墨色冲突。
struct HighContrastColors {
    bool enabled{false};
    D2D1_COLOR_F window{};
    D2D1_COLOR_F window_text{};
    D2D1_COLOR_F gray_text{};
};

// 系统色采集：只在界面线程的主题解析点调用；高对比关闭时 enabled 为 false。
HighContrastColors CollectHighContrastColors();

// 高对比令牌映射（纯函数）：材质退化为不透明系统色，关闭模糊、颗粒、内沿与渐变；
// 主副墨与系统前景完全一致，三级墨在灰字对比不足时退回主墨；
// 危险、成功与频谱色带落到系统墨色，语义由文案与图形承担，不依赖色相。
ThemeTokens HighContrastTokens(const ThemeTokens& base, const HighContrastColors& colors);

// 系统解析入口：主题解析 + 高对比映射；同一系统状态与输入必须得到同一结果。
ThemeTokens ResolveSystemTheme(ThemeKind kind, Tone system_tone, SurfaceRole role);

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
