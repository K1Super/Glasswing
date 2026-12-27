// 灵动岛状态机职责：三态形变、入退场、自动隐藏、闲置看护与沉浸抑制。
#include "ui/island/island_state_machine.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/window/input_policy.h"
#include "ui/core/motion/frame_clock.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

}  // namespace

void IslandStateMachine::ShowIsland() {
    // 退出流程开始后展示路径不得复位退出标志：迟到的展示请求必须保持隐藏
    if (domains_.presentation.quitting_) {
        return;
    }
    if (domains_.drop.drag_out_active_) {
        // OLE 模态循环内只登记恢复请求，收口后再结算可见性；恢复边沿覆盖旧的延迟隐藏。
        domains_.presentation.deferred_.Push({DeferredCommand::Kind::Restore, 1.0f});
        return;
    }
    if (domains_.presentation.immersive_suppressed_) {
        return;
    }
    const bool window_visible = host_.window_handle() != nullptr && IsWindowVisible(host_.window_handle()) != FALSE;
    if (domains_.presentation.visible_ && window_visible && !domains_.presentation.entrance_.active() &&
        host_.interactive()) {
        // 已稳定展示时的重复展示请求保持幂等，不重置展开/紧凑状态也不重播入场。
        return;
    }
    peers_.state_machine->ResetToCompact();
    domains_.presentation.visible_ = true;
    peers_.geometry->ApplyGeometry();
    peers_.state_machine->RaiseAboveAll();
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 沉浸抑制快速退出时补呈现期间暂存的截图提示；超过新鲜度视为全屏场景内截图，不追溯弹出
    CaptureNotice deferred;
    if (domains_.signal.suppressed_screenshot_slot_.Take(now, 2.0f, &deferred)) {
        domains_.signal.pending_slot_.Offer(deferred, now);
        domains_.signal.signal_has_pending_ = true;
    }
    // 退场动画仍在屏幕内时从当前进度反向接续；窗口已隐藏则清除残余退场相位重新入场。
    if (window_visible && domains_.presentation.entrance_.active() &&
        domains_.presentation.entrance_.direction() == EntranceDirection::Exit) {
        domains_.presentation.entrance_.Reverse(now, 0);
    } else {
        if (!window_visible) {
            domains_.presentation.entrance_.Stop();
        }
        domains_.presentation.entrance_.Start(EntranceDirection::Enter, now, animate);
    }
    domains_.presentation.exit_slide_pending_ = false;
    // 恢复悬停守卫：几何定型后、滑动/显示前按真实光标是否落在岛体最终矩形内设置。
    POINT cursor{};
    if (GetCursorPos(&cursor)) {
        const RECT rect = host_.window_rect();
        domains_.gesture.resume_hover_guard_ = PtInRect(&rect, cursor) != FALSE;
    } else {
        domains_.gesture.resume_hover_guard_ = false;
    }
    if (animate) {
        // 自屏幕顶部上方滑入：隐藏位置为负偏移，与底部任务栏的入场方向相反
        const float scale = static_cast<float>(host_.effective_dpi()) / 96.0f;
        host_.SlideInFromHost(-static_cast<int>(std::lround(IslandStateMachine::kIslandEnterOffsetDip * scale)),
                island_timers::kIslandEnterShellSeconds);
    } else {
        // 禁用动画时直接收敛，不留下反向接续的中间透明度
        domains_.presentation.entrance_.Stop();
        host_.ShowNow();
    }
    peers_.state_machine->UpdateTimelineTimer();
    domains_.presentation.idle_from_ = AnimationClockSeconds();
    // 徽记形态与入场时间线由帧循环推进；长曲目轮播由合成器条带承担，不占帧循环
    host_.RequestFrames();
    if (!domains_.presentation.entrance_.active()) {
        peers_.signal_presenter->PumpSignal(now);
    }
}

