#include "platform/shell_environment.h"

#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>

namespace gw {
namespace {

constexpr uint64_t kMaxAgeMs = 5000;

}  // namespace

ShellEnvironment ShellEnvironmentCache::Collect() const {
    ShellEnvironment env;
    env.monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(env.monitor, &info)) {
        env.monitor_bounds = info.rcMonitor;
        env.work = info.rcWork;
    } else {
        env.monitor_bounds = GetMonitorRect(env.monitor);
        env.work = env.monitor_bounds;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &env.work, 0);
    }
    env.dpi = GetMonitorDpi(env.monitor);
    env.taskbar = GetAutoHideTaskbar();
    if (env.taskbar.enabled && env.taskbar.thickness > 0 &&
        MonitorFromRect(&env.taskbar.rect, MONITOR_DEFAULTTONULL) == env.monitor) {
        // 自动隐藏时工作区仍是全屏，布局需要预留浮出边缘，避免被任务栏覆盖
        if (env.taskbar.edge == ABE_BOTTOM) {
            env.work.bottom = std::max(env.work.top, env.work.bottom - env.taskbar.thickness);
        } else if (env.taskbar.edge == ABE_TOP) {
            env.work.top = std::min(env.work.bottom, env.work.top + env.taskbar.thickness);
        }
    }
    return env;
}

const ShellEnvironment& ShellEnvironmentCache::Get() {
    const uint64_t now = GetTickCount64();
    if (!valid_ || now - loaded_at_ >= kMaxAgeMs) {
        env_ = Collect();
        loaded_at_ = now;
        valid_ = true;
    }
    return env_;
}

void ShellEnvironmentCache::Invalidate() {
    loaded_at_ = 0;
}

}  // namespace gw
