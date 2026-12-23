#pragma once

#include "app/host_services.h"

// 生命周期协调：启动/退场动画编排、关机与注销会话处理、显示配置复核计时。
#include <windows.h>

#include <cstdint>

namespace gw {


class LifecycleCoordinator {
public:
    explicit LifecycleCoordinator(AppHostServices& services);
    ~LifecycleCoordinator();

    LifecycleCoordinator(const LifecycleCoordinator&) = delete;
    LifecycleCoordinator& operator=(const LifecycleCoordinator&) = delete;

    void SetExiting(bool value);
    bool Exiting() const;
    // 开机与启动入场：灵动岛先、任务栏后；系统刚启动时等待合成器就绪
    void PlayStartupEntrance();
    void WaitForDesktopReady();
    // 退出/关机/注销退场：发出联动退场后在预算内泵消息等待动画完成
    void PlayExitAndWait(uint32_t budget_ms, bool shutdown);
    void PumpFor(uint32_t duration_ms);
    void HandleSessionEnding();
    void HandleSessionEnded(WPARAM wparam);
    void OnEntranceDockTimer();
    void OnIslandExitTimer();
    void OnDisplayChangeTimer();
    void ScheduleDisplayConfigurationCheck();
    void DisarmTimers();

private:
    AppHostServices& services_;
    // 退场编排：灵动岛延后收回的定时器是否已布防
    bool island_exit_armed_{false};
    bool display_change_armed_{false};
};

}  // namespace gw
