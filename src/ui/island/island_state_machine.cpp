// 灵动岛状态机职责：三态形变、入退场、自动隐藏、闲置看护与沉浸抑制。
#include "ui/island/island_state_machine.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 进入抑制的视觉收回压缩系数：保留收回观感同时尽快释放屏幕。
constexpr float kImmersiveExitTimeScale = 0.45f;

}  // namespace

void IslandStateMachine::ShowIsland() {
    if (owner_.drag_out_active_) {
        // OLE 模态循环内只登记恢复请求，收口后再结算可见性；恢复边沿覆盖旧的延迟隐藏。
        owner_.restore_deferred_ = true;
        owner_.hide_deferred_ = false;
        owner_.hide_deferred_exit_ = false;
        return;
    }
    if (owner_.immersive_suppressed_) {
        return;
    }
    const bool window_visible = owner_.hwnd() != nullptr && IsWindowVisible(owner_.hwnd()) != FALSE;
    if (owner_.visible_ && window_visible && !owner_.entrance_.active() &&
        owner_.presence() == IslandWindow::Presence::Shown) {
        // 已稳定展示时的重复展示请求保持幂等，不重置展开/紧凑状态也不重播入场。
        return;
    }
    owner_.state_machine_.ResetToCompact();
    owner_.quitting_ = false;
    owner_.visible_ = true;
    owner_.geometry_.ApplyGeometry();
    owner_.state_machine_.RaiseAboveAll();
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 沉浸抑制快速退出时补呈现期间暂存的截图提示；超过新鲜度视为全屏场景内截图，不追溯弹出
    CaptureNotice deferred;
    if (owner_.suppressed_screenshot_slot_.Take(now, 2.0f, &deferred)) {
        owner_.pending_slot_.Offer(deferred, now);
        owner_.signal_has_pending_ = true;
    }
    // 退场动画仍在屏幕内时从当前进度反向接续；窗口已隐藏则清除残余退场相位重新入场。
    if (window_visible && owner_.entrance_.active() &&
        owner_.entrance_.direction() == EntranceDirection::Exit) {
        owner_.entrance_.Reverse(now, 0);
    } else {
        if (!window_visible) {
            owner_.entrance_.Stop();
        }
        owner_.entrance_.Start(EntranceDirection::Enter, now, animate);
    }
    owner_.exit_slide_pending_ = false;
    // 恢复悬停守卫：几何定型后、滑动/显示前按真实光标是否落在岛体最终矩形内设置。
    POINT cursor{};
    if (GetCursorPos(&cursor)) {
        const RECT rect = owner_.final_rect();
        owner_.resume_hover_guard_ = PtInRect(&rect, cursor) != FALSE;
    } else {
        owner_.resume_hover_guard_ = false;
    }
    if (animate) {
        // 自屏幕顶部上方滑入：隐藏位置为负偏移，与底部任务栏的入场方向相反
        const float scale = static_cast<float>(owner_.dpi()) / 96.0f;
        owner_.SlideIn(-static_cast<int>(std::lround(IslandStateMachine::kIslandEnterOffsetDip * scale)),
                IslandStateMachine::kIslandEnterShellSeconds);
        owner_.MarkShown();
    } else {
        // 禁用动画时直接收敛，不留下反向接续的中间透明度
        owner_.entrance_.Stop();
        owner_.Show(SW_SHOWNOACTIVATE);
    }
    owner_.state_machine_.UpdateTimelineTimer();
    owner_.idle_from_ = AnimationClockSeconds();
    // 长曲目轮播与徽记形态都由帧循环推进：展示即启动，无敌帧时自然收敛
    owner_.StartFrames();
    if (!owner_.entrance_.active()) {
        owner_.signal_presenter_.PumpSignal(now);
    }
}

