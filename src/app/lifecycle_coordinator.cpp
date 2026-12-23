#include "app/lifecycle_coordinator.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "base/win_util.h"
#include "ui/island/island_window.h"
#include "ui/taskbar/dock/dock_window.h"

#include <dwmapi.h>

namespace gw {

LifecycleCoordinator::LifecycleCoordinator(App& owner) : owner_(owner) {}

LifecycleCoordinator::~LifecycleCoordinator() = default;

void LifecycleCoordinator::SetExiting(bool value) {
    owner_.exiting_ = value;
}

bool LifecycleCoordinator::Exiting() const {
    return owner_.exiting_;
}

void LifecycleCoordinator::PlayStartupEntrance() {
    WaitForDesktopReady();
    // 灵动岛显示偏好可见且探测尚未给出首帧时，追加短暂消息泵等待首帧，避免启动闪现
    if (owner_.preferences_.island_visible && owner_.GuardEnabled() &&
        owner_.GuardAvailability() == IslandAvailability::Pending) {
        const uint64_t deadline = GetTickCount64() + kStartupImmersiveWaitMs;
        while (owner_.GuardAvailability() == IslandAvailability::Pending &&
               GetTickCount64() < deadline) {
            PumpFor(4);
        }
    }
    owner_.startup_phase_ = false;

    const bool island_shown = owner_.SettleStartupIsland();
    if (!owner_.preferences_.dock_visible || owner_.dock_ == nullptr) {
        return;
    }
    // 开机编排：灵动岛先自顶部进入，任务栏错峰 90ms 自底部进入；
    // 只显示一个界面、灵动岛未展示或动画禁用时不预留空档
    if (island_shown && AnimationsEnabled() && owner_.host_ != nullptr) {
        SetTimer(owner_.host_, kEntranceDockTimer, kEntranceDockDelayMs, nullptr);
    } else {
        owner_.dock_->ShowAnimated();
    }
}

void LifecycleCoordinator::WaitForDesktopReady() {
    const uint64_t start = GetTickCount64();
    for (;;) {
        BOOL composition = FALSE;
        if (SUCCEEDED(DwmIsCompositionEnabled(&composition)) && composition) {
            break;
        }
        if (GetTickCount64() - start >= kBootSettleMaxMs) {
            break;
        }
        PumpFor(4);
    }
    // 系统刚启动（就绪探测耗时明显）时追加稳定窗，吸收登录界面收尾；
    // 手动启动通常立即满足，不额外推迟入场
    if (GetTickCount64() - start > 200) {
        PumpFor(kBootSettleMs);
    }
}

void LifecycleCoordinator::PlayExitAndWait(uint32_t budget_ms, bool shutdown) {
    owner_.BeginExit();
    if (owner_.island_ != nullptr) {
        owner_.island_->SetQuitting();
    }
    if (owner_.dock_ != nullptr && owner_.preferences_.dock_visible) {
        owner_.dock_->HideAnimated(shutdown ? 0.47f : 1.0f);
    }
    if (owner_.island_ != nullptr && owner_.preferences_.island_visible) {
        // 关机与禁用动画时同步收回；正常退出时灵动岛错峰 60ms
        if (shutdown || !AnimationsEnabled() || owner_.host_ == nullptr) {
            owner_.island_->HideIsland(shutdown ? 0.35f : 1.0f);
        } else if (!island_exit_armed_) {
            SetTimer(owner_.host_, kIslandExitTimer, kIslandExitDelayMs, nullptr);
            island_exit_armed_ = true;
        }
    }
    PumpFor(budget_ms);
}

void LifecycleCoordinator::PumpFor(uint32_t duration_ms) {
    const uint64_t deadline = GetTickCount64() + duration_ms;
    for (;;) {
        MSG message{};
        bool quit = false;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                quit = true;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (quit || GetTickCount64() >= deadline) {
            return;
        }
        Sleep(1);
    }
}

void LifecycleCoordinator::HandleSessionEnding() {
    // 关机/注销：普通情况压缩退场并在预算内泵消息；拖出模态内只置状态不触碰窗口
    if (!owner_.shutting_down_) {
        owner_.BeginExit();
        const bool drag_out = owner_.island_ != nullptr && owner_.island_->DragOutActive();
        if (!drag_out) {
            PlayExitAndWait(kShutdownWaitBudgetMs, true);
        }
    }
}

void LifecycleCoordinator::HandleSessionEnded(WPARAM wparam) {
    if (wparam != 0) {
        // 系统已进入关机流程：剩余动画直接收敛，不再占用关停时间
        owner_.system_shutdown_ = true;
        owner_.BeginExit();
        if (owner_.island_ != nullptr) {
            owner_.island_->HardHide();
        }
        if (owner_.dock_ != nullptr) {
            owner_.dock_->Hide();
        }
        PostQuitMessage(0);
    } else if (owner_.exiting_ || owner_.system_shutdown_) {
        // 关机取消：复位退出状态并恢复界面与探测，拖出模态内由窗口延迟收口结算
        owner_.system_shutdown_ = false;
        owner_.exiting_ = false;
        if (owner_.host_ != nullptr) {
            KillTimer(owner_.host_, kIslandExitTimer);
            KillTimer(owner_.host_, kEntranceDockTimer);
        }
        island_exit_armed_ = false;
        owner_.OnIslandExitCancelled();
    }
}

void LifecycleCoordinator::OnEntranceDockTimer() {
    KillTimer(owner_.host_, kEntranceDockTimer);
    if (owner_.dock_ != nullptr && owner_.preferences_.dock_visible) {
        owner_.dock_->ShowAnimated();
    }
}

void LifecycleCoordinator::OnIslandExitTimer() {
    KillTimer(owner_.host_, kIslandExitTimer);
    island_exit_armed_ = false;
    if (owner_.island_ != nullptr && owner_.preferences_.island_visible) {
        owner_.island_->HideIsland();
    }
}

void LifecycleCoordinator::OnDisplayChangeTimer() {
    KillTimer(owner_.host_, kDisplayChangeTimer);
    display_change_armed_ = false;
    owner_.GuardNotifyDisplayConfigurationChanged();
    // 分辨率、缩放与显示拓扑都会改写环带几何：冻结样本必须重判
    owner_.ResetSceneBaselines();
}

void LifecycleCoordinator::ScheduleDisplayConfigurationCheck() {
    if (owner_.host_ == nullptr || display_change_armed_) {
        return;
    }
    if (SetTimer(owner_.host_, kDisplayChangeTimer, kDisplayChangeCoalesceMs, nullptr) != 0) {
        display_change_armed_ = true;
    }
}

void LifecycleCoordinator::DisarmTimers() {
    island_exit_armed_ = false;
    display_change_armed_ = false;
}

}  // namespace gw