void IslandStateMachine::HideIsland(float time_scale) {
    input::g_keyboard_capture.store(false, std::memory_order_relaxed);
    if (domains_.drop.drag_out_active_) {
        // OLE 模态循环内禁止触碰窗口，只登记延迟隐藏并保留压缩系数。
        domains_.presentation.deferred_.Push(
            {domains_.presentation.quitting_ ? DeferredCommand::Kind::ExitHide
                                             : DeferredCommand::Kind::PlainHide,
             time_scale});
        return;
    }
    peers_.signal_presenter->ClearSignal();
    if (!domains_.presentation.visible_) {
        return;
    }
    domains_.presentation.visible_ = false;
    domains_.presentation.logo_motion_.Reset();
    peers_.input->ClearInteraction();
    peers_.menu_controller->CloseContextMenu();
    KillTimer(host_.window_handle(), island_timers::kHoverEnter);
    KillTimer(host_.window_handle(), island_timers::kHoverLeave);
    peers_.input->StopHoverAudit();
    peers_.click_away->DisarmClickAway();
    KillTimer(host_.window_handle(), island_timers::kTimeline);
    KillTimer(host_.window_handle(), island_timers::kFeedback);
    KillTimer(host_.window_handle(), island_timers::kFilePoll);
    peers_.marquee->StopMarqueePoll();
    host_.CancelDeviceRetry();
    const bool animate = AnimationsEnabled() && host_.window_handle() != nullptr && IsWindowVisible(host_.window_handle());
    const double now = AnimationClockSeconds();
    // 入场途中隐藏：从当前进度反向接续并同步压缩全部时长，内容亮度不回到完整值
    if (domains_.presentation.entrance_.active() && domains_.presentation.entrance_.direction() == EntranceDirection::Enter) {
        domains_.presentation.entrance_.Reverse(now, 0, time_scale);
    } else {
        domains_.presentation.entrance_.Start(EntranceDirection::Exit, now, animate, time_scale);
    }
    domains_.presentation.exit_slide_pending_ = animate;
    if (!animate) {
        domains_.presentation.entrance_.Stop();
        host_.HideNow();
        peers_.state_machine->ResetToCompact();
        peers_.geometry->ApplyGeometry();
        return;
    }
    // 内容先淡出，壳体在延迟之后向上收回；帧循环先行启动
    host_.RequestFrames();
}

void IslandStateMachine::Expand() {
    if (domains_.presentation.immersive_suppressed_ || domains_.drop.drag_out_active_) {
        return;
    }
    if (!domains_.presentation.visible_) {
        peers_.state_machine->ShowIsland();
    }
    if (!domains_.presentation.visible_) {
        return;
    }
    // 面板打开即整体置顶：玻璃表面与内容同属一个窗口，必须一起压在其他窗口之上
    peers_.state_machine->RaiseAboveAll();
    if (domains_.presentation.state_ != IslandState::Expanded) {
        peers_.state_machine->SetState(IslandState::Expanded);
    }
}

void IslandStateMachine::ResetToCompact() {
    input::g_keyboard_capture.store(false, std::memory_order_relaxed);
    input::g_keyboard_entry.store(false, std::memory_order_relaxed);
    peers_.signal_presenter->ClearSignal();
    // 十域复位由协调者统一编排：各域只清自己的字段，跨域吸附由宿主补齐
    host_.ResetTransient(ResetKind::Compact);
    peers_.input->StopHoverAudit();
    domains_.marquee.marquee_title_.clear();
    domains_.marquee.marquee_text_width_ = 0.0f;
    domains_.marquee.ResetPhase(AnimationClockSeconds());
    domains_.marquee.marquee_strip_running_ = false;
    KillTimer(host_.window_handle(), island_timers::kFilePoll);
    peers_.feedback->ClearToast();
    // 抑制或拖出期间延迟的外观令牌在复位时统一应用。
    peers_.content_controller->ApplyTokens(false);
}

