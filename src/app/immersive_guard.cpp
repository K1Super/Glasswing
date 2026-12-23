#include "app/immersive_guard.h"

#include "base/log.h"
#include "ui/island/island_window.h"

#include <string>

namespace gw {

IslandImmersiveGuard::IslandImmersiveGuard(IslandWindow& island, HWND host, UINT probe_message)
    : island_(island), probe_(host, probe_message) {}

IslandImmersiveGuard::~IslandImmersiveGuard() {
    RequestStop();
    DetachNotify();
    JoinFor(2000);
}

void IslandImmersiveGuard::Start() {
    probe_.Start();
}

void IslandImmersiveGuard::SetChangeCallback(ChangeCallback callback) {
    change_callback_ = std::move(callback);
}

void IslandImmersiveGuard::SetOcclusionCallback(OcclusionCallback callback) {
    occlusion_callback_ = std::move(callback);
}

void IslandImmersiveGuard::SetEnabled(bool enabled) {
    if (in_callback_) {
        has_deferred_enable_change_ = true;
        deferred_enable_target_ = enabled;
        return;
    }
    in_callback_ = true;
    SetEnabledInternal(enabled);
    in_callback_ = false;
    ApplyDeferredEnable();
}

void IslandImmersiveGuard::SetEnabledInternal(bool enabled) {
    if (enabled) {
        desired_enabled_ = true;
        pending_disable_ = false;
        if (actual_enabled_) {
            // 幂等：保持当前可用态、代际与窗口抑制标记，不重置探测进度。
            return;
        }
        actual_enabled_ = true;
        probe_.SetActive(true);
        ImmersiveSnapshot snapshot = probe_.Current();
        active_generation_ = snapshot.generation;
        snapshot_ = snapshot;
        // 启用必经 Pending，保证首帧确认前绝不闪现。
        ApplyAvailability(IslandAvailability::Pending);
        const ImmersiveSnapshot latest = probe_.Current();
        if (latest.settled && latest.generation == active_generation_) {
            // 探针进入异常终态时保持终态快照，直接收敛，避免滞留在 Pending。
            snapshot_ = latest;
            UpdateOcclusionFromSnapshot(latest);
            ApplySnapshot(latest);
        }
        return;
    }

    desired_enabled_ = false;
    if (!actual_enabled_) {
        pending_disable_ = false;
        return;
    }
    const ImmersiveSnapshot snapshot = probe_.Current();
    if (snapshot.settled && snapshot.generation == active_generation_ &&
        CanResumeIslandProbe(snapshot.settled, snapshot.suppressed,
                             snapshot.session_occluding)) {
        snapshot_ = snapshot;
        UpdateOcclusionFromSnapshot(snapshot);
        DisableNow();
        return;
    }
    // 屏幕仍被占用或处于退出保持：维持监测与当前抑制态，待确认快照后再停用。
    pending_disable_ = true;
}

void IslandImmersiveGuard::CancelPendingDisable() {
    desired_enabled_ = true;
    pending_disable_ = false;
}

void IslandImmersiveGuard::RequestProbe() {
    probe_.Request();
}

void IslandImmersiveGuard::NotifyDisplayConfigurationChanged() {
    probe_.RequestRestartHold();
}

void IslandImmersiveGuard::OnProbeMessage() {
    if (!actual_enabled_ || in_callback_) {
        return;
    }
    in_callback_ = true;
    const ImmersiveSnapshot snapshot = probe_.Current();
    if (snapshot.settled && snapshot.generation == active_generation_) {
        snapshot_ = snapshot;
        if (pending_disable_ || !desired_enabled_) {
            if (CanResumeIslandProbe(snapshot.settled, snapshot.suppressed,
                                     snapshot.session_occluding)) {
                UpdateOcclusionFromSnapshot(snapshot);
                DisableNow();
            } else {
                UpdateOcclusionFromSnapshot(snapshot);
                ApplySnapshot(snapshot);
            }
        } else {
            UpdateOcclusionFromSnapshot(snapshot);
            ApplySnapshot(snapshot);
        }
    }
    in_callback_ = false;
    ApplyDeferredEnable();
}

ImmersiveSnapshot IslandImmersiveGuard::snapshot() const {
    return probe_.Current();
}

void IslandImmersiveGuard::RequestStop() {
    probe_.RequestStop();
}

void IslandImmersiveGuard::DetachNotify() {
    probe_.DetachNotify();
}

bool IslandImmersiveGuard::JoinFor(unsigned timeout_ms) {
    return probe_.JoinFor(timeout_ms);
}

void IslandImmersiveGuard::ApplyAvailability(IslandAvailability next) {
    const IslandAvailability from = availability_;
    if (from == next) {
        return;
    }
    availability_ = next;
    // 先更新窗口抑制标记，再通知应用层；Pending 与 Suppressed 均保守禁止展示。
    island_.SetImmersiveSuppressed(next == IslandAvailability::Pending ||
                                   next == IslandAvailability::Suppressed);
    const uint64_t now = GetTickCount64();
    if (next == IslandAvailability::Suppressed) {
        suppressed_since_ms_ = now;
        suppressed_reasons_ = snapshot_.reasons;
        session_switch_seen_ = snapshot_.switch_session;
        session_restore_seen_ = snapshot_.session_restore;
        Log::Info("灵动岛进入沉浸抑制 direction=enter reasons=" +
                  std::to_string(snapshot_.reasons) +
                  " quns=" + std::to_string(snapshot_.quns_raw) +
                  " foreground_fullscreen=" +
                  (snapshot_.foreground_fullscreen ? "1" : "0") +
                  " switch_session=" + (session_switch_seen_ ? "1" : "0") +
                  " session_restore=" + (session_restore_seen_ ? "1" : "0"));
    } else if (from == IslandAvailability::Suppressed) {
        const uint64_t duration =
            now >= suppressed_since_ms_ ? now - suppressed_since_ms_ : 0;
        Log::Info("灵动岛退出沉浸抑制 direction=exit reason=" +
                  std::to_string(suppressed_reasons_) +
                  " duration_ms=" + std::to_string(duration) +
                  " switch_session=" + (session_switch_seen_ ? "1" : "0") +
                  " session_restore=" + (session_restore_seen_ ? "1" : "0"));
        session_switch_seen_ = false;
        session_restore_seen_ = false;
        suppressed_reasons_ = 0;
        suppressed_since_ms_ = 0;
    }
    if (change_callback_) {
        change_callback_(from, next);
    }
}

void IslandImmersiveGuard::ApplySnapshot(const ImmersiveSnapshot& snapshot) {
    if (!actual_enabled_) {
        return;
    }
    // 抑制期间累计中性来源，退出边沿日志才能反映整个会话是否出现过切换或还原。
    if (availability_ == IslandAvailability::Suppressed) {
        session_switch_seen_ = session_switch_seen_ || snapshot.switch_session;
        session_restore_seen_ = session_restore_seen_ || snapshot.session_restore;
    }
    const IslandAvailability next =
        ResolveIslandAvailability(actual_enabled_, snapshot.settled, snapshot.suppressed);
    if (next != availability_) {
        ApplyAvailability(next);
    }
}

void IslandImmersiveGuard::UpdateOcclusionFromSnapshot(const ImmersiveSnapshot& snapshot) {
    if (snapshot.session_occluding == last_occlusion_) {
        return;
    }
    last_occlusion_ = snapshot.session_occluding;
    if (occlusion_callback_) {
        occlusion_callback_(last_occlusion_);
    }
}

void IslandImmersiveGuard::DisableNow() {
    pending_disable_ = false;
    actual_enabled_ = false;
    probe_.SetActive(false);
    if (availability_ != IslandAvailability::Disabled) {
        ApplyAvailability(IslandAvailability::Disabled);
    } else {
        // 仅清标记，不展示。
        island_.SetImmersiveSuppressed(false);
    }
}

void IslandImmersiveGuard::ApplyDeferredEnable() {
    if (!has_deferred_enable_change_) {
        return;
    }
    const bool target = deferred_enable_target_;
    has_deferred_enable_change_ = false;
    SetEnabled(target);
}

}  // namespace gw
