#pragma once

#include "platform/win_util.h"

#include <windows.h>

#include <cstdint>

namespace gw {

// 外壳环境快照：主屏工作区、DPI 与自动隐藏任务栏厚度。
// 布局热路径只读该快照；快照最多缓存 5 秒，避免动画逐帧发起跨进程查询。
struct ShellEnvironment {
    HMONITOR monitor{nullptr};
    RECT monitor_bounds{};
    RECT work{};
    unsigned dpi{96};
    AutoHideTaskbar taskbar{};
};

class ShellEnvironmentCache {
public:
    const ShellEnvironment& Get();
    void Invalidate();

private:
    ShellEnvironment Collect() const;

    ShellEnvironment env_{};
    uint64_t loaded_at_{0};
    bool valid_{false};
};

}  // namespace gw