void IslandStateMachine::SetState(IslandState next) {
    if (!peers_.state_machine->IsSurfaceActive()) {
        return;
    }
    // 键盘捕获跟随目标态：展开即接管导航键，收起立即释放，不等形变结束。
    // 纯键盘入口标记同样跟随收起清理，避免下一次导航绕过指针门禁
    input::g_keyboard_capture.store(next == IslandState::Expanded,
                                    std::memory_order_relaxed);
    if (next != IslandState::Expanded) {
        input::g_keyboard_entry.store(false, std::memory_order_relaxed);
    }
    // 形变目标已经等于 next 时不重启动画：中断只发生在目标改变时
    if (next == domains_.presentation.state_) {
        return;
    }
    // 信号交接形变收敛前的新状态请求只排队，不在同一帧叠加第二次形变
    if (AnimationsEnabled() && domains_.signal.morph_from_signal_ && domains_.presentation.morphing_ && next != domains_.presentation.state_) {
        if (next == IslandState::Expanded) {
            domains_.signal.pending_slot_.Clear();
            domains_.signal.signal_has_pending_ = false;
        }
        domains_.signal.pending_state_after_handoff_ = next;
        domains_.signal.has_pending_state_after_handoff_ = true;
        return;
    }
    peers_.signal_presenter->CancelActiveSignal(next == IslandState::Expanded);
    peers_.input->CancelPress();
    peers_.input->CancelSeek();
    domains_.content.scroll_velocity_ = 0.0f;
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    if (animate) {
        domains_.presentation.metrics_from_ = domains_.presentation.metrics_;
        domains_.presentation.from_state_ = domains_.presentation.morphing_ ? (domains_.presentation.morph_t_ < 0.5f ? domains_.presentation.from_state_ : domains_.presentation.to_state_) : domains_.presentation.state_;
        domains_.presentation.to_state_ = next;
        domains_.presentation.state_ = next;
        domains_.presentation.morph_t_ = 0.0f;
        domains_.presentation.morph_started_ = now;
        switch (next) {
            case IslandState::Expanded:
                domains_.presentation.morph_duration_ = island_timing::kExpandSeconds;
                break;
            case IslandState::Peek:
                domains_.presentation.morph_duration_ = island_timing::kPeekSeconds;
                break;
            case IslandState::Compact:
                domains_.presentation.morph_duration_ = domains_.presentation.from_state_ == IslandState::Expanded
                                      ? island_timing::kCollapseSeconds
                                      : island_timing::kCompactSeconds;
                break;
        }
        domains_.presentation.morphing_ = true;
    } else {
        // 减少动效：直接切换到目标几何，只保留内容本身的可用性
        domains_.signal.morph_from_signal_ = false;
        domains_.signal.signal_snapshot_ = {};
        domains_.signal.has_pending_state_after_handoff_ = false;
        domains_.signal.pending_state_after_handoff_ = IslandState::Compact;
        domains_.presentation.from_state_ = next;
        domains_.presentation.to_state_ = next;
        domains_.presentation.state_ = next;
        domains_.presentation.metrics_ = MetricsFor(next);
        domains_.presentation.metrics_from_ = domains_.presentation.metrics_;
        domains_.presentation.morph_t_ = 1.0f;
        domains_.presentation.morphing_ = false;
        peers_.geometry->ApplyGeometry();
    }
    // 胶囊与速览期开启低频指针巡检：不依赖可能被形变或呈现切换吃掉的一次性进入/离开消息
    if (next == IslandState::Compact || next == IslandState::Peek) {
        peers_.input->StartHoverAudit();
    } else {
        peers_.input->StopHoverAudit();
    }
    domains_.gesture.hover_id_ = -1;
    domains_.gesture.hover_row_ = -1;
    domains_.gesture.keyboard_index_ = -1;
    domains_.gesture.hover_.Set(-1);
    KillTimer(host_.window_handle(), island_timers::kHoverEnter);
    KillTimer(host_.window_handle(), island_timers::kHoverLeave);
    domains_.gesture.hover_enter_armed_ = false;
    domains_.gesture.hover_leave_armed_ = false;
    domains_.gesture.hover_intent_valid_ = false;
    domains_.gesture.hover_inside_since_ =
        (next == IslandState::Compact && domains_.gesture.cursor_inside_) ? AnimationClockSeconds() : 0.0;
    domains_.content.tab_transition_active_ = false;
    if (next == IslandState::Expanded) {
        // 展开的面板绝不自动隐藏：立即把壳体带回完整位置并重置闲置起点
        peers_.state_machine->SetDockHidden(0.0f);
        domains_.presentation.idle_from_ = AnimationClockSeconds();
        peers_.click_away->ArmClickAway();
        if (domains_.content.tab_ == IslandTab::Clipboard) {
            services_.clipboard.RequestThumbnails();
        } else if (domains_.content.tab_ == IslandTab::Screenshots) {
            services_.screenshots.RequestThumbnails();
        } else if (domains_.content.tab_ == IslandTab::Files) {
            peers_.content_controller->RequestFileIcons();
            peers_.content_controller->PollFileStatus();
        }
    } else {
        peers_.click_away->DisarmClickAway();
        peers_.menu_controller->CloseContextMenu();
        KillTimer(host_.window_handle(), island_timers::kFilePoll);
        peers_.feedback->ClearToast();
    }
    peers_.state_machine->UpdateTimelineTimer();
    domains_.presentation.idle_from_ = now;
    if (animate) {
        host_.RequestFrames();
    }
    host_.Invalidate();
    if (domains_.presentation.state_ == IslandState::Compact && !domains_.presentation.morphing_ &&
        host_.interactive() && !domains_.presentation.entrance_.active()) {
        peers_.signal_presenter->PumpSignal(now);
    }
}

