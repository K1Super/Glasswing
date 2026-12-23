#pragma once

#include "app/host_services.h"

// 任务栏外壳动作：启动/激活/关闭窗口与定位路径，串行投递到独立动作线程。
#include <windows.h>

#include <memory>
#include <string>
#include <vector>

namespace gw {

class AsyncJob;
struct DockApp;
struct RunningWindow;

class DockActions {
public:
    explicit DockActions(AppHostServices& services);
    ~DockActions();

    DockActions(const DockActions&) = delete;
    DockActions& operator=(const DockActions&) = delete;

    void CreateJob();
    void DockLaunch(const DockApp& app);
    void DockActivate(const DockApp& app);
    void DockActivateWindow(HWND window);
    void DockCloseWindows(const std::vector<RunningWindow>& windows);
    void DockReveal(const std::wstring& target);
    void RequestStop();
    void JoinFor(unsigned timeout_ms);
    void Reset();

private:
    AppHostServices& services_;
    std::unique_ptr<AsyncJob> action_job_;
};

}  // namespace gw
