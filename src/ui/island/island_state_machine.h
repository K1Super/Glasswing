#pragma once

#include "ui/island/island_collaborator.h"

#include "ui/island/island_layout.h"

namespace gw {


// 状态机协作者：三态形变、入退场、自动隐藏、闲置看护与沉浸抑制。
class IslandStateMachine : public IslandCollaborator {
public:
    IslandStateMachine(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    // 顶部入场行程：岛屿高度加顶距，确保起点完全在屏幕之外
    static constexpr float kIslandEnterOffsetDip = 60.0f;

    void ShowIsland();
    void HideIsland(float time_scale);
    void Expand();
    void Dismiss();
    void ResetToCompact();
    void SetState(IslandState next);
    bool CanAutoHide() const;
    void TickIdleWatch();
    // 唤醒收敛：收纳与入场直接落位、闲置重新计时、条带相位冻结在当前值
    void OnSystemResume();
    void SetDockHidden(float target, float duration = 0.0f, bool force_restart = false);
    void RevealFromTop();
    void UpdateTimelineTimer();
    bool IsSurfaceActive() const;
    void SetImmersiveSuppressed(bool suppressed);
    void SuspendForImmersive();
    void HardHide();
    void RegisterDeferredRestore();
    void ApplyDeferredPresentation();
    void RaiseAboveAll();
    void OnTimelineTimer();

};

}  // namespace gw
