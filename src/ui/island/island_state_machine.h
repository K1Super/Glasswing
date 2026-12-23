#pragma once

#include "ui/island/island_layout.h"

namespace gw {

class IslandWindow;

// 状态机协作者：三态形变、入退场、自动隐藏、闲置看护与沉浸抑制。
class IslandStateMachine {
public:
    explicit IslandStateMachine(IslandWindow& owner) : owner_(owner) {}

    // 顶部入场行程：岛屿高度加顶距，确保起点完全在屏幕之外
    static constexpr float kIslandEnterOffsetDip = 60.0f;
    static constexpr float kIslandEnterShellSeconds = 0.45f;
    static constexpr float kIslandExitShellSeconds = 0.32f;

    void ShowIsland();
    void HideIsland(float time_scale);
    void Expand();
    void Dismiss();
    void ResetToCompact();
    void SetState(IslandState next);
    bool CanAutoHide() const;
    void TickIdleWatch();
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

private:
    IslandWindow& owner_;
};

}  // namespace gw
