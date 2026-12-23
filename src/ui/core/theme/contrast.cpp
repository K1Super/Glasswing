#include "ui/core/theme/contrast.h"

#include <algorithm>
#include <cmath>

namespace gw::contrast {
namespace {

D2D1_COLOR_F Rgba(float r, float g, float b, float a) {
    return D2D1_COLOR_F{r, g, b, a};
}

}  // namespace

float SrgbToLinear(float value) {
    const float channel = std::clamp(value, 0.0f, 1.0f);
    if (channel <= 0.04045f) {
        return channel / 12.92f;
    }
    return std::pow((channel + 0.055f) / 1.055f, 2.4f);
}

float LinearToSrgb(float value) {
    const float channel = std::clamp(value, 0.0f, 1.0f);
    if (channel <= 0.0031308f) {
        return channel * 12.92f;
    }
    return 1.055f * std::pow(channel, 1.0f / 2.4f) - 0.055f;
}

float RelativeLuminance(const D2D1_COLOR_F& color) {
    return 0.2126f * SrgbToLinear(color.r) + 0.7152f * SrgbToLinear(color.g) +
           0.0722f * SrgbToLinear(color.b);
}

float ContrastRatio(float first_luminance, float second_luminance) {
    const float high = std::max(first_luminance, second_luminance);
    const float low = std::min(first_luminance, second_luminance);
    return (high + 0.05f) / (low + 0.05f);
}

float EffectiveLuminance(float backdrop_luminance, float cover_luminance, float cover_alpha) {
    const float alpha = std::clamp(cover_alpha, 0.0f, 1.0f);
    return (1.0f - alpha) * backdrop_luminance + alpha * cover_luminance;
}

D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& color, float alpha) {
    return Rgba(color.r, color.g, color.b, std::clamp(alpha, 0.0f, 1.0f));
}

D2D1_COLOR_F CompositeOver(const D2D1_COLOR_F& top, const D2D1_COLOR_F& bottom) {
    const float alpha = std::clamp(top.a, 0.0f, 1.0f);
    return Rgba(top.r * alpha + bottom.r * (1.0f - alpha),
                top.g * alpha + bottom.g * (1.0f - alpha),
                top.b * alpha + bottom.b * (1.0f - alpha),
                alpha + bottom.a * (1.0f - alpha));
}

D2D1_COLOR_F MixLinear(const D2D1_COLOR_F& from, const D2D1_COLOR_F& to, float unit) {
    const float t = std::clamp(unit, 0.0f, 1.0f);
    return Rgba(LinearToSrgb(SrgbToLinear(from.r) * (1.0f - t) + SrgbToLinear(to.r) * t),
                LinearToSrgb(SrgbToLinear(from.g) * (1.0f - t) + SrgbToLinear(to.g) * t),
                LinearToSrgb(SrgbToLinear(from.b) * (1.0f - t) + SrgbToLinear(to.b) * t),
                from.a * (1.0f - t) + to.a * t);
}

D2D1_COLOR_F Quantize(const D2D1_COLOR_F& color) {
    const auto channel = [](float value) {
        return std::round(std::clamp(value, 0.0f, 1.0f) * 255.0f) / 255.0f;
    };
    return Rgba(channel(color.r), channel(color.g), channel(color.b), channel(color.a));
}

float RequiredInkLuminance(float background_luminance, float ratio, bool light_ink) {
    if (ratio <= 0.0f) {
        return light_ink ? 0.0f : 1.0f;
    }
    const float value = light_ink ? ratio * (background_luminance + 0.05f) - 0.05f
                                  : (background_luminance + 0.05f) / ratio - 0.05f;
    return std::clamp(value, 0.0f, 1.0f);
}

D2D1_COLOR_F LiftTowardLuminance(const D2D1_COLOR_F& color,
                                 float target_luminance,
                                 bool light_ink) {
    const float current = RelativeLuminance(color);
    if (light_ink ? current >= target_luminance : current <= target_luminance) {
        return color;
    }
    const D2D1_COLOR_F anchor = light_ink ? Rgba(1.0f, 1.0f, 1.0f, color.a)
                                          : Rgba(0.0f, 0.0f, 0.0f, color.a);
    float low = 0.0f;
    float high = 1.0f;
    D2D1_COLOR_F best = anchor;
    // 亮度沿锚点单调变化：二分到足够精度即可，避免对每个角色做逐像素搜索。
    for (int step = 0; step < 20; ++step) {
        const float middle = (low + high) * 0.5f;
        const D2D1_COLOR_F candidate = MixLinear(color, anchor, middle);
        const float luminance = RelativeLuminance(candidate);
        const bool reached = light_ink ? luminance >= target_luminance
                                       : luminance <= target_luminance;
        if (reached) {
            best = candidate;
            high = middle;
        } else {
            low = middle;
        }
    }
    return best;
}

}  // namespace gw::contrast
