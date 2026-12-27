#pragma once

#include "app/host_services.h"

// 灵动岛协调：可见性仲裁、沉浸抑制协调器、单实例打开、拖出收尾与延迟恢复。
// 仅持有抑制协调器与打开/恢复状态，主题下发由 AppearanceController 直接完成。
#include "platform/immersive/immersive_probe.h"
#include "ui/island/island_presentation.h"

#include <windows.h>

#include <memory>

namespace gw {

class IslandImmersiveGuard;

class IslandCoordinator {
public:
    explicit IslandCoordinator(AppHostServices& services);
    ~IslandCoordinator();

    IslandCoordinator(const IslandCoordinator&) = delete;
    IslandCoordinator& operator=(const IslandCoordinator&) = delete;

    void Start(HWND host);
    void SetIslandVisible(bool visible);
    void ShowIslandFromTray();
    void SyncImmersiveGuardEnabled();
    bool IslandMonitorNeeded() const;
    void ApplyIslandAvailability(IslandAvailability from, IslandAvailability to);
    void OnIslandDragOutFinished();
    void OnExitBegin();
    void OnExitCancelled();
    bool SettleStartupPending();
    bool GuardPresent() const;
    bool GuardEnabled() const;
    IslandAvailability GuardAvailability() const;
    ImmersiveSnapshot GuardSnapshot() const;
    void GuardRequestProbe();
    void GuardOnProbeMessage();
    void GuardNotifyDisplayConfigurationChanged();
    void RequestStop();
    void JoinFor(unsigned timeout_ms);
    void Reset();

private:
    AppHostServices& services_;
    std::unique_ptr<IslandImmersiveGuard> guard_;
    bool pending_open_{false};
    bool sync_guard_after_drag_out_{false};
    // 拖出模态内收到退出请求：只登记清理待办，收口且退出仍有效时才执行
    bool prepare_exit_after_drag_out_{false};
};

}  // namespace gw
