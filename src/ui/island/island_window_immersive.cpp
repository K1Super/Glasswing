// 灵动岛沉浸抑制表现职责：进入抑制的全链路静默、拖出模态延迟收口与恢复悬停守卫。
#include "ui/island/island_window.h"

namespace gw {
namespace {

// 进入抑制的视觉收回压缩系数：保留收回观感同时尽快释放屏幕。
constexpr float kImmersiveExitTimeScale = 0.45f;

}  // namespace

bool IslandWindow::IsSurfaceActive() const {
    return visible_ && !immersive_suppressed_ && !drag_out_active_;
}

void IslandWindow::SetImmersiveSuppressed(bool suppressed) {
    if (drag_out_active_) {
        // OLE 模态循环重入期间只记录目标状态，由收口统一结算。
        if (immersive_suppressed_ != suppressed || !immersion_deferred_) {
            immersive_suppressed_ = suppressed;
            immersion_deferred_ = true;
            if (!suppressed) {
                // 恢复边沿登记继续可见；同时取消关机退出遗留的延迟隐藏。
                if (visible_) {
                    restore_deferred_ = true;
                }
                if (hide_deferred_exit_ || quitting_) {
                    hide_deferred_exit_ = false;
                    if (restore_deferred_) {
                        quitting_ = false;
                    }
                }
            }
        }
        return;
    }
    if (immersive_suppressed_ == suppressed) {
        return;
    }
    immersive_suppressed_ = suppressed;
    immersion_deferred_ = false;
    if (suppressed) {
        SuspendForImmersive();
    }
}

void IslandWindow::RegisterDeferredRestore() {
    if (!drag_out_active_) {
        return;
    }
    if (visible_) {
        restore_deferred_ = true;
    }
    hide_deferred_exit_ = false;
    if (restore_deferred_) {
        quitting_ = false;
    }
}

void IslandWindow::SuspendForImmersive() {
    suppressed_screenshot_slot_.Clear();
    ClearSignal();
    // 结束形变，避免退场窗口内形变收尾重新布防钩子或定时器。
    morphing_ = false;
    to_state_ = IslandState::Compact;
    from_state_ = IslandState::Compact;
    ClearInteraction();
    hover_id_ = -1;
    hover_row_ = -1;
    hover_.Set(-1);
    hover_enter_armed_ = false;
    hover_leave_armed_ = false;
    hover_intent_valid_ = false;
    hover_inside_since_ = 0.0;
    pressed_ = false;
    pressed_hit_ = {};
    press_inside_ = false;
    pressed_file_.clear();
    seeking_ = false;
    dragging_scroll_ = false;
    scroll_velocity_ = 0.0f;
    CloseContextMenu();
    DisarmClickAway();
    ClearToast();
    resume_hover_guard_ = false;

    // 无副作用恢复拖入前页签，不调用会启动定时器与重绘的 HandleTab。
    if (drag_tab_switched_) {
        drag_tab_switched_ = false;
        if (tab_ == IslandTab::Files) {
            tab_ = drag_previous_tab_;
        }
    }
    drag_previous_tab_ = IslandTab::Media;
    drop_active_ = false;
    drop_acceptable_ = false;
    drop_paths_.clear();

    // 显式杀死全部灵动岛定时器与基类设备重试，抑制期不残留任何周期回调。
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    StopHoverAudit();
    KillTimer(hwnd(), kClickAwayTimer);
    KillTimer(hwnd(), kTimelineTimer);
    KillTimer(hwnd(), kFeedbackTimer);
    KillTimer(hwnd(), kFilePollTimer);
    CancelDeviceRetry();

    if (visible_) {
        HideIsland(kImmersiveExitTimeScale);
    } else {
        // 已隐藏或正在退场：不播放新动画，直接收敛并停帧。
        exit_slide_pending_ = false;
        entrance_.Stop();
        Hide();
    }
}

void IslandWindow::HardHide() {
    if (drag_out_active_) {
        hide_deferred_hard_ = true;
        restore_deferred_ = false;
        return;
    }
    hide_deferred_hard_ = false;
    hide_deferred_exit_ = false;
    hide_deferred_ = false;
    hide_deferred_scale_ = 1.0f;
    restore_deferred_ = false;
    immersion_deferred_ = false;
    ClearSignal();
    visible_ = false;
    morphing_ = false;
    to_state_ = IslandState::Compact;
    ClearInteraction();
    CloseContextMenu();
    DisarmClickAway();
    StopHoverAudit();
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    KillTimer(hwnd(), kTimelineTimer);
    KillTimer(hwnd(), kFeedbackTimer);
    KillTimer(hwnd(), kFilePollTimer);
    CancelDeviceRetry();
    exit_slide_pending_ = false;
    entrance_.Stop();
    ClearToast();
    Hide();
}

void IslandWindow::ApplyDeferredPresentation() {
    const bool hard = hide_deferred_hard_;
    const bool exit_hide = hide_deferred_exit_;
    const bool plain_hide = hide_deferred_;
    const bool immersion_hide = immersion_deferred_ && immersive_suppressed_;
    const bool restore = restore_deferred_;
    const float scale = hide_deferred_scale_;
    hide_deferred_hard_ = false;
    hide_deferred_exit_ = false;
    hide_deferred_ = false;
    hide_deferred_scale_ = 1.0f;
    restore_deferred_ = false;
    immersion_deferred_ = false;

    // 优先级：硬隐藏 > 退出/普通隐藏 > 抑制隐藏 > 恢复继续可见。
    if (hard) {
        HardHide();
        return;
    }
    if (exit_hide || plain_hide) {
        HideIsland(scale > 0.05f ? scale : 1.0f);
        return;
    }
    if (immersion_hide || immersive_suppressed_) {
        SuspendForImmersive();
        return;
    }
    if (restore) {
        return;
    }
}

}  // namespace gw
