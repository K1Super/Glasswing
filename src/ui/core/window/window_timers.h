#pragma once

#include <windows.h>

namespace gw::window_timers {

// 窗口基类定时器：所有浮层共用同一组 ID，避免各窗口重复定义魔数。
// 帧回退定时器仅在合成器节拍线程不可用时布防。
inline constexpr UINT kFrame = 0x7FA0;
inline constexpr UINT kDeviceRetry = 0x7FA1;

}  // namespace gw::window_timers