void IslandStateMachine::HideIsland(float time_scale) {
    if (owner_.drag_out_active_) {
        // OLE 模态循环内禁止触碰窗口，只登记延迟隐藏并保留压缩系数。
        if (owner_.quitting_) {
            owner_.hide_deferred_exit_ = true;
        } else {
            owner_.hide_deferred_ = true;
        }
        owner_.hide_deferred_scale_ = time_scale;
        owner_.restore_deferred_ = false;
        return;
    }
    owner_.signal_presenter_.ClearSignal();
    if (!owner_.visible_) {
        return;
    }
    owner_.visible_ = false;
    owner_.logo_motion_.Reset();
    owner_.input_.ClearInteraction();
    owner_.menu_controller_.CloseContextMenu();
    KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
    owner_.input_.StopHoverAudit();
    owner_.click_away_.DisarmClickAway();
    KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    owner_.marquee_.StopMarqueePoll();
    owner_.CancelDeviceRetry();
    const bool animate = AnimationsEnabled() && owner_.hwnd() != nullptr && IsWindowVisible(owner_.hwnd());
    const double now = AnimationClockSeconds();
    // 入场途中隐藏：从当前进度反向接续并同步压缩全部时长，内容亮度不回到完整值
    if (owner_.entrance_.active() && owner_.entrance_.direction() == EntranceDirection::Enter) {
        owner_.entrance_.Reverse(now, 0, time_scale);
    } else {
        owner_.entrance_.Start(EntranceDirection::Exit, now, animate, time_scale);
    }
    owner_.exit_slide_pending_ = animate;
    if (!animate) {
        owner_.entrance_.Stop();
        owner_.Hide();
        owner_.state_machine_.ResetToCompact();
        owner_.geometry_.ApplyGeometry();
        return;
    }
    // 内容先淡出，壳体在延迟之后向上收回；帧循环先行启动
    owner_.StartFrames();
}

void IslandStateMachine::Expand() {
    if (owner_.immersive_suppressed_ || owner_.drag_out_active_) {
        return;
    }
    if (!owner_.visible_) {
        owner_.state_machine_.ShowIsland();
    }
    if (!owner_.visible_) {
        return;
    }
    // 面板打开即整体置顶：玻璃表面与内容同属一个窗口，必须一起压在其他窗口之上
    owner_.state_machine_.RaiseAboveAll();
    if (owner_.state_ != IslandState::Expanded) {
        owner_.state_machine_.SetState(IslandState::Expanded);
    }
}

void IslandStateMachine::ResetToCompact() {
    owner_.signal_presenter_.ClearSignal();
    owner_.state_ = IslandState::Compact;
    owner_.from_state_ = IslandState::Compact;
    owner_.to_state_ = IslandState::Compact;
    owner_.morphing_ = false;
    owner_.morph_t_ = 1.0f;
    owner_.input_.StopHoverAudit();
    owner_.hover_intent_valid_ = false;
    owner_.hover_inside_since_ = 0.0;
    owner_.metrics_ = MetricsFor(IslandState::Compact);
    owner_.metrics_from_ = owner_.metrics_;
    for (int i = 0; i < kIslandTabCount; ++i) {
        owner_.scroll_[i] = 0.0f;
        owner_.scroll_target_[i] = 0.0f;
    }
    owner_.scroll_velocity_ = 0.0f;
    owner_.tab_transition_active_ = false;
    owner_.hover_.Reset();
    owner_.hover_id_ = -1;
    owner_.hover_row_ = -1;
    owner_.pressed_ = false;
    owner_.pressed_hit_ = {};
    owner_.press_inside_ = false;
    owner_.pressed_file_.clear();
    owner_.drag_out_blocked_ = false;
    owner_.theme_apply_deferred_ = false;
    owner_.outside_seen_ = false;
    owner_.dragging_scroll_ = false;
    owner_.seeking_ = false;
    owner_.pending_seek_seconds_ = -1.0;
    owner_.pending_seek_until_ = 0.0;
    owner_.copied_id_ = 0;
    owner_.copied_until_ = 0.0;
    owner_.copied_shot_id_ = 0;
    owner_.copied_shot_until_ = 0.0;
    owner_.peek_suppressed_ = false;
    owner_.cursor_inside_ = false;
    owner_.marquee_title_.clear();
    owner_.marquee_text_width_ = 0.0f;
    owner_.marquee_started_ = 0.0;
    owner_.marquee_next_ = 0.0;
    owner_.marquee_overflow_ = false;
    owner_.marquee_scrolling_ = false;
    owner_.marquee_strip_running_ = false;
    owner_.marquee_signal_resume_ = false;
    // 复位即吸附：下一次展示不应带封面槽的入场过渡
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    owner_.artwork_span_target_ = snapshot != nullptr && snapshot->artwork ? 1.0f : 0.0f;
    owner_.artwork_span_ = owner_.artwork_span_target_;
    owner_.artwork_span_from_ = owner_.artwork_span_;
    owner_.artwork_span_started_ = 0.0;
    owner_.dock_hidden_ = 0.0f;
    owner_.dock_hidden_target_ = 0.0f;
    owner_.drag_tab_switched_ = false;
    owner_.drag_previous_tab_ = IslandTab::Media;
    owner_.top_hot_zone_ = false;
    KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    owner_.feedback_.ClearToast();
    owner_.content_controller_.ApplyRoleTokens(false);
}

