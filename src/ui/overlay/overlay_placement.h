#pragma once

// 浮层定位：菜单与提示共用同一套锚点、翻转与工作区夹取规则。
// 输入全部为像素值；DPI/显示器变化只是重新提供缩放后的尺寸与工作区，
// 不变量是输出矩形始终完整落在工作区内且尺寸不被裁剪。
#include "ui/core/geometry/geometry.h"

#include <windows.h>

namespace gw {

enum class OverlayAnchorMode {
    // 任务栏图标菜单：水平居中于锚点上方，上方放不下时翻到下方
    AboveAnchor,
    // 上下文菜单与系统一致：面板左上角落在锚点（光标）位置
    AtAnchor,
};

inline RECT PlaceOverlay(const RECT& anchor,
                         int width_px,
                         int height_px,
                         const RECT& work,
                         int gap_px,
                         OverlayAnchorMode mode) {
    int x = (anchor.left + anchor.right) / 2 - width_px / 2;
    int y = anchor.top - gap_px - height_px;
    if (mode == OverlayAnchorMode::AtAnchor) {
        x = anchor.left;
        y = anchor.top;
    } else if (y < work.top + 4) {
        y = anchor.bottom + gap_px;
    }
    x = ClampAxis(x, work.left + 4, work.right - width_px - 4);
    y = ClampAxis(y, work.top + 4, work.bottom - height_px - 4);
    return RECT{x, y, x + width_px, y + height_px};
}

}  // namespace gw
