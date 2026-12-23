#pragma once

// 窗口状态统一谓词：DWM cloak 判定只允许一个实现，调用方按语义叠加上层条件。
#include <windows.h>

namespace gw {

// cloak 查询失败按未隐藏处理：与窗口仍可交互的事实一致
bool IsWindowCloaked(HWND window);

// 预览可渲染：窗口存在、可见且未被 cloak
bool IsWindowRenderable(HWND window);

}  // namespace gw
