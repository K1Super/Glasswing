#include "app/island_coordinator.h"

#include "app/app.h"
#include "app/immersive_guard.h"
#include "app/support/lifecycle_support.h"
#include "base/messages.h"
#include "ui/island/island_window.h"

namespace gw {

IslandCoordinator::IslandCoordinator(AppHostServices& services) : services_(services) {}

IslandCoordinator::~IslandCoordinator() = default;

void IslandCoordinator::Start(HWND host) {
    guard_ = std::make_unique<IslandImmersiveGuard>(*services_.island, host, msg::kImmersiveChanged);
    guard_->SetChangeCallback([this](IslandAvailability from, IslandAvailability to) {
        ApplyIslandAvailability(from, to);
    });
    guard_->Start();
    SyncImmersiveGuardEnabled();
}

void IslandCoordinator::SetIslandVisible(bool visible) {
    if (*services_.exiting || services_.preferences->island_visible == visible) {
        return;
    }
    services_.preferences->island_visible = visible;
    services_.queue_preferences_save();
    pending_open_ = false;
    if (visible) {
        SyncImmersiveGuardEnabled();
        const bool drag_out = services_.island != nullptr && services_.island->DragOutActive();
        const IslandAvailability availability =
            guard_ ? guard_->availability() : IslandAvailability::Disabled;
        if (services_.island != nullptr && availability == IslandAvailability::Clear &&
            !*services_.exiting && !drag_out &&
            IslandPresentationAllowed(true, *services_.exiting, drag_out, availability)) {
            services_.island->ShowIsland();
            services_.media->Refresh();
        }
    } else {
        SyncImmersiveGuardEnabled();
        if (services_.island != nullptr) {
            services_.island->HideIsland();
        }
    }
}

void IslandCoordinator::ShowIslandFromTray() {
    if (*services_.exiting) {
        return;
    }
    if (*services_.startup_phase) {
        // 启动编排期间只登记待打开请求，不改偏好、不展示、不展开。
        pending_open_ = true;
        SyncImmersiveGuardEnabled();
        return;
    }
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Disabled;
    const IslandOpenDecision decision =
        DecideIslandOpenRequest(availability, services_.preferences->island_visible,
                                *services_.exiting);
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
            if (decision.persist_preference && !services_.preferences->island_visible) {
                services_.preferences->island_visible = true;
                services_.queue_preferences_save();
            }
            if (services_.island != nullptr) {
                services_.island->ShowIsland();
                services_.island->Expand();
            }
            services_.media->Refresh();
            SyncImmersiveGuardEnabled();
            return;
    }
}

bool IslandCoordinator::IslandMonitorNeeded() const {
    // 沉浸监测只服务岛自身展示：隐藏状态下不占用任何探测资源。
    return services_.preferences->island_visible;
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
    const bool drag_out = services_.island != nullptr && services_.island->DragOutActive();
    switch (to) {
        case IslandAvailability::Pending:
            break;
        case IslandAvailability::Clear: {
            // 抑制期的事件已被界面线程丢弃：可用性恢复就是媒体快照的重同步边沿，
            // 必须在启动分支提前返回之前执行
            services_.media->Refresh();
            if (*services_.startup_phase) {
                // 启动展示与待打开请求由 PlayStartupEntrance 统一结算。
                break;
            }
            if (pending_open_) {
                const IslandAvailability availability =
                    guard_ ? guard_->availability() : IslandAvailability::Clear;
                const IslandOpenDecision decision = DecideIslandOpenRequest(
                    availability, services_.preferences->island_visible, *services_.exiting);
                if (decision.action == IslandOpenAction::ShowAndExpand && !*services_.exiting) {
                    if (decision.persist_preference && !services_.preferences->island_visible) {
                        services_.preferences->island_visible = true;
                        services_.queue_preferences_save();
                    }
                    if (!drag_out && services_.island != nullptr) {
                        services_.island->ShowIsland();
                        services_.island->Expand();
                    }
                }
                pending_open_ = false;
            } else if (services_.preferences->island_visible && !*services_.exiting && !drag_out &&
                       services_.island != nullptr &&
                       IslandPresentationAllowed(services_.preferences->island_visible,
                                                 *services_.exiting, drag_out,
                                                 IslandAvailability::Clear)) {
                services_.island->ShowIsland();
            }
            if (!IslandMonitorNeeded() && !pending_open_) {
                SyncImmersiveGuardEnabled();
            }
            break;
        }
        case IslandAvailability::Suppressed:
            pending_open_ = false;
            if (!IslandMonitorNeeded() && !pending_open_) {
                SyncImmersiveGuardEnabled();
            }
            break;
        case IslandAvailability::Disabled:
            pending_open_ = false;
            if (services_.island != nullptr && !*services_.exiting) {
                services_.island->HideIsland();
            }
            break;
    }
}

