#include "app/island_coordinator.h"

#include "app/app.h"
#include "app/immersive_guard.h"
#include "app/support/scene_support.h"
#include "base/messages.h"
#include "ui/island/island_window.h"

namespace gw {

IslandCoordinator::IslandCoordinator(App& owner) : owner_(owner) {}

IslandCoordinator::~IslandCoordinator() = default;

void IslandCoordinator::Start(HWND host) {
    guard_ = std::make_unique<IslandImmersiveGuard>(*owner_.island_, host, msg::kImmersiveChanged);
    guard_->SetChangeCallback([this](IslandAvailability from, IslandAvailability to) {
        ApplyIslandAvailability(from, to);
    });
    guard_->SetOcclusionCallback([this](bool occluding) { OnOcclusionChanged(occluding); });
    guard_->Start();
    SyncImmersiveGuardEnabled();
}

void IslandCoordinator::SetIslandVisible(bool visible) {
    if (owner_.exiting_ || owner_.preferences_.island_visible == visible) {
        return;
    }
    owner_.preferences_.island_visible = visible;
    owner_.QueuePreferencesSave();
    pending_open_ = false;
    if (visible) {
        SyncImmersiveGuardEnabled();
        const bool drag_out = owner_.island_ != nullptr && owner_.island_->DragOutActive();
        const IslandAvailability availability =
            guard_ ? guard_->availability() : IslandAvailability::Disabled;
        if (owner_.island_ != nullptr && availability == IslandAvailability::Clear &&
            !owner_.exiting_ && !drag_out &&
            IslandPresentationAllowed(true, owner_.exiting_, drag_out, availability)) {
            owner_.island_->ShowIsland();
            owner_.media_.Refresh(true);
            owner_.RequestSceneSample();
        }
        owner_.SyncBackdropProbe();
    } else {
        SyncImmersiveGuardEnabled();
        if (owner_.island_ != nullptr) {
            owner_.island_->HideIsland();
        }
        owner_.SyncBackdropProbe();
        owner_.UpdateProbeState();
        owner_.RequestSceneSample();
    }
}

void IslandCoordinator::ShowIslandFromTray() {
    if (owner_.exiting_) {
        return;
    }
    if (owner_.startup_phase_) {
        // 启动编排期间只登记待打开请求，不改偏好、不展示、不展开。
        pending_open_ = true;
        SyncImmersiveGuardEnabled();
        return;
    }
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Disabled;
    const IslandOpenDecision decision =
        DecideIslandOpenRequest(availability, owner_.preferences_.island_visible,
                                owner_.exiting_);
    switch (decision.action) {
        case IslandOpenAction::Ignore:
            return;
        case IslandOpenAction::AwaitPending:
        case IslandOpenAction::BeginProbe:
            pending_open_ = true;
            if (guard_) {
                guard_->CancelPendingDisable();
            }
            SyncImmersiveGuardEnabled();
            return;
        case IslandOpenAction::ShowAndExpand:
            if (decision.persist_preference && !owner_.preferences_.island_visible) {
                owner_.preferences_.island_visible = true;
                owner_.QueuePreferencesSave();
            }
            if (owner_.island_ != nullptr) {
                owner_.island_->ShowIsland();
                owner_.island_->Expand();
            }
            owner_.media_.Refresh(true);
            owner_.RequestSceneSample();
            SyncImmersiveGuardEnabled();
            return;
    }
}

bool IslandCoordinator::IslandMonitorNeeded() const {
    return owner_.preferences_.island_visible ||
           (owner_.preferences_.dock_visible && app_support::UsesSceneSample(owner_.Appearance()));
}

void IslandCoordinator::SyncImmersiveGuardEnabled() {
    if (!guard_) {
        return;
    }
    const bool needed = IslandMonitorNeeded() || pending_open_;
    guard_->SetEnabled(needed);
}

void IslandCoordinator::ApplyIslandAvailability(IslandAvailability from, IslandAvailability to) {
    (void)from;
    const bool drag_out = owner_.island_ != nullptr && owner_.island_->DragOutActive();
    switch (to) {
        case IslandAvailability::Pending:
            owner_.ClearIslandSceneForSuppression();
            owner_.SyncBackdropProbe();
            break;
        case IslandAvailability::Clear: {
            owner_.SyncBackdropProbe();
            owner_.UpdateProbeState();
            // 抑制期间没有任何采样：恢复后必须重新确认环境，而不是沿用抑制前的结论
            owner_.ResetIslandGovernor();
            owner_.RequestSceneSample();
            if (owner_.startup_phase_) {
                // 启动展示与待打开请求由 PlayStartupEntrance 统一结算。
                break;
            }
            if (pending_open_) {
                const IslandAvailability availability =
                    guard_ ? guard_->availability() : IslandAvailability::Clear;
                const IslandOpenDecision decision = DecideIslandOpenRequest(
                    availability, owner_.preferences_.island_visible, owner_.exiting_);
                if (decision.action == IslandOpenAction::ShowAndExpand && !owner_.exiting_) {
                    if (decision.persist_preference && !owner_.preferences_.island_visible) {
                        owner_.preferences_.island_visible = true;
                        owner_.QueuePreferencesSave();
                    }
                    if (!drag_out && owner_.island_ != nullptr) {
                        owner_.island_->ShowIsland();
                        owner_.island_->Expand();
                        owner_.RequestSceneSample();
                    }
                }
                pending_open_ = false;
            } else if (owner_.preferences_.island_visible && !owner_.exiting_ && !drag_out &&
                       owner_.island_ != nullptr &&
                       IslandPresentationAllowed(owner_.preferences_.island_visible,
                                                 owner_.exiting_, drag_out,
                                                 IslandAvailability::Clear)) {
                owner_.island_->ShowIsland();
                owner_.RequestSceneSample();
            }
            if (!IslandMonitorNeeded() && !pending_open_) {
                SyncImmersiveGuardEnabled();
            }
            owner_.media_.Refresh(true);
            break;
        }
        case IslandAvailability::Suppressed:
            owner_.ClearIslandSceneForSuppression();
            pending_open_ = false;
            owner_.SyncBackdropProbe();
            if (!IslandMonitorNeeded() && !pending_open_) {
                SyncImmersiveGuardEnabled();
            }
            break;
        case IslandAvailability::Disabled:
            pending_open_ = false;
            if (owner_.island_ != nullptr && !owner_.exiting_) {
                owner_.island_->HideIsland();
            }
            owner_.SyncBackdropProbe();
            owner_.UpdateProbeState();
            break;
    }
}

void IslandCoordinator::OnIslandDragOutFinished() {
    owner_.SettleDeferredSceneApply();
    if (!sync_guard_after_drag_out_) {
        return;
    }
    sync_guard_after_drag_out_ = false;
    // 普通退出由 PlayExitAndWait 在模态结束后统一停用探测，实际关停由 Shutdown 收尾；
    // 这里仅在退出已取消时恢复协调器同步，避免取消前提前停用导致重新启用进入 Pending。
    if (owner_.exiting_ || !guard_) {
        return;
    }
    SyncImmersiveGuardEnabled();
    owner_.SyncBackdropProbe();
}

void IslandCoordinator::OnExitBegin() {
    pending_open_ = false;
    // 拖出模态内的退出只置状态；停用探测延后到模态收口，避免关机取消时重新进入 Pending 产生延迟抑制隐藏。
    if (guard_) {
        if (owner_.island_ != nullptr && owner_.island_->DragOutActive()) {
            sync_guard_after_drag_out_ = true;
        } else {
            guard_->SetEnabled(false);
        }
    }
}

void IslandCoordinator::OnExitCancelled() {
    const bool drag_out = owner_.island_ != nullptr && owner_.island_->DragOutActive();
    if (owner_.dock_ != nullptr && owner_.preferences_.dock_visible) {
        owner_.dock_->ShowAnimated();
    }
    if (drag_out) {
        // 拖出模态内只登记恢复边沿与待同步状态，不在模态中重新启用探测产生延迟隐藏。
        sync_guard_after_drag_out_ = true;
        if (owner_.island_ != nullptr) {
            owner_.island_->RegisterDeferredRestore();
        }
    } else {
        SyncImmersiveGuardEnabled();
        if (owner_.island_ != nullptr && owner_.preferences_.island_visible && guard_ &&
            guard_->availability() == IslandAvailability::Clear) {
            owner_.island_->ShowIsland();
            owner_.media_.Refresh(true);
            owner_.RequestSceneSample();
        }
    }
    owner_.SyncBackdropProbe();
}

bool IslandCoordinator::SettleStartupPending() {
    bool island_shown = false;
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Clear;
    if (owner_.preferences_.island_visible && availability == IslandAvailability::Clear &&
        !owner_.exiting_ && owner_.island_ != nullptr) {
        owner_.island_->ShowIsland();
        island_shown = true;
    }
    if (pending_open_) {
        const IslandOpenDecision decision = DecideIslandOpenRequest(
            availability, owner_.preferences_.island_visible, owner_.exiting_);
        if (decision.action == IslandOpenAction::ShowAndExpand && !owner_.exiting_ &&
            owner_.island_ != nullptr) {
            if (decision.persist_preference && !owner_.preferences_.island_visible) {
                owner_.preferences_.island_visible = true;
                owner_.QueuePreferencesSave();
            }
            const bool drag_out = owner_.island_->DragOutActive();
            if (!drag_out) {
                if (!island_shown) {
                    owner_.island_->ShowIsland();
                    island_shown = true;
                }
                owner_.island_->Expand();
                owner_.media_.Refresh(true);
                owner_.RequestSceneSample();
            }
            pending_open_ = false;
        } else if (decision.action == IslandOpenAction::BeginProbe) {
            SyncImmersiveGuardEnabled();
        } else if (decision.action == IslandOpenAction::Ignore) {
            pending_open_ = false;
        }
    }
    return island_shown;
}

bool IslandCoordinator::GuardPresent() const {
    return guard_ != nullptr;
}

bool IslandCoordinator::GuardEnabled() const {
    return guard_ != nullptr && guard_->enabled();
}

IslandAvailability IslandCoordinator::GuardAvailability() const {
    return guard_ ? guard_->availability() : IslandAvailability::Clear;
}

ImmersiveSnapshot IslandCoordinator::GuardSnapshot() const {
    return guard_ ? guard_->snapshot() : ImmersiveSnapshot{};
}

void IslandCoordinator::GuardRequestProbe() {
    if (guard_) {
        guard_->RequestProbe();
    }
}

void IslandCoordinator::GuardOnProbeMessage() {
    if (guard_) {
        guard_->OnProbeMessage();
    }
}

void IslandCoordinator::GuardNotifyDisplayConfigurationChanged() {
    if (guard_) {
        guard_->NotifyDisplayConfigurationChanged();
    }
}

void IslandCoordinator::OnOcclusionChanged(bool session_occluding) {
    owner_.OnOcclusionChanged(session_occluding);
}

void IslandCoordinator::RequestStop() {
    if (guard_) {
        guard_->RequestStop();
        guard_->DetachNotify();
    }
}

void IslandCoordinator::JoinFor(unsigned timeout_ms) {
    if (guard_) {
        guard_->JoinFor(timeout_ms);
    }
}

void IslandCoordinator::Reset() {
    guard_.reset();
}

}  // namespace gw