void IslandStateMachine::SetState(IslandState next) {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    // 形变目标已经等于 next 时不重启动画：中断只发生在目标改变时
    if (next == owner_.state_) {
        return;
    }
    // 信号交接形变收敛前的新状态请求只排队，不在同一帧叠加第二次形变
    if (AnimationsEnabled() && owner_.morph_from_signal_ && owner_.morphing_ && next != owner_.state_) {
        if (next == IslandState::Expanded) {
            owner_.pending_slot_.Clear();
            owner_.signal_has_pending_ = false;
        }
        owner_.pending_state_after_handoff_ = next;
        owner_.has_pending_state_after_handoff_ = true;
        return;
    }
    owner_.signal_presenter_.CancelActiveSignal(next == IslandState::Expanded);
    owner_.input_.CancelPress();
    owner_.input_.CancelSeek();
    owner_.scroll_velocity_ = 0.0f;
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    if (animate) {
        owner_.metrics_from_ = owner_.metrics_;
        owner_.from_state_ = owner_.morphing_ ? (owner_.morph_t_ < 0.5f ? owner_.from_state_ : owner_.to_state_) : owner_.state_;
        owner_.to_state_ = next;
        owner_.state_ = next;
        owner_.morph_t_ = 0.0f;
        owner_.morph_started_ = now;
        switch (next) {
            case IslandState::Expanded:
                owner_.morph_duration_ = island_timing::kExpandSeconds;
                break;
            case IslandState::Peek:
                owner_.morph_duration_ = island_timing::kPeekSeconds;
                break;
            case IslandState::Compact:
                owner_.morph_duration_ = owner_.from_state_ == IslandState::Expanded
                                      ? island_timing::kCollapseSeconds
                                      : island_timing::kCompactSeconds;
                break;
        }
        owner_.morphing_ = true;
    } else {
        // 减少动效：直接切换到目标几何，只保留内容本身的可用性
        owner_.morph_from_signal_ = false;
        owner_.signal_snapshot_ = {};
        owner_.has_pending_state_after_handoff_ = false;
        owner_.pending_state_after_handoff_ = IslandState::Compact;
        owner_.from_state_ = next;
        owner_.to_state_ = next;
        owner_.state_ = next;
        owner_.metrics_ = MetricsFor(next);
        owner_.metrics_from_ = owner_.metrics_;
        owner_.morph_t_ = 1.0f;
        owner_.morphing_ = false;
        owner_.geometry_.ApplyGeometry();
    }
    // 胶囊与速览期开启低频指针巡检：不依赖可能被形变或呈现切换吃掉的一次性进入/离开消息
    if (next == IslandState::Compact || next == IslandState::Peek) {
        owner_.input_.StartHoverAudit();
    } else {
        owner_.input_.StopHoverAudit();
    }
    // 胶囊与面板的内容密度不同，令牌随形态一起切换；基类负责颜色过渡。
    owner_.content_controller_.ApplyRoleTokens(animate);
    owner_.hover_id_ = -1;
    owner_.hover_row_ = -1;
    owner_.hover_.Set(-1);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
    owner_.hover_enter_armed_ = false;
    owner_.hover_leave_armed_ = false;
    owner_.hover_intent_valid_ = false;
    owner_.hover_inside_since_ =
        (next == IslandState::Compact && owner_.cursor_inside_) ? AnimationClockSeconds() : 0.0;
    owner_.tab_transition_active_ = false;
    if (next == IslandState::Expanded) {
        // 展开的面板绝不自动隐藏：立即把壳体带回完整位置并重置闲置起点
        owner_.state_machine_.SetDockHidden(0.0f);
        owner_.idle_from_ = AnimationClockSeconds();
        owner_.click_away_.ArmClickAway();
        if (owner_.tab_ == IslandTab::Clipboard) {
            owner_.clipboard_.RequestThumbnails();
        } else if (owner_.tab_ == IslandTab::Screenshots) {
            owner_.screenshots_.RequestThumbnails();
        } else if (owner_.tab_ == IslandTab::Files) {
            owner_.content_controller_.RequestFileIcons();
            owner_.content_controller_.PollFileStatus();
        }
    } else {
        owner_.click_away_.DisarmClickAway();
        owner_.menu_controller_.CloseContextMenu();
        KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
        owner_.feedback_.ClearToast();
    }
    owner_.state_machine_.UpdateTimelineTimer();
    owner_.idle_from_ = now;
    if (animate) {
        owner_.StartFrames();
    }
    owner_.Refresh();
    if (owner_.state_ == IslandState::Compact && !owner_.morphing_ &&
        owner_.presence() == IslandWindow::Presence::Shown && !owner_.entrance_.active()) {
        owner_.signal_presenter_.PumpSignal(now);
    }
}

