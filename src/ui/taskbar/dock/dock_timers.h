#pragma once

#include "ui/core/motion/motion_roles.h"

#include <windows.h>

namespace gw::dock_timers {

// 任务栏定时器与动画时长：窗口过程与动画器共用同一组常量的唯一来源。
inline constexpr UINT kHover = 0x4451;
inline constexpr UINT kPreviewWatch = 0x4452;
inline constexpr unsigned kPreviewWatchIntervalMs = 80;

// 宽度动画与壳体入场/退场时长统一引用动效令牌表
inline constexpr float kGrowSeconds = motion::duration::kDockGrowSeconds;
inline constexpr float kEnterShellSeconds = motion::duration::kDockEnterShellSeconds;
inline constexpr float kExitShellSeconds = motion::duration::kDockExitShellSeconds;

}  // namespace gw::dock_timers
