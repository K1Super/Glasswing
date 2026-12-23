#pragma once

#include <windows.h>

namespace gw::dock_timers {

// 任务栏定时器与动画时长：窗口过程与动画器共用同一组常量的唯一来源。
inline constexpr UINT kHover = 0x4451;
inline constexpr UINT kPreviewWatch = 0x4452;
inline constexpr unsigned kPreviewWatchIntervalMs = 80;

// 宽度动画与壳体入场/退场时长
inline constexpr float kGrowSeconds = 0.18f;
inline constexpr float kEnterShellSeconds = 0.40f;
inline constexpr float kExitShellSeconds = 0.28f;

}  // namespace gw::dock_timers
