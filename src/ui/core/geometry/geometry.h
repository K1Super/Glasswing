#pragma once

#include <algorithm>
#include <cmath>

namespace gw {

struct RectF {
    float left{0.0f};
    float top{0.0f};
    float right{0.0f};
    float bottom{0.0f};

    float width() const { return right - left; }
    float height() const { return bottom - top; }
};

bool RoundedRectContains(const RectF& rect, float radius, float x, float y);

float DipToPx(float dip, unsigned dpi);

// 面板定位的轴向钳制：可用区间倒置（面板宽于显示器）时以下界为准，
// 避免 std::clamp 的下界大于上界导致未定义行为。
inline int ClampAxis(int value, int lo, int hi) {
    return std::clamp(value, lo, std::max(lo, hi));
}

}  // namespace gw