void IslandStateMachine::Dismiss() {
    if (owner_.state_ != IslandState::Expanded) {
        return;
    }
    // 光标仍在面板上时关闭，悬停不应立刻把胶囊重新抬成速览；
    // 必须离开后再进入才恢复悬停展开
    owner_.peek_suppressed_ = owner_.cursor_inside_;
    owner_.state_machine_.SetState(IslandState::Compact);
}

void IslandStateMachine::UpdateTimelineTimer() {
    if (!owner_.state_machine_.IsSurfaceActive() || owner_.signal_presenter_.SignalCoversResidentContent()) {
        KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
        return;
    }
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    // 播放态取展示值：点击后立即按新状态启停进度推进，不等快照回读
    const bool playing = snapshot != nullptr && snapshot->available && owner_.content_controller_.DisplayPlaying() &&
                         snapshot->duration_seconds > 0.0 && !owner_.morphing_;
    if (!playing) {
        KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
        return;
    }
    // 展开的媒体页需要连续进度；速览态进度条按低频推进；
    // 常驻胶囊不显示进度，滚动由合成器驱动，不保留周期重绘唤醒
    if (owner_.state_ == IslandState::Expanded) {
        if (owner_.tab_ == IslandTab::Media) {
            SetTimer(owner_.hwnd(), IslandWindow::kTimelineTimer, 50, nullptr);
        } else {
            KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
        }
        return;
    }
    if (owner_.state_ == IslandState::Peek) {
        SetTimer(owner_.hwnd(), IslandWindow::kTimelineTimer, 250, nullptr);
    } else {
        KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
    }
}