void IslandCoordinator::OnIslandDragOutFinished() {
    if (prepare_exit_after_drag_out_) {
        prepare_exit_after_drag_out_ = false;
        const app_support::ExitCleanupPlan cleanup =
            app_support::PlanExitCleanup(false, *services_.exiting);
        if (cleanup.run_now && services_.island != nullptr) {
            // 拖出模态已收口且退出仍在进行：此时才允许停条带与轮询
            services_.island->PrepareForExit();
        }
    }
    if (!sync_guard_after_drag_out_) {
        return;
    }
    sync_guard_after_drag_out_ = false;
    // 普通退出由 PlayExitAndWait 在模态结束后统一停用探测，实际关停由 Shutdown 收尾；
    // 这里仅在退出已取消时恢复协调器同步，避免取消前提前停用导致重新启用进入 Pending。
    if (*services_.exiting || !guard_) {
        return;
    }
    SyncImmersiveGuardEnabled();
}

void IslandCoordinator::OnExitBegin() {
    pending_open_ = false;
    if (services_.island != nullptr) {
        // 退出期停条带轮询与合成滚动：退场只保留静态标题，结束后随窗口释放。
        // 拖出模态内不得触碰视觉树，只登记待办，由 OnIslandDragOutFinished 收口后执行。
        const app_support::ExitCleanupPlan cleanup =
            app_support::PlanExitCleanup(services_.island->DragOutActive(), *services_.exiting);
        if (cleanup.defer) {
            prepare_exit_after_drag_out_ = true;
        } else if (cleanup.run_now) {
            services_.island->PrepareForExit();
        }
    }
    // 拖出模态内的退出只置状态；停用探测延后到模态收口，避免关机取消时重新进入 Pending 产生延迟抑制隐藏。
    if (guard_) {
        if (services_.island != nullptr && services_.island->DragOutActive()) {
            sync_guard_after_drag_out_ = true;
        } else {
            guard_->SetEnabled(false);
        }
    }
}

void IslandCoordinator::OnExitCancelled() {
    // 退出已取消：拖出收口时不得再执行退出清理，保持条带与轮询原状
    prepare_exit_after_drag_out_ = false;
    const bool drag_out = services_.island != nullptr && services_.island->DragOutActive();
    if (services_.dock != nullptr && services_.preferences->dock_visible) {
        services_.dock->ShowAnimated();
    }
    if (drag_out) {
        // 拖出模态内只登记恢复边沿与待同步状态，不在模态中重新启用探测产生延迟隐藏。
        sync_guard_after_drag_out_ = true;
        if (services_.island != nullptr) {
            services_.island->RegisterDeferredRestore();
        }
    } else {
        SyncImmersiveGuardEnabled();
        if (services_.island != nullptr && services_.preferences->island_visible && guard_ &&
            guard_->availability() == IslandAvailability::Clear) {
            services_.island->ShowIsland();
            services_.media->Refresh();
        }
    }
}

bool IslandCoordinator::SettleStartupPending() {
    bool island_shown = false;
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Clear;
    if (services_.preferences->island_visible && availability == IslandAvailability::Clear &&
        !*services_.exiting && services_.island != nullptr) {
        services_.island->ShowIsland();
        island_shown = true;
    }
    if (pending_open_) {
        const IslandOpenDecision decision = DecideIslandOpenRequest(
            availability, services_.preferences->island_visible, *services_.exiting);
        if (decision.action == IslandOpenAction::ShowAndExpand && !*services_.exiting &&
            services_.island != nullptr) {
            if (decision.persist_preference && !services_.preferences->island_visible) {
                services_.preferences->island_visible = true;
                services_.queue_preferences_save();
            }
            const bool drag_out = services_.island->DragOutActive();
            if (!drag_out) {
                if (!island_shown) {
                    services_.island->ShowIsland();
                    island_shown = true;
                }
                services_.island->Expand();
                services_.media->Refresh();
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
    prepare_exit_after_drag_out_ = false;
    guard_.reset();
}

}  // namespace gw
