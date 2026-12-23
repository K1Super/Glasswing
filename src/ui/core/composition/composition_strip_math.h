#pragma once

#include <algorithm>

namespace gw {

// 条带表面容纳三份同相内容：任意起播相位都能覆盖视口，循环回绕前后画面一致；
// 周期 = 实测文字宽 + 间隔，时长由速度推导，体系内不出现帧率常量。
inline constexpr int kMarqueeStripCopies = 3;

struct MarqueeStripGeometry {
    float cycle_dip{0.0f};
    float strip_width_dip{0.0f};
    float duration_seconds{0.0f};
};

inline MarqueeStripGeometry ComputeMarqueeStripGeometry(float text_width_dip,
                                                       float speed_dip_per_second,
                                                       float gap_dip) {
    MarqueeStripGeometry geometry;
    const float width = std::max(0.0f, text_width_dip);
    const float gap = std::max(0.0f, gap_dip);
    geometry.cycle_dip = width + gap;
    geometry.strip_width_dip = geometry.cycle_dip * static_cast<float>(kMarqueeStripCopies);
    geometry.duration_seconds =
        speed_dip_per_second > 0.0f ? geometry.cycle_dip / speed_dip_per_second : 0.0f;
    return geometry;
}

// 视口两端固定淡出的渐变停靠点：alpha 0 → 1 → 1 → 0；
// 淡出宽度按视口宽的一半封顶，窄视口仍保留实心可读区。
struct MarqueeFadeStops {
    float offset[4]{0.0f, 0.0f, 1.0f, 1.0f};
    float alpha[4]{1.0f, 1.0f, 1.0f, 1.0f};
};

inline MarqueeFadeStops ComputeMarqueeFadeStops(float viewport_width_dip, float fade_dip) {
    MarqueeFadeStops stops;
    if (!(viewport_width_dip > 0.0f)) {
        return stops;
    }
    const float clamped = std::clamp(fade_dip, 0.0f, viewport_width_dip * 0.5f);
    if (!(clamped > 0.0f)) {
        return stops;
    }
    const float edge = clamped / viewport_width_dip;
    stops.offset[0] = 0.0f;
    stops.offset[1] = edge;
    stops.offset[2] = 1.0f - edge;
    stops.offset[3] = 1.0f;
    stops.alpha[0] = 0.0f;
    stops.alpha[1] = 1.0f;
    stops.alpha[2] = 1.0f;
    stops.alpha[3] = 0.0f;
    return stops;
}

}  // namespace gw
