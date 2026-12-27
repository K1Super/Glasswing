#include "app/lifecycle_coordinator.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "base/win_util.h"
#include "ui/island/island_window.h"
#include "ui/taskbar/dock/dock_window.h"

#include <dwmapi.h>

namespace gw {

LifecycleCoordinator::LifecycleCoordinator(AppHostServices& services) : services_(services) {}

LifecycleCoordinator::~LifecycleCoordinator() = default;

void LifecycleCoordinator::SetExiting(bool value) {
    *services_.exiting = value;
}

bool LifecycleCoordinator::Exiting() const {
    return *services_.exiting;
}

void LifecycleCoordinator::PlayStartupEntrance() {
    WaitForDesktopReady();
    // 灵动岛显示偏好可见且探测尚未给出首帧时，追加短暂消息泵等待首帧，避免启动闪现
    if (services_.preferences->island_visible && services_.guard_enabled() &&
        services_.guard_availability() == IslandAvailability::Pending) {
        const uint64_t deadline = GetTickCount64() + kStartupImmersiveWaitMs;
        while (services_.guard_availability() == IslandAvailability::Pending &&
               GetTickCount64() < deadline) {
            PumpFor(4);
        }
    }
    *services_.startup_phase = false;

    const bool island_shown = services_.settle_startup_island();
    if (!services_.preferences->dock_visible || services_.dock == nullptr) {
        return;
    }
    // 开机编排：灵动岛先自顶部进入，任务栏错峰 90ms 自底部进入；
    // 只显示一个界面、灵动岛未展示或动画禁用时不预留空档
    if (island_shown && AnimationsEnabled() && *services_.host != nullptr) {
        SetTimer(*services_.host, kEntranceDockTimer, kEntranceDockDelayMs, nullptr);
    } else {
        services_.dock->ShowAnimated();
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
    services_.begin_exit();
    if (services_.island != nullptr) {
        services_.island->SetQuitting();
    }
    if (services_.dock != nullptr && services_.preferences->dock_visible) {
        services_.dock->HideAnimated(shutdown ? 0.47f : 1.0f);
    }
    if (services_.island != nullptr && services_.preferences->island_visible) {
        // 关机与禁用动画时同步收回；正常退出时灵动岛错峰 60ms
        if (shutdown || !AnimationsEnabled() || *services_.host == nullptr) {
            services_.island->HideIsland(shutdown ? 0.35f : 1.0f);
        } else if (!island_exit_armed_) {
            SetTimer(*services_.host, kIslandExitTimer, kIslandExitDelayMs, nullptr);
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
    if (!*services_.shutting_down) {
        services_.begin_exit();
        const bool drag_out = services_.island != nullptr && services_.island->DragOutActive();
        if (!drag_out) {
            PlayExitAndWait(kShutdownWaitBudgetMs, true);
        }
        // 查询结束会话期间必须完成落盘：系统可能在随后的结束阶段直接终止进程，
        // 不能把待写偏好与固定项留给正常退出路径
        if (services_.flush_persistence) {
            services_.flush_persistence();
        }
    }
}

void LifecycleCoordinator::HandleSessionEnded(WPARAM wparam) {
    if (wparam != 0) {
        // 系统已进入关机流程：剩余动画直接收敛，不再占用关停时间
        *services_.system_shutdown = true;
        services_.begin_exit();
        if (services_.island != nullptr) {
            services_.island->HardHide();
        }
        if (services_.dock != nullptr) {
            services_.dock->Hide();
        }
        PostQuitMessage(0);
    } else if (*services_.exiting || *services_.system_shutdown) {
        // 关机取消：复位退出状态并恢复界面与探测，拖出模态内由窗口延迟收口结算
        *services_.system_shutdown = false;
        *services_.exiting = false;
        if (*services_.host != nullptr) {
            KillTimer(*services_.host, kIslandExitTimer);
            KillTimer(*services_.host, kEntranceDockTimer);
        }
        island_exit_armed_ = false;
        services_.on_island_exit_cancelled();
    }
}

void LifecycleCoordinator::OnEntranceDockTimer() {
    KillTimer(*services_.host, kEntranceDockTimer);
    if (services_.dock != nullptr && services_.preferences->dock_visible) {
        services_.dock->ShowAnimated();
    }
}

void LifecycleCoordinator::OnIslandExitTimer() {
    KillTimer(*services_.host, kIslandExitTimer);
    island_exit_armed_ = false;
    if (services_.island != nullptr && services_.preferences->island_visible) {
        services_.island->HideIsland();
    }
}

void LifecycleCoordinator::OnDisplayChangeTimer() {
    KillTimer(*services_.host, kDisplayChangeTimer);
    display_change_armed_ = false;
    services_.guard_notify_display_changed();
}

void LifecycleCoordinator::ScheduleDisplayConfigurationCheck() {
    if (*services_.host == nullptr || display_change_armed_) {
        return;
    }
    if (SetTimer(*services_.host, kDisplayChangeTimer, kDisplayChangeCoalesceMs, nullptr) != 0) {
        display_change_armed_ = true;
    }
}

void LifecycleCoordinator::DisarmTimers() {
    island_exit_armed_ = false;
    display_change_armed_ = false;
}

}  // namespace gw
