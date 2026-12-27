#include "ui/core/theme/theme.h"

#include "base/i18n/strings.h"
#include "base/win_util.h"
#include "ui/core/theme/contrast.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <type_traits>

namespace gw {
namespace {

D2D1_COLOR_F Rgba8(int r, int g, int b, float alpha = 1.0f) {
    return D2D1_COLOR_F{static_cast<float>(r) / 255.0f, static_cast<float>(g) / 255.0f,
                        static_cast<float>(b) / 255.0f, alpha};
}

D2D1_COLOR_F Black(float alpha = 1.0f) {
    return D2D1_COLOR_F{0.0f, 0.0f, 0.0f, alpha};
}

D2D1_COLOR_F White(float alpha = 1.0f) {
    return D2D1_COLOR_F{1.0f, 1.0f, 1.0f, alpha};
}

D2D1_COLOR_F Transparent() {
    return D2D1_COLOR_F{0.0f, 0.0f, 0.0f, 0.0f};
}

// 非玻璃胶囊主题：无渐变染色与内沿高光，绘制层退化为平色填充。
ChipTokens FlatChip() {
    return ChipTokens{Transparent(), Transparent(), Transparent(), Transparent()};
}

bool ColorNear(const D2D1_COLOR_F& first, const D2D1_COLOR_F& second) {
    constexpr float kEpsilon = 0.0005f;
    return std::abs(first.r - second.r) <= kEpsilon &&
           std::abs(first.g - second.g) <= kEpsilon &&
           std::abs(first.b - second.b) <= kEpsilon &&
           std::abs(first.a - second.a) <= kEpsilon;
}

bool DenseRole(SurfaceRole role) {
    return role == SurfaceRole::Menu || role == SurfaceRole::Tooltip ||
           role == SurfaceRole::Preview;
}

// 浅墨：主、副、三级、危险、成功五档，外加频谱色带三点。
InkTokens LightInk() {
    InkTokens ink;
    ink.primary = Rgba8(245, 245, 245);
    ink.secondary = Rgba8(200, 200, 200);
    ink.tertiary = Rgba8(175, 175, 175);
    ink.danger = Rgba8(255, 138, 138);
    ink.success = Rgba8(98, 214, 180);
    // 光感默认色带：无色玻璃上的一束冷光，自雪青过渡到青碧
    ink.spectrum_lead = Rgba8(163, 182, 255);
    ink.spectrum_tail = Rgba8(95, 231, 210);
    ink.spectrum_crest = White();
    return ink;
}

// 深墨：主、副、三级、危险、成功五档，外加频谱色带三点。
InkTokens DarkInk() {
    InkTokens ink;
    ink.primary = Rgba8(20, 20, 20);
    ink.secondary = Rgba8(58, 58, 58);
    ink.tertiary = Rgba8(92, 92, 92);
    ink.danger = Rgba8(194, 43, 43);
    ink.success = Rgba8(14, 122, 88);
    // 浅色材质上的频谱：深墨色带，条顶由更深的 crest 下沉，保证顶端在浅底上依然清晰
    ink.spectrum_lead = Rgba8(51, 80, 206);
    ink.spectrum_tail = Rgba8(11, 127, 115);
    ink.spectrum_crest = Rgba8(11, 18, 48);
    return ink;
}

// 光感：无色通透玻璃，发丝边定义形状。灵动岛只有一套材质，胶囊与展开面板同源。
ThemeTokens GlassTokens(SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Glass;
    tokens.tone = Tone::Dark;

    if (role == SurfaceRole::Dock) {
        // 任务栏保持近乎全透的无色玻璃，桌面内容由系统合成器实时透出。
        tokens.surface.glass = Black(1.0f / 255.0f);
    } else if (role == SurfaceRole::IslandCapsule) {
        // 灵动岛唯一的表面材质：常驻胶囊、速览与展开面板共用。
        tokens.surface.glass = Rgba8(16, 16, 16, 0.34f);
    } else {
        // 浮层材质比主界面更实，用于菜单、提示与预览。
        tokens.surface.glass = Rgba8(21, 21, 21, 0.94f);
    }

    tokens.surface.border = White(0.24f);
    tokens.surface.inner_shade = Transparent();
    tokens.surface.rim_glow = Transparent();
    tokens.surface.well = Rgba8(21, 21, 21);
    tokens.surface.grain_color = Transparent();
    tokens.surface.grain_alpha = 0.0f;
    tokens.surface.blur = false;

    tokens.ink = LightInk();

    tokens.interaction.hover = White(0.10f);
    tokens.interaction.selected = White(0.16f);
    tokens.interaction.pressed = White(0.20f);
    tokens.interaction.indicator = tokens.ink.secondary;
    tokens.interaction.indicator_min_alpha = 0.42f;
    tokens.interaction.chip = FlatChip();

    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

// 磨砂：真实背板模糊 + 中性高遮盖材质 + 静态颗粒，明暗极性跟随系统。
ThemeTokens FrostTokens(Tone tone, SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Frost;
    tokens.tone = tone;
    const bool light = tone == Tone::Light;
    const bool dense = DenseRole(role) || role == SurfaceRole::IslandCapsule;

    // 深色磨砂需要 0.93/0.95 才能在纯白背板上守住危险色 3.0 与三级文字 3.2；
    // 浅色磨砂保持更低的密度，让背板透出更多内容。
    const float alpha = dense ? (light ? 0.92f : 0.95f) : (light ? 0.72f : 0.93f);
    tokens.surface.glass = light ? White(alpha) : Rgba8(14, 14, 14, alpha);
    tokens.surface.border = light ? Rgba8(10, 10, 10, 0.15f) : White(0.22f);
    tokens.surface.inner_shade = light ? Black(0.04f) : Transparent();
    tokens.surface.rim_glow = Transparent();
    tokens.surface.well = light ? Rgba8(226, 226, 226) : Rgba8(16, 16, 16);
    tokens.surface.grain_color = light ? Black() : White();
    tokens.surface.grain_alpha = (light ? 0.018f : 0.028f) * (dense ? 0.5f : 1.0f);
    tokens.surface.blur = true;

    tokens.ink = light ? DarkInk() : LightInk();
    if (!light) {
        // 深色磨砂的频谱收紧为霜蓝：比光感更冷、少一分雪青，材质密度更高时依然清晰
        tokens.ink.spectrum_lead = Rgba8(143, 198, 255);
        tokens.ink.spectrum_tail = Rgba8(85, 223, 194);
        tokens.ink.spectrum_crest = White();
    }

    tokens.interaction.hover = light ? Black(0.05f) : White(0.10f);
    tokens.interaction.selected = light ? Black(0.07f) : White(0.16f);
    tokens.interaction.pressed = light ? Black(0.09f) : White(0.20f);
    tokens.interaction.indicator = tokens.ink.primary;
    tokens.interaction.indicator_min_alpha = 0.72f;
    tokens.interaction.chip = FlatChip();

    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

// 棱镜：深色中性玻璃叠内沿柔光与发丝亮边，交互胶囊使用三段渐变与上下内沿高光。
ThemeTokens PrismTokens(SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Prism;
    // 棱镜材质始终是深色玻璃配浅墨：与系统色调无关。
    tokens.tone = Tone::Dark;
    const bool dense = DenseRole(role);

    if (role == SurfaceRole::Dock) {
        tokens.surface.glass = Rgba8(10, 10, 10, 0.10f);
    } else if (role == SurfaceRole::IslandCapsule) {
        // 灵动岛唯一的表面材质：常驻胶囊、速览与展开面板共用。
        tokens.surface.glass = Rgba8(14, 14, 14, 0.30f);
    } else {
        tokens.surface.glass = Rgba8(21, 21, 21, 0.94f);
    }

    tokens.surface.border = White(dense ? 0.22f : 0.34f);
    tokens.surface.inner_shade = Transparent();
    tokens.surface.rim_glow = White(dense ? 0.18f : 0.30f);
    tokens.surface.well = Rgba8(21, 21, 21);
    tokens.surface.grain_color = Transparent();
    tokens.surface.grain_alpha = 0.0f;
    // 底栏与灵动岛使用真实背板模糊；系统关闭透明效果时由哑光退路接管。
    tokens.surface.blur = true;

    tokens.ink = LightInk();
    // 棱镜的频谱是全项目唯一的高彩度色散：雪青到青，与胶囊终点的青色染色同源
    tokens.ink.spectrum_lead = Rgba8(185, 140, 255);
    tokens.ink.spectrum_tail = Rgba8(0, 232, 216);
    tokens.ink.spectrum_crest = White();
    // 交互胶囊的玻璃质感：白 5.5% 底色叠左上白 16% 高光与右下青色 7% 染色，
    // 内沿用顶部白 30%、底部白 8% 的渐变高光描边。
    tokens.interaction.hover = White(0.055f);
    tokens.interaction.selected = White(0.10f);
    tokens.interaction.pressed = White(0.16f);
    tokens.interaction.chip.lead = White(0.16f);
    tokens.interaction.chip.tail = Rgba8(0, 245, 212, 0.070f);
    tokens.interaction.chip.rim_top = White(0.30f);
    tokens.interaction.chip.rim_bottom = White(0.08f);
    tokens.interaction.indicator = tokens.ink.secondary;
    tokens.interaction.indicator_min_alpha = 0.42f;

    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

// 浮影：任务栏无背板、图标自身镜像倒影；岛与浮层为专属柔光玻璃。
ThemeTokens ReflectionTokens(SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Reflection;
    tokens.tone = Tone::Dark;

    if (role == SurfaceRole::Dock) {
        // 任务栏完全去掉背板：图标倒影由绘制层按图标自身颜色镜像，不引入底色或色晕。
        tokens.surface.glass = Transparent();
        tokens.surface.border = Transparent();
        tokens.surface.inner_shade = Transparent();
        tokens.surface.rim_glow = Transparent();
        tokens.surface.grain_color = Transparent();
        tokens.surface.grain_alpha = 0.0f;
        tokens.surface.blur = false;
        tokens.surface.reflection_alpha = 0.20f;
        tokens.surface.reflection_height = 0.40f;
        tokens.surface.well = Rgba8(21, 21, 21);
    } else if (role == SurfaceRole::IslandCapsule) {
        // 灵动岛唯一的表面材质：常驻胶囊、速览与展开面板共用。
        tokens.surface.glass = Rgba8(18, 18, 18, 0.32f);
        tokens.surface.border = White(0.24f);
        tokens.surface.inner_shade = Transparent();
        tokens.surface.rim_glow = Transparent();
        tokens.surface.well = Rgba8(21, 21, 21);
        tokens.surface.grain_color = Transparent();
        tokens.surface.grain_alpha = 0.0f;
        tokens.surface.blur = true;
    } else {
        tokens.surface.glass = Rgba8(20, 20, 20, 0.94f);
        tokens.surface.border = White(0.24f);
        tokens.surface.inner_shade = Transparent();
        tokens.surface.rim_glow = Transparent();
        tokens.surface.well = Rgba8(21, 21, 21);
        tokens.surface.grain_color = Transparent();
        tokens.surface.grain_alpha = 0.0f;
        tokens.surface.blur = true;
    }

    tokens.ink = LightInk();
    // 浮影的频谱更淡更轻：像掠过镜面的一层薄光，不与图标倒影争夺注意力
    tokens.ink.spectrum_lead = Rgba8(195, 205, 255);
    tokens.ink.spectrum_tail = Rgba8(155, 238, 223);
    tokens.ink.spectrum_crest = White();

    tokens.interaction.hover = White(0.10f);
    tokens.interaction.selected = White(0.16f);
    tokens.interaction.pressed = White(0.20f);
    tokens.interaction.indicator = tokens.ink.secondary;
    tokens.interaction.indicator_min_alpha = 0.42f;
    tokens.interaction.chip = FlatChip();

    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

D2D1_COLOR_F Opaque(const D2D1_COLOR_F& color) {
    D2D1_COLOR_F result = color;
    result.a = 1.0f;
    return result;
}

// 高对比下的中性遮盖：只用系统墨色的透明度表达状态层级，
// 不引入系统高亮色，避免与固定黑色图标或墨色文字产生不可读组合。
D2D1_COLOR_F InkTint(const D2D1_COLOR_F& ink, float alpha) {
    D2D1_COLOR_F result = ink;
    result.a = alpha;
    return result;
}

}  // namespace

ThemeTokens ResolveTheme(ThemeKind kind, Tone system_tone, SurfaceRole role) {
    switch (kind) {
        case ThemeKind::Glass:
            return GlassTokens(role);
        case ThemeKind::Frost:
            return FrostTokens(system_tone, role);
        case ThemeKind::Prism:
            return PrismTokens(role);
        case ThemeKind::Reflection:
            return ReflectionTokens(role);
    }
    return GlassTokens(role);
}

HighContrastColors CollectHighContrastColors() {
    HighContrastColors colors;
    colors.enabled = HighContrastEnabled();
    if (!colors.enabled) {
        return colors;
    }
    const auto normalize = [](COLORREF value) {
        return D2D1_COLOR_F{static_cast<float>(GetRValue(value)) / 255.0f,
                            static_cast<float>(GetGValue(value)) / 255.0f,
                            static_cast<float>(GetBValue(value)) / 255.0f, 1.0f};
    };
    // 系统色来源清单（唯一）：背景、主墨、次级墨
    colors.window = normalize(GetSysColor(COLOR_WINDOW));
    colors.window_text = normalize(GetSysColor(COLOR_WINDOWTEXT));
    colors.gray_text = normalize(GetSysColor(COLOR_GRAYTEXT));
    return colors;
}

ThemeTokens HighContrastTokens(const ThemeTokens& base, const HighContrastColors& colors) {
    if (!colors.enabled) {
        return base;
    }
    ThemeTokens tokens = base;
    const D2D1_COLOR_F window = Opaque(colors.window);
    const D2D1_COLOR_F ink = Opaque(colors.window_text);
    const float window_luminance = contrast::RelativeLuminance(window);
    tokens.tone = window_luminance > 0.5f ? Tone::Light : Tone::Dark;

    // 材质：唯一的不透明系统背景，关闭模糊、颗粒、内沿高光与倒影等装饰
    tokens.surface.glass = window;
    tokens.surface.border = ink;
    tokens.surface.inner_shade = Transparent();
    tokens.surface.rim_glow = Transparent();
    tokens.surface.well = window;
    tokens.surface.grain_color = Transparent();
    tokens.surface.grain_alpha = 0.0f;
    tokens.surface.blur = false;
    tokens.surface.reflection_alpha = 0.0f;
    tokens.surface.reflection_height = 0.0f;

    // 墨色：主副墨与系统前景完全一致；三级墨只在系统灰字仍达到 3:1 时使用，
    // 否则退回主墨，保证小字号文本不因用户配色降级为不可读
    tokens.ink.primary = ink;
    tokens.ink.secondary = ink;
    const D2D1_COLOR_F gray = Opaque(colors.gray_text);
    tokens.ink.tertiary =
        contrast::ContrastRatio(contrast::RelativeLuminance(gray), window_luminance) >= 3.0f
            ? gray
            : ink;
    // 高对比下状态不依赖色相：危险、成功与频谱色带统一落到系统墨色
    tokens.ink.danger = ink;
    tokens.ink.success = ink;
    tokens.ink.spectrum_lead = ink;
    tokens.ink.spectrum_tail = ink;
    tokens.ink.spectrum_crest = ink;

    // 中性遮盖表达悬停、选中与按压，层级保持 悬停 < 选中 < 按压
    tokens.interaction.hover = InkTint(ink, 0.12f);
    tokens.interaction.selected = InkTint(ink, 0.20f);
    tokens.interaction.pressed = InkTint(ink, 0.32f);
    tokens.interaction.indicator = ink;
    tokens.interaction.indicator_min_alpha = 1.0f;
    tokens.interaction.chip = ChipTokens{Transparent(), Transparent(), Transparent(), Transparent()};

    tokens.island.surface = window;
    tokens.island.border = ink;
    tokens.island.fill = InkTint(ink, 0.10f);
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = InkTint(ink, 0.55f);
    return tokens;
}

ThemeTokens ResolveSystemTheme(ThemeKind kind, Tone system_tone, SurfaceRole role) {
    return HighContrastTokens(ResolveTheme(kind, system_tone, role),
                              CollectHighContrastColors());
}

Tone DetectSystemTone() {
    DWORD light = 0;
    DWORD size = sizeof(light);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"AppsUseLightTheme",
        RRF_RT_REG_DWORD,
        nullptr,
        &light,
        &size);
    if (status == ERROR_SUCCESS) {
        return light ? Tone::Light : Tone::Dark;
    }
    return Tone::Dark;
}

bool SystemTransparencyEnabled() {
    DWORD enabled = 1;
    DWORD size = sizeof(enabled);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency",
        RRF_RT_REG_DWORD,
        nullptr,
        &enabled,
        &size);
    return status != ERROR_SUCCESS || enabled != 0;
}

ThemeTokens MatteFallback(const ThemeTokens& tokens) {
    ThemeTokens fallback = tokens;
    fallback.surface.blur = false;
    fallback.surface.glass.a = std::min(1.0f, fallback.surface.glass.a + 0.04f);
    fallback.surface.grain_alpha = std::min(1.0f, fallback.surface.grain_alpha + 0.008f);
    // 灵动岛表面与主材质同源：回退后必须一起变实，避免两处材质密度不一致。
    fallback.island.surface = fallback.surface.glass;
    return fallback;
}

bool SameTokens(const ThemeTokens& first, const ThemeTokens& second) {
    // 全字段遍历比较：任一字段差异都视为令牌变化，禁止依赖手工清单漏比
    bool same = true;
    VisitThemeTokens(first, second, [&same](const auto& left, const auto& right) {
        using Field = std::decay_t<decltype(left)>;
        if constexpr (std::is_same_v<Field, D2D1_COLOR_F>) {
            same = same && ColorNear(left, right);
        } else if constexpr (std::is_same_v<Field, float>) {
            same = same && std::abs(left - right) <= 0.0005f;
        } else {
            same = same && left == right;
        }
    });
    return same;
}

Palette MakeWindowPalette(const ThemeTokens& tokens) {
    Palette palette;
    palette.glass = tokens.surface.glass;
    // 浮层与主界面共用角色填充：具体密度由解析器按表面角色决定。
    palette.glass_overlay = tokens.surface.glass;
    palette.glass_border = tokens.surface.border;
    palette.text_primary = tokens.ink.primary;
    palette.text_secondary = tokens.ink.secondary;
    palette.text_tertiary = tokens.ink.tertiary;
    palette.hover = tokens.interaction.hover;
    palette.pressed = tokens.interaction.pressed;
    palette.selected = tokens.interaction.selected;
    palette.danger = tokens.ink.danger;
    palette.success = tokens.ink.success;
    palette.inner_shade = tokens.surface.inner_shade;
    palette.rim_glow = tokens.surface.rim_glow;
    palette.chip = tokens.interaction.chip;
    palette.grain_color = tokens.surface.grain_color;
    palette.well = tokens.surface.well;
    palette.grain_alpha = tokens.surface.grain_alpha;
    palette.indicator = tokens.interaction.indicator;
    palette.indicator_min_alpha = tokens.interaction.indicator_min_alpha;
    palette.reflection_alpha = tokens.surface.reflection_alpha;
    palette.reflection_height = tokens.surface.reflection_height;
    return palette;
}

IslandPalette MakeIslandPaletteView(const ThemeTokens& tokens) {
    IslandPalette island;
    island.glass = tokens.island.surface;
    island.surface = tokens.island.surface;
    island.border = tokens.island.border;
    island.fill = tokens.island.fill;
    island.fill_strong = tokens.island.fill_strong;
    island.text_primary = tokens.ink.primary;
    island.text_secondary = tokens.ink.secondary;
    island.text_tertiary = tokens.ink.tertiary;
    island.separator = tokens.island.separator;
    island.danger = tokens.ink.danger;
    island.success = tokens.ink.success;
    island.spectrum_lead = tokens.ink.spectrum_lead;
    island.spectrum_tail = tokens.ink.spectrum_tail;
    island.spectrum_crest = tokens.ink.spectrum_crest;
    island.inner_shade = tokens.surface.inner_shade;
    island.rim_glow = tokens.surface.rim_glow;
    island.chip = tokens.interaction.chip;
    island.grain_color = tokens.surface.grain_color;
    island.grain_alpha = tokens.surface.grain_alpha;
    return island;
}

const wchar_t* ThemeDisplayName(ThemeKind kind) {
    switch (kind) {
        case ThemeKind::Glass:
            return i18n::Text(i18n::StringId::ThemeGlass);
        case ThemeKind::Frost:
            return i18n::Text(i18n::StringId::ThemeFrost);
        case ThemeKind::Prism:
            return i18n::Text(i18n::StringId::ThemePrism);
        case ThemeKind::Reflection:
            return i18n::Text(i18n::StringId::ThemeReflection);
    }
    return i18n::Text(i18n::StringId::ThemeGlass);
}

const wchar_t* ThemePreferenceValue(ThemeKind kind) {
    switch (kind) {
        case ThemeKind::Glass:
            return L"glass";
        case ThemeKind::Frost:
            return L"frost";
        case ThemeKind::Prism:
            return L"prism";
        case ThemeKind::Reflection:
            return L"reflection";
    }
    return L"glass";
}

bool ParseThemePreference(const std::wstring& value, ThemeKind* out) {
    if (out == nullptr) {
        return false;
    }
    if (value == L"glass") {
        *out = ThemeKind::Glass;
        return true;
    }
    if (value == L"frost") {
        *out = ThemeKind::Frost;
        return true;
    }
    if (value == L"prism") {
        *out = ThemeKind::Prism;
        return true;
    }
    if (value == L"reflection") {
        *out = ThemeKind::Reflection;
        return true;
    }
    return false;
}

}  // namespace gw
