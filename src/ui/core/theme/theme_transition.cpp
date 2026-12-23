#include "ui/core/theme/theme_transition.h"

#include "ui/core/theme/contrast.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

float MixUnit(float from, float to, float unit) {
    return from + (to - from) * unit;
}

D2D1_COLOR_F MixColor(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to, float unit) {
    return contrast::Quantize(contrast::MixLinear(from, to, unit));
}

}  // namespace

ThemeTokens MixTokens(const ThemeTokens& from, const ThemeTokens& to, float unit) {
    const float t = std::clamp(unit, 0.0f, 1.0f);
    ThemeTokens tokens = to;
    tokens.surface.glass = MixColor(from.surface.glass, to.surface.glass, t);
    tokens.surface.border = MixColor(from.surface.border, to.surface.border, t);
    tokens.surface.inner_shade = MixColor(from.surface.inner_shade, to.surface.inner_shade, t);
    tokens.surface.well = MixColor(from.surface.well, to.surface.well, t);
    // 颗粒颜色直接取目标值：颗粒是静态瓦片，逐帧插值会让缓存键失效并反复重建位图。
    // 颗粒不透明度仍在过渡，极性跟随目标材质即可。
    tokens.surface.grain_color = to.surface.grain_color;
    tokens.surface.grain_alpha =
        MixUnit(from.surface.grain_alpha, to.surface.grain_alpha, t);
    // 模糊是窗口级开关：切换时先挂后摘，避免材质淡入期间背板仍是实色。
    tokens.surface.blur = from.surface.blur || to.surface.blur;
    tokens.surface.luminance = MixUnit(from.surface.luminance, to.surface.luminance, t);
    tokens.surface.reflection_alpha =
        MixUnit(from.surface.reflection_alpha, to.surface.reflection_alpha, t);
    tokens.surface.reflection_height =
        MixUnit(from.surface.reflection_height, to.surface.reflection_height, t);

    tokens.ink.primary = MixColor(from.ink.primary, to.ink.primary, t);
    tokens.ink.secondary = MixColor(from.ink.secondary, to.ink.secondary, t);
    tokens.ink.tertiary = MixColor(from.ink.tertiary, to.ink.tertiary, t);
    tokens.ink.danger = MixColor(from.ink.danger, to.ink.danger, t);
    tokens.ink.success = MixColor(from.ink.success, to.ink.success, t);

    tokens.interaction.hover = MixColor(from.interaction.hover, to.interaction.hover, t);
    tokens.interaction.pressed = MixColor(from.interaction.pressed, to.interaction.pressed, t);
    tokens.interaction.selected = MixColor(from.interaction.selected, to.interaction.selected, t);
    tokens.interaction.indicator =
        MixColor(from.interaction.indicator, to.interaction.indicator, t);
    tokens.interaction.indicator_min_alpha =
        MixUnit(from.interaction.indicator_min_alpha,
                to.interaction.indicator_min_alpha, t);

    tokens.island.surface = MixColor(from.island.surface, to.island.surface, t);
    tokens.island.border = MixColor(from.island.border, to.island.border, t);
    tokens.island.fill = MixColor(from.island.fill, to.island.fill, t);
    tokens.island.fill_strong = MixColor(from.island.fill_strong, to.island.fill_strong, t);
    tokens.island.separator = MixColor(from.island.separator, to.island.separator, t);
    return tokens;
}

void ThemeTransition::Snap(const ThemeTokens& tokens) {
    from_ = tokens;
    to_ = tokens;
    running_ = false;
    started_ = 0.0;
}

void ThemeTransition::Start(const ThemeTokens& target, double now, bool animate) {
    if (running_ && SameTokens(to_, target)) {
        return;
    }
    from_ = running_ ? Sample(now) : to_;
    to_ = target;
    started_ = now;
    running_ = animate && !SameTokens(from_, to_);
    if (!running_) {
        from_ = to_;
    }
}

ThemeTokens ThemeTransition::Sample(double now) const {
    if (!running_) {
        return to_;
    }
    const float unit = Progress(now);
    if (unit >= 1.0f) {
        return to_;
    }
    const float eased = 1.0f - std::pow(1.0f - unit, 3.0f);
    return MixTokens(from_, to_, eased);
}

bool ThemeTransition::active(double now) const {
    return running_ && (now - started_) < static_cast<double>(kDurationSeconds);
}

float ThemeTransition::Progress(double now) const {
    if (!running_) {
        return 1.0f;
    }
    return std::clamp(static_cast<float>((now - started_) / kDurationSeconds), 0.0f, 1.0f);
}

}  // namespace gw
