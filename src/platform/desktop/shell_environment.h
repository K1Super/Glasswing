#pragma once

#include "base/win_util.h"
#include "platform/runtime/worker_thread.h"

#include <windows.h>

#include <cstdint>
#include <memory>

namespace gw {

// 外壳环境快照：主屏工作区、DPI 与自动隐藏任务栏厚度。
struct ShellEnvironment {
    HMONITOR monitor{nullptr};
    RECT monitor_bounds{};
    RECT work{};
    unsigned dpi{96};
    AutoHideTaskbar taskbar{};
};

// 采集包含跨进程外壳查询，放在专用工作线程执行并把变化投递回宿主窗口；
// 界面线程的 Get 只读取已发布快照，不在几何热路径阻塞等待。
class ShellEnvironmentCache {
public:
    ShellEnvironmentCache();
    ~ShellEnvironmentCache();

    ShellEnvironmentCache(const ShellEnvironmentCache&) = delete;
    ShellEnvironmentCache& operator=(const ShellEnvironmentCache&) = delete;

    // 绑定宿主通知窗口并启动采集线程；首次快照就绪或内容变化时向宿主投递 message
    void Start(HWND notify, UINT message);
    void Stop();

    ShellEnvironment Get() const;
    // WM_DPICHANGED 已携带最新 DPI：先写入快照提示让界面按新 DPI 立即收敛，
    // 完整快照仍由采集线程随后刷新并在差异时通知宿主。
    void SetDpiHint(unsigned dpi);
    void Invalidate();

private:
    struct State;
    static void RunWorker(std::shared_ptr<State> state, std::shared_ptr<WorkerToken> token);

    std::shared_ptr<State> state_;
    WorkerThread worker_;
};

}  // namespace gw
