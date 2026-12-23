#include "ui/core/theme/theme.h"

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

struct RoleRange {
    float base;
    float cap;
};

RoleRange RangeFor(SurfaceRole role) {
    switch (role) {
        case SurfaceRole::Dock:
            return {0.04f, 0.46f};
        case SurfaceRole::IslandCapsule:
            return {0.04f, 0.40f};
        case SurfaceRole::IslandPanel:
            return {0.06f, 0.52f};
        case SurfaceRole::Menu:
        case SurfaceRole::Tooltip:
        case SurfaceRole::Preview:
            return {0.86f, 0.88f};
    }
    return {0.04f, 0.46f};
}

bool DenseRole(SurfaceRole role) {
    return role == SurfaceRole::Menu || role == SurfaceRole::Tooltip ||
           role == SurfaceRole::Preview;
}

struct ScrimSolution {
    float alpha;
    bool feasible;
};

// 治理器先保证最坏分位下所有文字角色都能被抬到对比下限：
// 浅墨的极限是白，深墨的极限是黑；极限仍不达标才判定该色调不可行。
ScrimSolution SolveScrim(Tone tone, float adverse_luminance, float base, float cap) {
    const float cover = tone == Tone::Dark ? 0.0f : 1.0f;
    for (float alpha = base; alpha <= cap + 0.0001f; alpha += 0.01f) {
        const float background =
            contrast::EffectiveLuminance(adverse_luminance, cover, alpha);
        const float extreme = tone == Tone::Dark ? 1.0f : 0.0f;
        if (contrast::ContrastRatio(extreme, background) >= 4.5f) {
            return {alpha, true};
        }
    }
    return {cap, false};
}

Tone ChooseTone(SurfaceRole role,
                const SceneSample& sample,
                Tone preferred,
                Tone system_tone) {
    if (!sample.valid) {
        return system_tone;
    }
    const RoleRange range = RangeFor(role);
    const ScrimSolution dark = SolveScrim(Tone::Dark, sample.p90, range.base, range.cap);
    const ScrimSolution light = SolveScrim(Tone::Light, sample.p10, range.base, range.cap);
    if (!dark.feasible && !light.feasible) {
        return preferred;
    }
    if (!dark.feasible) {
        return Tone::Light;
    }
    if (!light.feasible) {
        return Tone::Dark;
    }
    // 滞回带 0.06：环境在临界点抖动时不会来回翻色。
    if (preferred == Tone::Dark && dark.alpha <= light.alpha + 0.06f) {
        return Tone::Dark;
    }
    if (preferred == Tone::Light && light.alpha <= dark.alpha + 0.06f) {
        return Tone::Light;
    }
    return dark.alpha <= light.alpha ? Tone::Dark : Tone::Light;
}

D2D1_COLOR_F LiftInk(D2D1_COLOR_F color, float background, float ratio, bool light_ink) {
    const float target = contrast::RequiredInkLuminance(background, ratio, light_ink);
    return contrast::LiftTowardLuminance(color, target, light_ink);
}

D2D1_COLOR_F LiftStatus(D2D1_COLOR_F color,
                        float background,
                        bool light_ink,
                        float floor_ratio) {
    if (contrast::ContrastRatio(contrast::RelativeLuminance(color), background) >=
        floor_ratio) {
        return color;
    }
    const float target =
        contrast::RequiredInkLuminance(background, floor_ratio, light_ink);
    return contrast::LiftTowardLuminance(color, target, light_ink);
}