void IslandStateMachine::Dismiss() {
    // 退出、抑制与拖出模态期间不响应关闭意图：面板已不在用户可操作范围内
    if (domains_.presentation.quitting_ || domains_.presentation.immersive_suppressed_ ||
        domains_.drop.drag_out_active_ || domains_.presentation.state_ != IslandState::Expanded) {
        return;
    }
    // 光标仍在面板上时关闭，悬停不应立刻把胶囊重新抬成速览；
    // 必须离开后再进入才恢复悬停展开
    domains_.gesture.peek_suppressed_ = domains_.gesture.cursor_inside_;
    peers_.state_machine->SetState(IslandState::Compact);
}

void IslandStateMachine::UpdateTimelineTimer() {
    if (!peers_.state_machine->IsSurfaceActive() || peers_.signal_presenter->SignalCoversResidentContent()) {
        KillTimer(host_.window_handle(), island_timers::kTimeline);
        return;
    }
    const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
    // 播放态取展示值：点击后立即按新状态启停进度推进，不等快照回读
    const bool playing = snapshot != nullptr && snapshot->available && peers_.content_controller->DisplayPlaying() &&
                         snapshot->duration_seconds > 0.0 && !domains_.presentation.morphing_;
    if (!playing) {
        KillTimer(host_.window_handle(), island_timers::kTimeline);
        return;
    }
    // 展开的媒体页需要连续进度；速览态进度条按低频推进；
    // 常驻胶囊不显示进度，滚动由合成器驱动，不保留周期重绘唤醒
    if (domains_.presentation.state_ == IslandState::Expanded) {
        if (domains_.content.tab_ == IslandTab::Media) {
            SetTimer(host_.window_handle(), island_timers::kTimeline, 50, nullptr);
        } else {
            KillTimer(host_.window_handle(), island_timers::kTimeline);
        }
        return;
    }
    if (domains_.presentation.state_ == IslandState::Peek) {
        SetTimer(host_.window_handle(), island_timers::kTimeline, 250, nullptr);
    } else {
        KillTimer(host_.window_handle(), island_timers::kTimeline);
    }
}

