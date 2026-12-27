#pragma once

// 绘制调用预算：按窗口类别声明固定开销与逐元素额度，测试对元素数量穷举。
// 预算只约束自有绘制路径的上限，不统计 D2D/CRT 内部调用；新增绘制类别
// 必须同时登记固定开销与元素额度，禁止用单一固定数字覆盖可变内容。
#include "ui/core/window/frame_driver.h"

#include <algorithm>

namespace gw {

struct SceneElementCounts {
    int surfaces{0};
    int icons{0};
    int text_runs{0};
    int shapes{0};
    int layers{0};

    bool operator==(const SceneElementCounts& other) const = default;
};

inline int SceneBaseDrawCalls(FrameSceneKind kind) {
    switch (kind) {
        case FrameSceneKind::Menu:
            return 8;
        case FrameSceneKind::Tooltip:
            return 6;
        case FrameSceneKind::Preview:
            return 10;
        case FrameSceneKind::Island:
            return 12;
        case FrameSceneKind::Dock:
            return 8;
        case FrameSceneKind::Generic:
            return 4;
    }
    return 4;
}

inline int DrawCallBudget(FrameSceneKind kind, const SceneElementCounts& elements) {
    const auto positive = [](int value) { return std::max(0, value); };
    // 额度：表面两层填充、图标位图与可选倒影、文本布局与绘制、形状轮廓与渐变、
    // 裁剪或不透明度层的前后状态。取上界而不是典型值，避免预算随内容误判失败。
    return SceneBaseDrawCalls(kind) + positive(elements.surfaces) * 2 +
           positive(elements.icons) * 2 + positive(elements.text_runs) * 2 +
           positive(elements.shapes) * 4 + positive(elements.layers) * 2;
}

}  // namespace gw