ThemeTokens GlassTokens(Tone tone, SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Glass;
    tokens.tone = tone;
    const bool light = tone == Tone::Light;

    if (role == SurfaceRole::Dock) {
        // 任务栏保持近乎全透的无色玻璃，桌面内容由合成器直接透出。
        tokens.surface.glass = Black(1.0f / 255.0f);
    } else if (role == SurfaceRole::IslandCapsule || role == SurfaceRole::IslandPanel) {
        // 灵动岛叠一层极淡中性烟灰，保证圆角表面在任意应用窗口之上可辨识。
        tokens.surface.glass = light ? Rgba8(10, 10, 10, 0.30f) : Rgba8(8, 8, 8, 0.36f);
    } else {
        tokens.surface.glass = light ? Rgba8(16, 16, 16, 0.46f) : Rgba8(12, 12, 12, 0.52f);
    }

    tokens.surface.border = light ? White(0.30f) : White(0.24f);
    tokens.surface.inner_shade = Transparent();
    tokens.surface.rim_glow = Transparent();
    tokens.surface.well = light ? Rgba8(16, 16, 16) : Rgba8(12, 12, 12);
    tokens.surface.grain_color = Transparent();
    tokens.surface.grain_alpha = 0.0f;
    tokens.surface.blur = false;
    tokens.surface.luminance = 0.5f;

    tokens.ink.primary = Rgba8(245, 245, 245);
    tokens.ink.secondary = Rgba8(196, 196, 196);
    tokens.ink.tertiary = Rgba8(142, 142, 142);
    tokens.ink.danger = Rgba8(255, 138, 138);
    tokens.ink.success = Rgba8(98, 214, 180);

    tokens.interaction.hover = White(0.10f);
    tokens.interaction.selected = White(0.16f);
    tokens.interaction.pressed = White(0.20f);
    tokens.interaction.chip = FlatChip();
    tokens.interaction.indicator = tokens.ink.secondary;
    tokens.interaction.indicator_min_alpha = 0.42f;

    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

ThemeTokens FrostTokens(Tone tone, SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Frost;
    tokens.tone = tone;
    const bool light = tone == Tone::Light;
    const bool dense = DenseRole(role);

    // 深色磨砂必须达到 0.88 才能在纯白背板上守住危险色 3.0 与三级文字 3.2；
    // 浅色磨砂 0.68 已满足深墨下限，保留更多背板透出。
    const float alpha = dense ? (light ? 0.86f : 0.92f) : (light ? 0.68f : 0.88f);
    tokens.surface.glass = light ? White(alpha) : Rgba8(10, 10, 10, alpha);
    tokens.surface.border = light ? Rgba8(10, 10, 10, 0.15f) : White(0.22f);
    tokens.surface.inner_shade = light ? Black(0.04f) : Transparent();
    tokens.surface.rim_glow = Transparent();
    tokens.surface.well = light ? Rgba8(226, 226, 226) : Rgba8(16, 16, 16);
    tokens.surface.grain_color = light ? Black() : White();
    tokens.surface.grain_alpha = (light ? 0.018f : 0.028f) * (dense ? 0.5f : 1.0f);
    tokens.surface.blur = true;

    tokens.ink.primary = light ? Rgba8(20, 20, 20) : White();
    tokens.ink.secondary = light ? Rgba8(58, 58, 58) : Rgba8(230, 230, 230);
    tokens.ink.tertiary = light ? Rgba8(92, 92, 92) : Rgba8(207, 207, 207);
    tokens.ink.danger = light ? Rgba8(194, 43, 43) : Rgba8(255, 163, 163);
    tokens.ink.success = light ? Rgba8(14, 122, 88) : Rgba8(98, 214, 180);

    tokens.interaction.hover = light ? Black(0.05f) : White(0.10f);
    tokens.interaction.selected = light ? Black(0.07f) : White(0.14f);
    tokens.interaction.pressed = light ? Black(0.09f) : White(0.18f);
    tokens.interaction.chip = FlatChip();
    tokens.interaction.indicator = tokens.ink.primary;
    tokens.interaction.indicator_min_alpha = 0.72f;

    const float fill_luminance = light ? 1.0f : contrast::RelativeLuminance(tokens.surface.glass);
    tokens.surface.luminance = (1.0f - alpha) * 0.18f + alpha * fill_luminance;

    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

ThemeTokens AdaptiveTokens(Tone tone,
                           SurfaceRole role,
                           const SceneSample& sample) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Adaptive;
    tokens.tone = tone;
    const bool light_ink = tone == Tone::Dark;
    const bool dense = DenseRole(role);
    tokens.surface.rim_glow = Transparent();
    tokens.interaction.chip = FlatChip();

    if (dense) {
        // 浮层内容密度高且无法预知落点背景：用固定的高遮盖材质保证最坏情况可读。
        const float alpha = light_ink ? 0.86f : 0.88f;
        tokens.surface.glass = light_ink ? Black(alpha) : White(alpha);
        tokens.ink.primary = light_ink ? White() : Rgba8(20, 20, 20);
        tokens.ink.secondary = light_ink ? Rgba8(230, 230, 230) : Rgba8(58, 58, 58);
        tokens.ink.tertiary = light_ink ? Rgba8(207, 207, 207) : Rgba8(92, 92, 92);
        tokens.ink.danger = light_ink ? Rgba8(255, 163, 163) : Rgba8(194, 43, 43);
        tokens.ink.success = light_ink ? Rgba8(98, 214, 180) : Rgba8(14, 122, 88);
        tokens.surface.border = light_ink ? White(0.24f) : Rgba8(10, 10, 10, 0.15f);
        tokens.surface.inner_shade = light_ink ? Transparent() : Black(0.04f);
        tokens.surface.well = light_ink ? Rgba8(16, 16, 16) : Rgba8(226, 226, 226);
        tokens.surface.luminance =
            (1.0f - alpha) * 0.5f + alpha * (light_ink ? 0.0f : 1.0f);
        tokens.interaction.hover = light_ink ? White(0.10f) : Black(0.05f);
        tokens.interaction.selected = light_ink ? White(0.14f) : Black(0.07f);
        tokens.interaction.pressed = light_ink ? White(0.18f) : Black(0.09f);
        tokens.interaction.indicator = tokens.ink.primary;
        tokens.interaction.indicator_min_alpha = 0.72f;
    } else {
        const RoleRange range = RangeFor(role);
        const float adverse = sample.valid ? (light_ink ? sample.p90 : sample.p10) : 0.5f;
        const ScrimSolution solved =
            SolveScrim(tone, adverse, range.base, range.cap);
        const float cover = light_ink ? 0.0f : 1.0f;
        const float background =
            contrast::EffectiveLuminance(adverse, cover, solved.alpha);

        tokens.surface.glass = light_ink ? Black(solved.alpha) : White(solved.alpha);
        tokens.surface.border = light_ink ? White(0.28f) : Rgba8(10, 10, 10, 0.18f);
        tokens.surface.inner_shade = Transparent();
        tokens.surface.well = light_ink ? Rgba8(18, 18, 18) : Rgba8(230, 230, 230);
        tokens.surface.grain_color = Transparent();
        tokens.surface.grain_alpha = 0.0f;
        tokens.surface.blur = false;
        tokens.surface.luminance = background;

        const D2D1_COLOR_F nominal_primary = light_ink ? Rgba8(245, 245, 245) : Rgba8(20, 20, 20);
        const D2D1_COLOR_F nominal_secondary = light_ink ? Rgba8(200, 200, 200) : Rgba8(63, 63, 63);
        const D2D1_COLOR_F nominal_tertiary = light_ink ? Rgba8(154, 154, 154) : Rgba8(102, 102, 102);
        tokens.ink.primary = LiftInk(nominal_primary, background, 4.5f, light_ink);
        tokens.ink.secondary = LiftInk(nominal_secondary, background, 4.5f, light_ink);
        tokens.ink.tertiary = LiftInk(nominal_tertiary, background, 3.2f, light_ink);
        tokens.ink.danger = LiftStatus(light_ink ? Rgba8(255, 138, 138) : Rgba8(194, 43, 43),
                                       background, light_ink, 3.0f);
        tokens.ink.success = LiftStatus(light_ink ? Rgba8(98, 214, 180) : Rgba8(14, 122, 88),
                                        background, light_ink, 3.0f);

        tokens.interaction.hover = light_ink ? White(0.10f) : Black(0.06f);
        tokens.interaction.selected = light_ink ? White(0.14f) : Black(0.08f);
        tokens.interaction.pressed = light_ink ? White(0.18f) : Black(0.10f);
        tokens.interaction.indicator = tokens.ink.primary;
        tokens.interaction.indicator_min_alpha = 0.72f;
    }

    // 浮层继承父表面色调；系统色调只作为调用方传入 preferred_tone 的初始基准。
    tokens.island.surface = tokens.surface.glass;
    tokens.island.border = tokens.surface.border;
    tokens.island.fill = tokens.interaction.hover;
    tokens.island.fill_strong = tokens.interaction.selected;
    tokens.island.separator = tokens.surface.border;
    return tokens;
}

// 棱镜主题：深色中性玻璃叠内沿柔光与发丝亮边，交互胶囊使用三段渐变与上下内沿高光。
// 材质密度按表面角色分层：底栏最透、灵动岛次之、浮层最实。
ThemeTokens PrismTokens(SurfaceRole role) {
    ThemeTokens tokens;
    tokens.kind = ThemeKind::Prism;
    // 棱镜材质始终是深色玻璃配浅墨：与系统色调无关，也不采样环境光。
    tokens.tone = Tone::Dark;
    const bool dense = DenseRole(role);
    float alpha = 0.10f;
    if (role == SurfaceRole::IslandCapsule) {
        alpha = 0.24f;
    } else if (role == SurfaceRole::IslandPanel) {
        alpha = 0.34f;
    } else if (dense) {
        alpha = 0.72f;
    }
    tokens.surface.glass = Black(alpha);
    tokens.surface.border = White(dense ? 0.22f : 0.34f);
    tokens.surface.inner_shade = Transparent();
    tokens.surface.rim_glow = White(dense ? 0.18f : 0.30f);
    tokens.surface.well = Rgba8(12, 12, 12);
    tokens.surface.grain_color = Transparent();
    tokens.surface.grain_alpha = 0.0f;
    // 底栏与灵动岛使用真实背板模糊；系统关闭透明效果时由哑光退路接管。
    tokens.surface.blur = true;
    tokens.surface.luminance = (1.0f - alpha) * 0.5f;

    tokens.ink.primary = Rgba8(245, 245, 245);
    tokens.ink.secondary = Rgba8(196, 196, 196);
    tokens.ink.tertiary = Rgba8(142, 142, 142);
    tokens.ink.danger = Rgba8(255, 138, 138);
    tokens.ink.success = Rgba8(98, 214, 180);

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

ThemeTokens ReflectionTokens(Tone system_tone,
                             SurfaceRole role,
                             const SceneSample& sample,
                             Tone preferred_tone) {
    if (role == SurfaceRole::Dock) {
        // 任务栏完全去掉背板，只保留自适应墨色以维持指示与空态可读；
        // 图标倒影由绘制层按图标自身颜色镜像，不引入任何底色或色晕。
        const Tone tone = ChooseTone(SurfaceRole::Dock, sample, preferred_tone, system_tone);
        ThemeTokens tokens = AdaptiveTokens(tone, SurfaceRole::Dock, sample);
        tokens.kind = ThemeKind::Reflection;
        tokens.surface.glass = Transparent();
        tokens.surface.border = Transparent();
        tokens.surface.inner_shade = Transparent();
        tokens.surface.grain_color = Transparent();
        tokens.surface.grain_alpha = 0.0f;
        tokens.surface.blur = false;
        tokens.surface.reflection_alpha = 0.20f;
        tokens.surface.reflection_height = 0.40f;
        return tokens;
    }
    // 灵动岛与浮层保持光感玻璃：用户要求灵动岛不变，浮层需要可读背景。
    ThemeTokens tokens = GlassTokens(system_tone, role);
    tokens.kind = ThemeKind::Reflection;
    return tokens;
}

}  // namespace

ThemeTokens ResolveTheme(ThemeKind kind,
                         Tone system_tone,
                         SurfaceRole role,
                         const SceneSample& sample,
                         Tone preferred_tone) {
    if (kind == ThemeKind::Glass) {
        return GlassTokens(system_tone, role);
    }
    if (kind == ThemeKind::Frost) {
        return FrostTokens(system_tone, role);
    }
    if (kind == ThemeKind::Reflection) {
        return ReflectionTokens(system_tone, role, sample, preferred_tone);
    }
    if (kind == ThemeKind::Prism) {
        return PrismTokens(role);
    }
    if (DenseRole(role)) {
        // 浮层继承父表面已解析的色调，保证任务栏与菜单、提示、预览不出现明暗断层。
        return AdaptiveTokens(preferred_tone, role, sample);
    }
    const Tone tone = ChooseTone(role, sample, preferred_tone, system_tone);
    return AdaptiveTokens(tone, role, sample);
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
    fallback.surface.glass.a =
        std::min(1.0f, fallback.surface.glass.a + 0.04f);
    fallback.surface.grain_alpha =
        std::min(1.0f, fallback.surface.grain_alpha + 0.008f);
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
    island.inner_shade = tokens.surface.inner_shade;
    island.rim_glow = tokens.surface.rim_glow;
    island.chip = tokens.interaction.chip;
    island.grain_color = tokens.surface.grain_color;
    island.grain_alpha = tokens.surface.grain_alpha;
    return island;
}

ThemeSignature ResolveThemeSignature(ThemeKind kind,
                                     Tone system_tone,
                                     SurfaceRole role,
                                     const SceneSample& sample,
                                     Tone preferred_tone) {
    const ThemeTokens tokens = ResolveTheme(kind, system_tone, role, sample, preferred_tone);
    ThemeSignature signature;
    signature.tone = tokens.tone;
    signature.background = tokens.surface.luminance;
    // 浮影任务栏把玻璃置为全透明：透明度不产生任何可见变化，不能参与判定
    signature.glass_alpha = tokens.surface.glass.a;
    return signature;
}

const wchar_t* ThemeDisplayName(ThemeKind kind) {    switch (kind) {
        case ThemeKind::Glass:
            return L"光感";
        case ThemeKind::Frost:
            return L"磨砂";
        case ThemeKind::Adaptive:
            return L"自适应";
        case ThemeKind::Reflection:
            return L"浮影";
        case ThemeKind::Prism:
            return L"棱镜";
    }
    return L"自适应";
}

const wchar_t* ThemePreferenceValue(ThemeKind kind) {
    switch (kind) {
        case ThemeKind::Glass:
            return L"glass";
        case ThemeKind::Frost:
            return L"frost";
        case ThemeKind::Adaptive:
            return L"adaptive";
        case ThemeKind::Reflection:
            return L"reflection";
        case ThemeKind::Prism:
            return L"prism";
    }
    return L"adaptive";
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
    if (value == L"adaptive") {
        *out = ThemeKind::Adaptive;
        return true;
    }
    if (value == L"reflection") {
        *out = ThemeKind::Reflection;
        return true;
    }
    if (value == L"prism") {
        *out = ThemeKind::Prism;
        return true;
    }
    return false;
}

}  // namespace gw
