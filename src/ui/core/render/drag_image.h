#pragma once

#include "ui/core/geometry/geometry.h"
#include "base/image.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>

namespace gw {

class Graphics;

namespace drag_image {

// 布局基准：图标位 48dip，其余尺寸与像素缩放都由它推导
inline constexpr float kIconDip = 48.0f;
inline constexpr float kOuterPadDip = 4.0f;
inline constexpr float kLabelGapDip = 5.0f;
inline constexpr float kLabelHeightDip = 20.0f;
inline constexpr float kLabelPadXDip = 10.0f;
inline constexpr float kLabelMinWidthDip = 36.0f;
inline constexpr float kLabelMaxWidthDip = 168.0f;

// OLE 拖拽影像的几何契约：全部以 dip 布局，按图标像素尺寸整体缩放。
// 布局是纯函数并内联在头文件中，组合器与单元测试共用同一套坐标。
struct DragGhostLayout {
    RectF canvas{};  // 影像画布（dip）
    RectF icon{};    // 图标位（dip）
    RectF label{};   // 文件名文字区域（dip，无底板，仅文字与暗影描边）
    POINT offset{};  // 光标锚点（像素）：固定在图标中心，与原生拖拽一致
};

// 文件名宽度按测量文本收放：下限保住单字符形态，上限防长名撑爆拖拽影像
inline float DragGhostLabelWidth(float measured_text_dip) {
    if (measured_text_dip < 0.0f || !std::isfinite(measured_text_dip)) {
        measured_text_dip = 0.0f;
    }
    return std::clamp(measured_text_dip + kLabelPadXDip * 2.0f, kLabelMinWidthDip,
                      kLabelMaxWidthDip);
}

// 入参为原始测量文本宽：宽度换算只在此处做一次，避免调用方重复加衬边
inline DragGhostLayout DragGhostLayoutFor(float measured_text_dip, int icon_px) {
    const float label_w = DragGhostLabelWidth(measured_text_dip);
    const float canvas_w = std::max(kIconDip, label_w) + kOuterPadDip * 2.0f;
    const float canvas_h =
        kOuterPadDip + kIconDip + kLabelGapDip + kLabelHeightDip + kOuterPadDip;
    const float icon_left = (canvas_w - kIconDip) * 0.5f;
    DragGhostLayout layout;
    layout.canvas = {0.0f, 0.0f, canvas_w, canvas_h};
    layout.icon = {icon_left, kOuterPadDip, icon_left + kIconDip, kOuterPadDip + kIconDip};
    layout.label = {(canvas_w - label_w) * 0.5f, kOuterPadDip + kIconDip + kLabelGapDip,
                    (canvas_w + label_w) * 0.5f,
                    kOuterPadDip + kIconDip + kLabelGapDip + kLabelHeightDip};
    const float scale = static_cast<float>(icon_px) / kIconDip;
    layout.offset.x = static_cast<LONG>(std::lround(canvas_w * 0.5f * scale));
    layout.offset.y =
        static_cast<LONG>(std::lround((kOuterPadDip + kIconDip * 0.5f) * scale));
    return layout;
}

struct DragGhost {
    ImageRef image;  // 预乘 BGRA，与界面位图同一像素约定
    POINT offset{};  // 光标锚点（像素），与影像成对交付
};

// 离屏合成拖拽影像：真实图标或占位字形 + 系统式文件名文字（无背景），一次绘制完整交付。
// 全程本地光栅化、零外壳调用；图标缓存未命中时也能给出完整拖拽视觉。
// 任一环节失败返回空 image，调用方退回原始图标像素。
DragGhost ComposeFileDragImage(Graphics& graphics,
                               const ImageRef& icon,
                               const std::wstring& display_name,
                               bool folder,
                               int icon_px);

}  // namespace drag_image

}  // namespace gw
