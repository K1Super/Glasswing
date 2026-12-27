#pragma once

#include <windows.h>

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

// 像素到 DIP 的唯一换算入口：命中、拖拽收尾与悬浮判定共用。
// DPI 变化后只需传入新的 DPI，坐标语义不需要重新学习。
inline POINT DipPointFromPixels(POINT point, unsigned dpi) {
    const float unit = static_cast<float>(dpi > 0 ? dpi : 96);
    return POINT{static_cast<LONG>(std::lround(static_cast<float>(point.x) * 96.0f / unit)),
                 static_cast<LONG>(std::lround(static_cast<float>(point.y) * 96.0f / unit))};
}

}  // namespace gw
