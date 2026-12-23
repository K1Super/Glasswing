#pragma once

// 灵动岛绘制工具：颜色合成与矩形内缩，全部为无状态内联函数。
#include "ui/core/geometry/geometry.h"

#include <d2d1helper.h>

#include <algorithm>
#include <string>

namespace gw::island_draw {

inline D2D1_COLOR_F WithAlpha(const D2D1_COLOR_F& color, float alpha) {
    return D2D1::ColorF(color.r, color.g, color.b, std::clamp(alpha, 0.0f, 1.0f));
}

inline D2D1_COLOR_F ScaleAlpha(const D2D1_COLOR_F& color, float factor) {
    return D2D1::ColorF(color.r, color.g, color.b,
                        std::clamp(color.a * factor, 0.0f, 1.0f));
}

inline RectF Inset(const RectF& rect, float amount) {
    return {rect.left + amount, rect.top + amount, rect.right - amount, rect.bottom - amount};
}

inline RectF CenterRect(float center_x, float center_y, float width, float height) {
    return {center_x - width * 0.5f, center_y - height * 0.5f, center_x + width * 0.5f,
            center_y + height * 0.5f};
}

inline D2D1_COLOR_F MixColor(const D2D1_COLOR_F& from,
                             const D2D1_COLOR_F& to,
                             float amount) {
    const float unit = std::clamp(amount, 0.0f, 1.0f);
    return D2D1::ColorF(from.r + (to.r - from.r) * unit, from.g + (to.g - from.g) * unit,
                        from.b + (to.b - from.b) * unit,
                        from.a + (to.a - from.a) * unit);
}

// 列表、暂存格与拖拽影像共用同一显示名：去掉目录与末尾分隔符，
// 保留完整文件名与后缀，盘符根目录保留原路径
inline std::wstring FileDisplayName(const std::wstring& path) {
    size_t end = path.size();
    while (end > 0 && (path[end - 1] == L'\\' || path[end - 1] == L'/')) {
        --end;
    }
    if (end == 0) {
        return path;
    }
    const size_t slash = path.find_last_of(L"\\/", end - 1);
    const size_t start = slash == std::wstring::npos ? 0 : slash + 1;
    const std::wstring name = path.substr(start, end - start);
    if (name.empty() || (name.size() == 2 && name[1] == L':')) {
        return path;
    }
    return name;
}

}  // namespace gw::island_draw
