#include "ui/core/theme/theme_transition.h"

#include "ui/core/theme/contrast.h"

#include <algorithm>
#include <cmath>
#include <type_traits>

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
    // 全字段遍历：颜色线性插值、连续标量插值，枚举与离散字段取目标
    VisitThemeTokens(from, to, tokens, [t](const auto& first, const auto& second, auto& out) {
        using Field = std::decay_t<decltype(first)>;
        if constexpr (std::is_same_v<Field, D2D1_COLOR_F>) {
            out = MixColor(first, second, t);
        } else if constexpr (std::is_same_v<Field, float>) {
            out = MixUnit(first, second, t);
        } else {
            out = second;
        }
    });
    // 颗粒颜色直接取目标值：颗粒是静态瓦片，逐帧插值会让缓存键失效并反复重建位图。
    // 颗粒不透明度仍在过渡，极性跟随目标材质即可。
    tokens.surface.grain_color = to.surface.grain_color;
    // 模糊在任一端开启时保持开启：过渡中途关闭会让背板瞬间变实
    tokens.surface.blur = from.surface.blur || to.surface.blur;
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