void IslandStateMachine::RaiseAboveAll() {
    if (host_.window_handle() == nullptr) {
        return;
    }
    // 顶级置顶窗口之间仍有前后次序：每次展示或展开都重新置顶一次，
    // 保证整个玻璃面板（而不只是内容）压在其他任意窗口之上。
    SetWindowPos(host_.window_handle(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool IslandStateMachine::CanAutoHide() const {
    // 任何交互、形变、拖放、反馈都视为活跃：自动隐藏只在完全静止的常驻态发生；
    // 入场与退场期间同样禁用，避免入场未完成就被收起
    return domains_.presentation.visible_ && AnimationsEnabled() && host_.interactive() &&
           !domains_.presentation.entrance_.active() && domains_.presentation.state_ == IslandState::Compact && !domains_.presentation.morphing_ &&
           domains_.signal.signal_phase_ == SignalPhase::Idle && !domains_.signal.signal_has_pending_ &&
           !domains_.gesture.cursor_inside_ && !domains_.gesture.pressed_ && !domains_.gesture.dragging_scroll_ && !domains_.gesture.seeking_ &&
           !domains_.drop.drop_active_ && domains_.feedback.toast_until_ <= 0.0;
}

void IslandStateMachine::TickIdleWatch() {
    if (!domains_.presentation.visible_ || !host_.interactive()) {
        return;
    }
    const double now = AnimationClockSeconds();
    // 播放态与进度、播放键、徽记律动同源：点击瞬间的乐观态同样视为正在播放
    const bool playing = peers_.content_controller->MediaPresent() && peers_.content_controller->DisplayPlaying();
    const IdleHideDecision decision = EvaluateIdleHide(
        playing, peers_.state_machine->CanAutoHide(), domains_.presentation.dock_hidden_target_ > 0.5f, now - domains_.presentation.idle_from_);
    if (decision.reset_idle) {
        domains_.presentation.idle_from_ = now;
    }
    if (decision.hide) {
        peers_.state_machine->SetDockHidden(1.0f);
    }
    // 播放中壳体却停在边缘条（此前闲置或提示回隐造成）：常驻信息必须回到完整胶囊
    if (playing && domains_.presentation.dock_hidden_target_ > 0.5f) {
        peers_.state_machine->RevealFromTop();
    }
}

void IslandStateMachine::OnSystemResume() {
    const double now = AnimationClockSeconds();
    domains_.presentation.SettleAfterResume(now);
    // 条带相位在睡眠期间不推进：冻结在当前可见值，恢复后从同一位置继续；
    // 下次经由 RegisterFrameRequest 正常接续，不在唤醒帧直接重栅格化
    peers_.marquee->FreezePhase(now);
    if (peers_.state_machine->IsSurfaceActive()) {
        peers_.geometry->ApplyGeometry();
    }
    host_.Invalidate();
}

void IslandStateMachine::SetDockHidden(float target, float duration, bool force_restart) {
    if (!peers_.state_machine->IsSurfaceActive()) {
        return;
    }
    if (!force_restart && domains_.presentation.dock_hidden_target_ == target) {
        return;
    }
    domains_.presentation.dock_hidden_target_ = target;
    domains_.presentation.dock_anim_from_ = domains_.presentation.dock_hidden_;
    domains_.presentation.dock_anim_started_ = AnimationClockSeconds();
    // 恢复比收起略快一点：唤出要跟手，收起要从容
    domains_.presentation.dock_anim_duration_ =
        duration > 0.0f ? duration : (target >= 1.0f ? 0.46f : 0.40f);
    host_.RequestFrames();
}

void IslandStateMachine::RevealFromTop() {
    if (!peers_.state_machine->IsSurfaceActive()) {
        return;
    }
    if (domains_.presentation.dock_hidden_target_ > 0.0f) {
        domains_.presentation.idle_from_ = AnimationClockSeconds();
        // 唤出时重新置顶：用户此刻正在与壳体交互，面板必须完整可见
        peers_.state_machine->RaiseAboveAll();
        peers_.state_machine->SetDockHidden(0.0f);
    }
}

bool IslandStateMachine::IsSurfaceActive() const {
    return domains_.presentation.visible_ && !domains_.presentation.immersive_suppressed_ && !domains_.drop.drag_out_active_;
}

void IslandStateMachine::SetImmersiveSuppressed(bool suppressed) {
    if (domains_.drop.drag_out_active_) {
        // OLE 模态循环重入期间只记录目标状态，由收口统一结算。
        if (domains_.presentation.immersive_suppressed_ != suppressed) {
            domains_.presentation.immersive_suppressed_ = suppressed;
            if (suppressed) {
                domains_.presentation.deferred_.Push({DeferredCommand::Kind::ImmersionHide, 1.0f});
            } else {
                // 恢复边沿只在可见时登记继续可见并解除退出标志；
                // 已隐藏时不得清除 quitting_，否则关机流程中的迟到展示会被放行
                if (domains_.presentation.visible_) {
                    domains_.presentation.deferred_.Push({DeferredCommand::Kind::Restore, 1.0f});
                    domains_.presentation.quitting_ = false;
                }
            }
        }
        return;
    }
    if (domains_.presentation.immersive_suppressed_ == suppressed) {
        return;
    }
    domains_.presentation.immersive_suppressed_ = suppressed;
    domains_.presentation.deferred_.Clear();
    if (suppressed) {
        peers_.state_machine->SuspendForImmersive();
    }
}

void IslandStateMachine::RegisterDeferredRestore() {
    if (!domains_.drop.drag_out_active_) {
        return;
    }
    if (domains_.presentation.visible_) {
        domains_.presentation.deferred_.Push({DeferredCommand::Kind::Restore, 1.0f});
        domains_.presentation.quitting_ = false;
    }
}

void IslandStateMachine::SuspendForImmersive() {
    domains_.signal.suppressed_screenshot_slot_.Clear();
    peers_.signal_presenter->ClearSignal();
    // 结束形变，避免退场窗口内形变收尾重新布防钩子或定时器。
    domains_.presentation.morphing_ = false;
    domains_.presentation.to_state_ = IslandState::Compact;
    domains_.presentation.from_state_ = IslandState::Compact;
    peers_.input->ClearInteraction();
    domains_.gesture.hover_id_ = -1;
    domains_.gesture.hover_row_ = -1;
    domains_.gesture.hover_.Set(-1);
    domains_.gesture.hover_enter_armed_ = false;
    domains_.gesture.hover_leave_armed_ = false;
    domains_.gesture.hover_intent_valid_ = false;
    domains_.gesture.hover_inside_since_ = 0.0;
    domains_.gesture.pressed_ = false;
    domains_.gesture.pressed_hit_ = {};
    domains_.gesture.press_inside_ = false;
    domains_.gesture.pressed_file_.clear();
    domains_.gesture.seeking_ = false;
    domains_.gesture.dragging_scroll_ = false;
    domains_.content.scroll_velocity_ = 0.0f;
    peers_.menu_controller->CloseContextMenu();
    peers_.click_away->DisarmClickAway();
    peers_.feedback->ClearToast();
    domains_.gesture.resume_hover_guard_ = false;

    // 无副作用恢复拖入前页签，不调用会启动定时器与重绘的 HandleTab。
    if (domains_.drop.drag_tab_switched_) {
        domains_.drop.drag_tab_switched_ = false;
        if (domains_.content.tab_ == IslandTab::Files) {
            domains_.content.tab_ = domains_.drop.drag_previous_tab_;
        }
    }
    domains_.drop.drag_previous_tab_ = IslandTab::Media;
    domains_.drop.drop_active_ = false;
    domains_.drop.drop_acceptable_ = false;
    domains_.drop.drop_paths_.clear();

    // 显式杀死全部灵动岛定时器与基类设备重试，抑制期不残留任何周期回调。
    KillTimer(host_.window_handle(), island_timers::kHoverEnter);
    KillTimer(host_.window_handle(), island_timers::kHoverLeave);
    peers_.input->StopHoverAudit();
    KillTimer(host_.window_handle(), island_timers::kClickAway);
    KillTimer(host_.window_handle(), island_timers::kTimeline);
    KillTimer(host_.window_handle(), island_timers::kFeedback);
    KillTimer(host_.window_handle(), island_timers::kFilePoll);
    peers_.marquee->StopMarqueePoll();
    host_.CancelDeviceRetry();

    if (domains_.presentation.visible_) {
        peers_.state_machine->HideIsland(island_timers::kImmersiveExitTimeScale);
    } else {
        // 已隐藏或正在退场：不播放新动画，直接收敛并停帧。
        domains_.presentation.exit_slide_pending_ = false;
        domains_.presentation.entrance_.Stop();
        host_.HideNow();
    }
}

void IslandStateMachine::HardHide() {
    if (domains_.drop.drag_out_active_) {
        domains_.presentation.deferred_.Push({DeferredCommand::Kind::HardHide, 1.0f});
        return;
    }
    domains_.presentation.deferred_.Clear();
    peers_.signal_presenter->ClearSignal();
    domains_.presentation.visible_ = false;
    domains_.presentation.morphing_ = false;
    domains_.presentation.to_state_ = IslandState::Compact;
    peers_.input->ClearInteraction();
    peers_.menu_controller->CloseContextMenu();
    peers_.click_away->DisarmClickAway();
    peers_.input->StopHoverAudit();
    KillTimer(host_.window_handle(), island_timers::kHoverEnter);
    KillTimer(host_.window_handle(), island_timers::kHoverLeave);
    KillTimer(host_.window_handle(), island_timers::kTimeline);
    KillTimer(host_.window_handle(), island_timers::kFeedback);
    KillTimer(host_.window_handle(), island_timers::kFilePoll);
    peers_.marquee->StopMarqueePoll();
    host_.CancelDeviceRetry();
    domains_.presentation.exit_slide_pending_ = false;
    domains_.presentation.entrance_.Stop();
    peers_.feedback->ClearToast();
    host_.HideNow();
}

void IslandStateMachine::ApplyDeferredPresentation() {
    DeferredCommand command;
    // 优先级：硬隐藏 > 退出/普通隐藏 > 抑制隐藏 > 恢复继续可见。
    if (domains_.presentation.deferred_.Resolve(&command)) {
        switch (command.kind) {
            case DeferredCommand::Kind::HardHide:
            case DeferredCommand::Kind::QuitBegin:
                peers_.state_machine->HardHide();
                return;
            case DeferredCommand::Kind::ExitHide:
            case DeferredCommand::Kind::PlainHide:
                peers_.state_machine->HideIsland(command.time_scale > 0.05f ? command.time_scale : 1.0f);
                return;
            case DeferredCommand::Kind::ImmersionHide:
                peers_.state_machine->SuspendForImmersive();
                return;
            case DeferredCommand::Kind::Restore:
                return;
        }
    }
    if (domains_.presentation.immersive_suppressed_) {
        peers_.state_machine->SuspendForImmersive();
    }
}

void IslandStateMachine::OnTimelineTimer() {
    // 信号提示覆盖常驻内容时不重新布防/重绘，等相位结束再恢复
    if (!peers_.signal_presenter->SignalCoversResidentContent() && domains_.presentation.dock_hidden_ < 0.999f) {
        host_.Invalidate();
    }
}

}  // namespace gw