void IslandStateMachine::RaiseAboveAll() {
    if (owner_.hwnd() == nullptr) {
        return;
    }
    // 顶级置顶窗口之间仍有前后次序：每次展示或展开都重新置顶一次，
    // 保证整个玻璃面板（而不只是内容）压在其他任意窗口之上。
    SetWindowPos(owner_.hwnd(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool IslandStateMachine::CanAutoHide() const {
    // 任何交互、形变、拖放、反馈都视为活跃：自动隐藏只在完全静止的常驻态发生；
    // 入场与退场期间同样禁用，避免入场未完成就被收起
    return owner_.visible_ && AnimationsEnabled() && owner_.presence() == IslandWindow::Presence::Shown &&
           !owner_.entrance_.active() && owner_.state_ == IslandState::Compact && !owner_.morphing_ &&
           owner_.signal_phase_ == SignalPhase::Idle && !owner_.signal_has_pending_ &&
           !owner_.cursor_inside_ && !owner_.pressed_ && !owner_.dragging_scroll_ && !owner_.seeking_ &&
           !owner_.drop_active_ && owner_.toast_until_ <= 0.0;
}

void IslandStateMachine::TickIdleWatch() {
    if (!owner_.visible_ || owner_.presence() != IslandWindow::Presence::Shown) {
        return;
    }
    const double now = AnimationClockSeconds();
    // 播放态与进度、播放键、徽记律动同源：点击瞬间的乐观态同样视为正在播放
    const bool playing = owner_.content_controller_.MediaPresent() && owner_.content_controller_.DisplayPlaying();
    const IdleHideDecision decision = EvaluateIdleHide(
        playing, owner_.state_machine_.CanAutoHide(), owner_.dock_hidden_target_ > 0.5f, now - owner_.idle_from_);
    if (decision.reset_idle) {
        owner_.idle_from_ = now;
    }
    if (decision.hide) {
        owner_.state_machine_.SetDockHidden(1.0f);
    }
    // 播放中壳体却停在边缘条（此前闲置或提示回隐造成）：常驻信息必须回到完整胶囊
    if (playing && owner_.dock_hidden_target_ > 0.5f) {
        owner_.state_machine_.RevealFromTop();
    }
}

void IslandStateMachine::SetDockHidden(float target, float duration, bool force_restart) {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    if (!force_restart && owner_.dock_hidden_target_ == target) {
        return;
    }
    owner_.dock_hidden_target_ = target;
    owner_.dock_anim_from_ = owner_.dock_hidden_;
    owner_.dock_anim_started_ = AnimationClockSeconds();
    // 恢复比收起略快一点：唤出要跟手，收起要从容
    owner_.dock_anim_duration_ =
        duration > 0.0f ? duration : (target >= 1.0f ? 0.46f : 0.40f);
    owner_.StartFrames();
}

void IslandStateMachine::RevealFromTop() {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    if (owner_.dock_hidden_target_ > 0.0f) {
        owner_.idle_from_ = AnimationClockSeconds();
        // 唤出时重新置顶：用户此刻正在与壳体交互，面板必须完整可见
        owner_.state_machine_.RaiseAboveAll();
        owner_.state_machine_.SetDockHidden(0.0f);
    }
}

bool IslandStateMachine::IsSurfaceActive() const {
    return owner_.visible_ && !owner_.immersive_suppressed_ && !owner_.drag_out_active_;
}

void IslandStateMachine::SetImmersiveSuppressed(bool suppressed) {
    if (owner_.drag_out_active_) {
        // OLE 模态循环重入期间只记录目标状态，由收口统一结算。
        if (owner_.immersive_suppressed_ != suppressed || !owner_.immersion_deferred_) {
            owner_.immersive_suppressed_ = suppressed;
            owner_.immersion_deferred_ = true;
            if (!suppressed) {
                // 恢复边沿登记继续可见；同时取消关机退出遗留的延迟隐藏。
                if (owner_.visible_) {
                    owner_.restore_deferred_ = true;
                }
                if (owner_.hide_deferred_exit_ || owner_.quitting_) {
                    owner_.hide_deferred_exit_ = false;
                    if (owner_.restore_deferred_) {
                        owner_.quitting_ = false;
                    }
                }
            }
        }
        return;
    }
    if (owner_.immersive_suppressed_ == suppressed) {
        return;
    }
    owner_.immersive_suppressed_ = suppressed;
    owner_.immersion_deferred_ = false;
    if (suppressed) {
        owner_.state_machine_.SuspendForImmersive();
    }
}

void IslandStateMachine::RegisterDeferredRestore() {
    if (!owner_.drag_out_active_) {
        return;
    }
    if (owner_.visible_) {
        owner_.restore_deferred_ = true;
    }
    owner_.hide_deferred_exit_ = false;
    if (owner_.restore_deferred_) {
        owner_.quitting_ = false;
    }
}

void IslandStateMachine::SuspendForImmersive() {
    owner_.suppressed_screenshot_slot_.Clear();
    owner_.signal_presenter_.ClearSignal();
    // 结束形变，避免退场窗口内形变收尾重新布防钩子或定时器。
    owner_.morphing_ = false;
    owner_.to_state_ = IslandState::Compact;
    owner_.from_state_ = IslandState::Compact;
    owner_.input_.ClearInteraction();
    owner_.hover_id_ = -1;
    owner_.hover_row_ = -1;
    owner_.hover_.Set(-1);
    owner_.hover_enter_armed_ = false;
    owner_.hover_leave_armed_ = false;
    owner_.hover_intent_valid_ = false;
    owner_.hover_inside_since_ = 0.0;
    owner_.pressed_ = false;
    owner_.pressed_hit_ = {};
    owner_.press_inside_ = false;
    owner_.pressed_file_.clear();
    owner_.seeking_ = false;
    owner_.dragging_scroll_ = false;
    owner_.scroll_velocity_ = 0.0f;
    owner_.menu_controller_.CloseContextMenu();
    owner_.click_away_.DisarmClickAway();
    owner_.feedback_.ClearToast();
    owner_.resume_hover_guard_ = false;

    // 无副作用恢复拖入前页签，不调用会启动定时器与重绘的 HandleTab。
    if (owner_.drag_tab_switched_) {
        owner_.drag_tab_switched_ = false;
        if (owner_.tab_ == IslandTab::Files) {
            owner_.tab_ = owner_.drag_previous_tab_;
        }
    }
    owner_.drag_previous_tab_ = IslandTab::Media;
    owner_.drop_active_ = false;
    owner_.drop_acceptable_ = false;
    owner_.drop_paths_.clear();

    // 显式杀死全部灵动岛定时器与基类设备重试，抑制期不残留任何周期回调。
    KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
    owner_.input_.StopHoverAudit();
    KillTimer(owner_.hwnd(), IslandWindow::kClickAwayTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    owner_.marquee_.StopMarqueePoll();
    owner_.CancelDeviceRetry();

    if (owner_.visible_) {
        owner_.state_machine_.HideIsland(kImmersiveExitTimeScale);
    } else {
        // 已隐藏或正在退场：不播放新动画，直接收敛并停帧。
        owner_.exit_slide_pending_ = false;
        owner_.entrance_.Stop();
        owner_.Hide();
    }
}

void IslandStateMachine::HardHide() {
    if (owner_.drag_out_active_) {
        owner_.hide_deferred_hard_ = true;
        owner_.restore_deferred_ = false;
        return;
    }
    owner_.hide_deferred_hard_ = false;
    owner_.hide_deferred_exit_ = false;
    owner_.hide_deferred_ = false;
    owner_.hide_deferred_scale_ = 1.0f;
    owner_.restore_deferred_ = false;
    owner_.immersion_deferred_ = false;
    owner_.signal_presenter_.ClearSignal();
    owner_.visible_ = false;
    owner_.morphing_ = false;
    owner_.to_state_ = IslandState::Compact;
    owner_.input_.ClearInteraction();
    owner_.menu_controller_.CloseContextMenu();
    owner_.click_away_.DisarmClickAway();
    owner_.input_.StopHoverAudit();
    KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kTimelineTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kFeedbackTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kFilePollTimer);
    owner_.marquee_.StopMarqueePoll();
    owner_.CancelDeviceRetry();
    owner_.exit_slide_pending_ = false;
    owner_.entrance_.Stop();
    owner_.feedback_.ClearToast();
    owner_.Hide();
}

void IslandStateMachine::ApplyDeferredPresentation() {
    const bool hard = owner_.hide_deferred_hard_;
    const bool exit_hide = owner_.hide_deferred_exit_;
    const bool plain_hide = owner_.hide_deferred_;
    const bool immersion_hide = owner_.immersion_deferred_ && owner_.immersive_suppressed_;
    const bool restore = owner_.restore_deferred_;
    const float scale = owner_.hide_deferred_scale_;
    owner_.hide_deferred_hard_ = false;
    owner_.hide_deferred_exit_ = false;
    owner_.hide_deferred_ = false;
    owner_.hide_deferred_scale_ = 1.0f;
    owner_.restore_deferred_ = false;
    owner_.immersion_deferred_ = false;

    // 优先级：硬隐藏 > 退出/普通隐藏 > 抑制隐藏 > 恢复继续可见。
    if (hard) {
        owner_.state_machine_.HardHide();
        return;
    }
    if (exit_hide || plain_hide) {
        owner_.state_machine_.HideIsland(scale > 0.05f ? scale : 1.0f);
        return;
    }
    if (immersion_hide || owner_.immersive_suppressed_) {
        owner_.state_machine_.SuspendForImmersive();
        return;
    }
    if (restore) {
        return;
    }
}

void IslandStateMachine::OnTimelineTimer() {
    // 信号提示覆盖常驻内容时不重新布防/重绘，等相位结束再恢复
    if (!owner_.signal_presenter_.SignalCoversResidentContent() && owner_.dock_hidden_ < 0.999f) {
        owner_.Refresh();
    }
}

}  // namespace gw
