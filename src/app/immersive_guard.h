#pragma once

// 沉浸抑制应用协调器：消费探测器快照，维护可用态与延后禁用，并驱动灵动岛抑制标记。
// 所有公开方法仅允许在界面线程调用；回调内再次调用 SetEnabled 会延后到回调返回后应用。
#include "platform/immersive/immersive_probe.h"
#include "ui/island/island_presentation.h"

#include <windows.h>

#include <cstdint>
#include <functional>

namespace gw {

class IslandWindow;

class IslandImmersiveGuard {
public:
    using ChangeCallback = std::function<void(IslandAvailability from, IslandAvailability to)>;
    using OcclusionCallback = std::function<void(bool session_occluding)>;

    IslandImmersiveGuard(IslandWindow& island, HWND host, UINT probe_message);
    ~IslandImmersiveGuard();

    IslandImmersiveGuard(const IslandImmersiveGuard&) = delete;
    IslandImmersiveGuard& operator=(const IslandImmersiveGuard&) = delete;

    void Start();
    // 启用幂等：已启用或待停用期间仅取消待停用，不重启探测、不回到 Pending。
    void SetEnabled(bool enabled);
    // 取消待停用并保留当前监测与待打开请求。
    void CancelPendingDisable();
    void RequestProbe();
    void NotifyDisplayConfigurationChanged();
    // 消费探测消息：校验活跃态与代际后推导可用态并触发边沿回调。
    void OnProbeMessage();
    IslandAvailability availability() const { return availability_; }
    bool suppressed() const { return availability_ == IslandAvailability::Suppressed; }
    bool clear() const { return availability_ == IslandAvailability::Clear; }
    bool enabled() const { return actual_enabled_; }
    // 待停用期间保持探测直到快照满足恢复门槛。
    bool occlusion_drain_pending() const { return pending_disable_; }
    ImmersiveSnapshot snapshot() const;
    void SetChangeCallback(ChangeCallback callback);
    void SetOcclusionCallback(OcclusionCallback callback);
    void RequestStop();
    void DetachNotify();
    bool JoinFor(unsigned timeout_ms);
    // 回调内请求禁用已登记、尚待回调返回后应用。
    bool change_pending_disable() const {
        return has_deferred_enable_change_ && !deferred_enable_target_;
    }

private:
    void SetEnabledInternal(bool enabled);
    void ApplyAvailability(IslandAvailability next);
    void ApplySnapshot(const ImmersiveSnapshot& snapshot);
    void UpdateOcclusionFromSnapshot(const ImmersiveSnapshot& snapshot);
    void DisableNow();
    void ApplyDeferredEnable();

    IslandWindow& island_;
    ImmersiveProbe probe_;
    IslandAvailability availability_{IslandAvailability::Disabled};
    bool desired_enabled_{false};
    bool actual_enabled_{false};
    bool pending_disable_{false};
    bool in_callback_{false};
    bool has_deferred_enable_change_{false};
    bool deferred_enable_target_{false};
    uint64_t active_generation_{0};
    ImmersiveSnapshot snapshot_{};
    bool last_occlusion_{false};
    // 本次抑制期间是否出现过切换会话/会话还原中性，仅用于退出边沿日志。
    bool session_switch_seen_{false};
    bool session_restore_seen_{false};
    uint32_t suppressed_reasons_{0};
    uint64_t suppressed_since_ms_{0};
    ChangeCallback change_callback_;
    OcclusionCallback occlusion_callback_;
};

}  // namespace gw
