#pragma once

// 灵动岛关闭手势语义：把「某次按下/释放是否属于关闭手势」
// 收敛为纯函数，由窗口输入层、全局按压监听与单元测试共用同一套判定。
#include "ui/island/island_layout.h"

namespace gw {

// 面板内关闭目标：只有壳层留白——内边距环、圆角衬边、页签带两侧留白。
// 内容表面（封面、文字、缝隙、页头带、行间隙、列表空区）一律惰性，
// 按下与释放都落在壳层留白才算一次关闭手势，拖出面板不误关。
bool IsDismissSurface(IslandHit::Kind kind);

// 指针落在窗口之外时，本次按压是否计入关闭手势：
// 面板必须展开，且没有正在进行的按下、滚动、跳转或文件拖放；
// 落在窗口矩形内的按压由窗口自身的按下与释放路径裁决。
bool IsOutsidePressEligible(bool expanded, bool gesture_busy, bool inside_window);

// 以窗口外按下开始的点击在释放时是否执行关闭：
// 面板必须仍展开，且期间没有拖入文件或进入滚动、跳转等手势；
// 按下到释放的位移超过点击容差时视为拖拽，同样不执行关闭。
// 释放位置不要求仍在窗口外：面板生长覆盖指针后，这次点击依然生效。
bool ShouldDismissOnOutsideRelease(bool expanded, bool gesture_busy, bool drag_entered,
                                   bool pointer_dragged);

}  // namespace gw
