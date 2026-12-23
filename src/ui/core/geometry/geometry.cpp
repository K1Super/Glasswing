#include "ui/core/geometry/geometry.h"

namespace gw {

bool RoundedRectContains(const RectF& rect, float radius, float x, float y) {
    if (x < rect.left || x > rect.right || y < rect.top || y > rect.bottom) {
        return false;
    }
    const float max_radius = std::min(rect.width(), rect.height()) * 0.5f;
    const float r = std::max(0.0f, std::min(radius, max_radius));
    if (r <= 0.0f) {
        return true;
    }
    const float cx = x < rect.left + r ? rect.left + r : (x > rect.right - r ? rect.right - r : x);
    const float cy = y < rect.top + r ? rect.top + r : (y > rect.bottom - r ? rect.bottom - r : y);
    const float dx = x - cx;
    const float dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}

float DipToPx(float dip, unsigned dpi) {
    return dip * static_cast<float>(dpi) / 96.0f;
}

}  // namespace gw
