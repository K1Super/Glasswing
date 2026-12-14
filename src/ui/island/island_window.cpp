// 灵动岛生命周期与状态机职责：窗口创建、显示与隐藏、三态形变几何、帧循环与反馈状态。
// 输入判定在 island_window_input.cpp，动作语义在 island_window_actions.cpp，
// 数据收敛在 island_window_data.cpp，拖放在 island_window_drop.cpp。
#include "ui/island/island_window.h"

#include "platform/shell_environment.h"
#include "ui/core/frame_clock.h"
#include "ui/core/motion.h"

#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

constexpr float kRowGap = 4.0f;

}  // namespace

IslandWindow::IslandWindow(Graphics& graphics,
                           MediaSession& media,
                           ClipboardHistory& clipboard,
                           StagingStore& staging,
                           IconCache& icons,
                           ShellEnvironmentCache& environment,
                           FileStatusCache& file_status,
                           Theme theme)
    : CompositedWindow(graphics, kIslandClass),
      media_(media),
      clipboard_(clipboard),
      staging_(staging),
      icons_(icons),
      environment_(environment),
      file_status_(file_status),
      media_snapshot_(media.Current()),
      theme_(theme),
      island_(MakeIslandPalette(theme)) {
    metrics_ = MetricsFor(IslandState::Compact);
    metrics_from_ = metrics_;
}

IslandWindow::~IslandWindow() {
    ReleaseDropTarget();
}

bool IslandWindow::CreateInstance() {
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) {
        return false;
    }
    SetGlassFrameInset(metric::kWindowPad, metrics_.radius);
    ApplyGeometry();
    EnableGlassBackdrop();
    EnsureDropTarget();
    return true;
}

void IslandWindow::SetActions(IslandActions actions) {
    actions_ = std::move(actions);
}

void IslandWindow::ShowIsland() {
    ResetToCompact();
    visible_ = true;
    ApplyGeometry();
    if (AnimationsEnabled()) {
        const RECT rect = final_rect();
        const POINT anchor{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
        // 轻量淡入：灵动岛是常驻状态面，重展示不应以缩放抢走注意力
        RevealFadeIn(anchor, 0.18f);
    } else {
        Show(SW_SHOWNOACTIVATE);
    }
    UpdateTimelineTimer();
}

void IslandWindow::HideIsland() {
    if (!visible_) {
        return;
    }
    visible_ = false;
    logo_motion_.Reset();
    ClearInteraction();
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    KillTimer(hwnd(), kOutsideTimer);
    KillTimer(hwnd(), kTimelineTimer);
    KillTimer(hwnd(), kFeedbackTimer);
    outside_watch_ = false;
    if (AnimationsEnabled() && hwnd() != nullptr && IsWindowVisible(hwnd())) {
        RevealOut();
    } else {
        Hide();
        ResetToCompact();
        ApplyGeometry();
    }
}

void IslandWindow::Expand() {
    if (!visible_) {
        ShowIsland();
    }
    if (state_ != IslandState::Expanded) {
        SetState(IslandState::Expanded);
    }
}

void IslandWindow::ResetToCompact() {
    state_ = IslandState::Compact;
    from_state_ = IslandState::Compact;
    to_state_ = IslandState::Compact;
    morphing_ = false;
    morph_t_ = 1.0f;
    metrics_ = MetricsFor(IslandState::Compact);
    metrics_from_ = metrics_;
    clipboard_scroll_ = 0.0f;
    clipboard_target_ = 0.0f;
    files_scroll_ = 0.0f;
    files_target_ = 0.0f;
    scroll_velocity_ = 0.0f;
    tab_transition_active_ = false;
    hover_.Reset();
    hover_id_ = -1;
    hover_row_ = -1;
    pressed_ = false;
    pressed_hit_ = {};
    press_inside_ = false;
    dragging_scroll_ = false;
    seeking_ = false;
    pending_seek_seconds_ = -1.0;
    pending_seek_until_ = 0.0;
    selected_file_.clear();
    clipboard_clear_armed_ = false;
    files_clear_armed_ = false;
    copied_id_ = 0;
    peek_suppressed_ = false;
    cursor_inside_ = false;
    ClearToast();
}

void IslandWindow::ApplyGeometry() {
    // 只读外壳环境快照：缓存最多 5 秒刷新一次，动画帧内不再发起任何跨进程查询
    const ShellEnvironment& env = environment_.Get();
    const RECT bounds = env.monitor_bounds;
    int top_inset = 0;
    if (env.taskbar.enabled && env.taskbar.thickness > 0 && env.taskbar.edge == ABE_TOP) {
        top_inset = env.taskbar.thickness;
    }
    const unsigned monitor_dpi = env.dpi;
    SetMonitorDpi(monitor_dpi);
    const float scale = static_cast<float>(monitor_dpi) / 96.0f;
    const int width_px = std::max(1, static_cast<int>(std::lround(
                                        (metrics_.width + metric::kWindowPad * 2.0f) * scale)));
    const int height_px = std::max(1, static_cast<int>(std::lround(
                                         (metrics_.height + metric::kWindowPad * 2.0f) * scale)));
    const int x = bounds.left + (bounds.right - bounds.left - width_px) / 2;
    const int y = bounds.top + top_inset +
                  static_cast<int>(std::lround(metric::kIslandTop * scale));
    SetGlassFrameInset(metric::kWindowPad, metrics_.radius, x, y, width_px, height_px);
}

void IslandWindow::SetState(IslandState next) {
    // 形变目标已经等于 next 时不重启动画：中断只发生在目标改变时
    if (next == state_) {
        return;
    }
    CancelPress();
    CancelSeek();
    DisarmClear();
    scroll_velocity_ = 0.0f;
    const bool animate = AnimationsEnabled();
    if (animate) {
        metrics_from_ = metrics_;
        from_state_ = morphing_ ? (morph_t_ < 0.5f ? from_state_ : to_state_) : state_;
        to_state_ = next;
        state_ = next;
        morph_t_ = 0.0f;
        morph_started_ = AnimationClockSeconds();
        switch (next) {
            case IslandState::Expanded:
                morph_duration_ = island_timing::kExpandSeconds;
                break;
            case IslandState::Peek:
                morph_duration_ = island_timing::kPeekSeconds;
                break;
            case IslandState::Compact:
                morph_duration_ = from_state_ == IslandState::Expanded
                                      ? island_timing::kCollapseSeconds
                                      : island_timing::kCompactSeconds;
                break;
        }
        morphing_ = true;
    } else {
        // 减少动效：直接切换到目标几何，只保留内容本身的可用性
        from_state_ = next;
        to_state_ = next;
        state_ = next;
        metrics_ = MetricsFor(next);
        metrics_from_ = metrics_;
        morph_t_ = 1.0f;
        morphing_ = false;
        ApplyGeometry();
    }
    hover_id_ = -1;
    hover_row_ = -1;
    hover_.Set(-1);
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    hover_enter_armed_ = false;
    hover_leave_armed_ = false;
    tab_transition_active_ = false;
    if (next == IslandState::Expanded) {
        UpdateOutsideWatch(true);
        if (tab_ == IslandTab::Clipboard) {
            clipboard_.RequestThumbnails();
        } else if (tab_ == IslandTab::Files) {
            RequestFileIcons();
        }
    } else {
        UpdateOutsideWatch(false);
        selected_file_.clear();
        ClearToast();
    }
    UpdateTimelineTimer();
    if (animate) {
        StartFrames();
    }
    Refresh();
}

void IslandWindow::Dismiss() {
    if (state_ != IslandState::Expanded) {
        return;
    }
    // 光标仍在面板上时关闭，悬停不应立刻把胶囊重新抬成速览；
    // 必须离开后再进入才恢复悬停展开
    peek_suppressed_ = cursor_inside_;
    SetState(IslandState::Compact);
}

void IslandWindow::UpdateOutsideWatch(bool enabled) {
    if (enabled == outside_watch_) {
        return;
    }
    outside_watch_ = enabled;
    if (enabled) {
        outside_button_down_ = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        outside_press_outside_ = false;
        SetTimer(hwnd(), kOutsideTimer, 80, nullptr);
    } else {
        KillTimer(hwnd(), kOutsideTimer);
        outside_press_outside_ = false;
    }
}

void IslandWindow::UpdateTimelineTimer() {
    const MediaSnapshot* snapshot = MediaNow();
    const bool playing = snapshot != nullptr && snapshot->available && snapshot->playing &&
                         snapshot->duration_seconds > 0.0 && !morphing_;
    if (!playing) {
        KillTimer(hwnd(), kTimelineTimer);
        return;
    }
    // 展开的媒体页需要连续进度；胶囊与速览只需低频推进，
    // 避免一个常驻状态面在播放期间以 60fps 无意义重绘
    if (state_ == IslandState::Expanded) {
        if (tab_ == IslandTab::Media) {
            SetTimer(hwnd(), kTimelineTimer, 50, nullptr);
        } else {
            KillTimer(hwnd(), kTimelineTimer);
        }
        return;
    }
    SetTimer(hwnd(), kTimelineTimer, 250, nullptr);
}

const MediaSnapshot* IslandWindow::MediaNow() const {
    return media_snapshot_.snapshot.get();
}

double IslandWindow::DisplayDuration() const {
    const MediaSnapshot* snapshot = MediaNow();
    return snapshot != nullptr ? snapshot->duration_seconds : 0.0;
}

double IslandWindow::DisplayPosition() const {
    const MediaSnapshot* snapshot = MediaNow();
    if (snapshot == nullptr) {
        return 0.0;
    }
    const double duration = snapshot->duration_seconds;
    if (seeking_) {
        return seek_fraction_ * duration;
    }
    if (pending_seek_seconds_ >= 0.0 && AnimationClockSeconds() < pending_seek_until_) {
        return std::clamp(pending_seek_seconds_, 0.0, std::max(0.0, duration));
    }
    double position = snapshot->position_seconds;
    if (snapshot->playing) {
        const double elapsed = static_cast<double>(GetTickCount64() - snapshot->captured_ms) /
                               1000.0;
        position += elapsed * snapshot->playback_rate;
    }
    return std::clamp(position, 0.0, std::max(0.0, duration));
}

IslandLayout IslandWindow::CurrentLayout() const {
    return ComputeLayout(state_, tab_, metrics_.width, metrics_.height,
                         static_cast<int>(clipboard_.entries().size()),
                         static_cast<int>(staging_.items().size()));
}

float* IslandWindow::ScrollValue(IslandTab tab) {
    return tab == IslandTab::Files ? &files_scroll_ : &clipboard_scroll_;
}

float* IslandWindow::ScrollTarget(IslandTab tab) {
    return tab == IslandTab::Files ? &files_target_ : &clipboard_target_;
}

float IslandWindow::MaxScrollFor(IslandTab tab) const {
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    const IslandLayout layout = ComputeLayout(
        IslandState::Expanded, tab, expanded.width, expanded.height,
        static_cast<int>(clipboard_.entries().size()),
        static_cast<int>(staging_.items().size()));
    const int count = tab == IslandTab::Files
                          ? static_cast<int>(staging_.items().size())
                          : static_cast<int>(clipboard_.entries().size());
    return MaxScrollOffset(count, layout.row_height, kRowGap, layout.list.height());
}

void IslandWindow::ClampScrolls() {
    const float max_clipboard = MaxScrollFor(IslandTab::Clipboard);
    const float max_files = MaxScrollFor(IslandTab::Files);
    clipboard_scroll_ = std::clamp(clipboard_scroll_, 0.0f, max_clipboard);
    clipboard_target_ = std::clamp(clipboard_target_, 0.0f, max_clipboard);
    files_scroll_ = std::clamp(files_scroll_, 0.0f, max_files);
    files_target_ = std::clamp(files_target_, 0.0f, max_files);
}

void IslandWindow::StartFeedbackTimer(UINT milliseconds) {
    SetTimer(hwnd(), kFeedbackTimer, milliseconds, nullptr);
}

void IslandWindow::ShowToast(std::wstring text, bool success) {
    if (text.empty()) {
        return;
    }
    toast_text_ = std::move(text);
    toast_success_ = success;
    toast_started_ = AnimationClockSeconds();
    toast_until_ = toast_started_ + island_timing::kToastSeconds;
    StartFrames();
    Refresh();
}

void IslandWindow::ClearToast() {
    if (toast_text_.empty() && toast_until_ <= 0.0) {
        return;
    }
    toast_text_.clear();
    toast_started_ = 0.0;
    toast_until_ = 0.0;
}

float IslandWindow::ToastAlpha() const {
    if (toast_text_.empty() || toast_until_ <= 0.0) {
        return 0.0f;
    }
    if (!AnimationsEnabled()) {
        return 1.0f;
    }
    const double now = AnimationClockSeconds();
    const float fade_in = motion::EaseOutCubic(motion::ElapsedUnit(
        static_cast<float>(now - toast_started_), island_timing::kToastInSeconds));
    const float fade_out = 1.0f - motion::EaseInCubic(motion::ElapsedUnit(
                                       static_cast<float>(now - (toast_until_ -
                                                                 island_timing::kToastOutSeconds)),
                                       island_timing::kToastOutSeconds));
    return std::clamp(std::min(fade_in, fade_out), 0.0f, 1.0f);
}

void IslandWindow::HandleTab(IslandTab tab) {
    if (tab_ == tab) {
        return;
    }
    CancelPress();
    CancelSeek();
    DisarmClear();
    tab_ = tab;
    tab_transition_started_ = AnimationClockSeconds();
    tab_transition_active_ = AnimationsEnabled();
    scroll_velocity_ = 0.0f;
    hover_row_ = -1;
    hover_id_ = -1;
    hover_.Set(-1);
    if (tab == IslandTab::Clipboard) {
        clipboard_.RequestThumbnails();
    } else if (tab == IslandTab::Files) {
        RequestFileIcons();
    }
    UpdateTimelineTimer();
    Refresh();
    StartFrames();
    // 切页后指针可能已经停在新页的行上，立即建立悬停与操作可见性
    if (cursor_inside_) {
        UpdateCursorHover(cursor_x_, cursor_y_);
    }
}

void IslandWindow::DisarmClear() {
    if (!clipboard_clear_armed_ && !files_clear_armed_) {
        return;
    }
    clipboard_clear_armed_ = false;
    files_clear_armed_ = false;
    clear_armed_until_ = 0.0;
    Refresh();
}

void IslandWindow::ClearInteraction() {
    const bool captured = GetCapture() == hwnd();
    pressed_ = false;
    pressed_hit_ = {};
    press_inside_ = false;
    dragging_scroll_ = false;
    seeking_ = false;
    scroll_velocity_ = 0.0f;
    hover_enter_armed_ = false;
    hover_leave_armed_ = false;
    hover_id_ = -1;
    hover_row_ = -1;
    hover_.Set(-1);
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    if (captured) {
        ReleaseCapture();
    }
}

bool IslandWindow::OnFrame(float delta_seconds) {
    bool busy = false;
    if (morphing_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - morph_started_), morph_duration_);
        morph_t_ = motion::SmoothStepUnit(unit);
        const IslandMetrics target = MetricsFor(to_state_);
        metrics_ = InterpolateMetrics(metrics_from_, target, morph_t_);
        ApplyGeometry();
        busy = unit < 1.0f;
        if (!busy) {
            morphing_ = false;
            metrics_ = target;
            ApplyGeometry();
            if (state_ == IslandState::Expanded) {
                UpdateOutsideWatch(true);
            }
            if (state_ == IslandState::Compact && cursor_inside_ && !peek_suppressed_ &&
                HasPeekContent()) {
                hover_enter_armed_ = true;
                SetTimer(hwnd(), kHoverEnterTimer, island_timing::kPeekIntentMs, nullptr);
            } else if (state_ == IslandState::Peek && !cursor_inside_) {
                hover_leave_armed_ = true;
                SetTimer(hwnd(), kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
            }
            UpdateTimelineTimer();
            // 形变结束时指针可能正停在目标形态的控件上，立即重新解析一次悬停目标
            if (cursor_inside_) {
                UpdateCursorHover(cursor_x_, cursor_y_);
            }
            Refresh();
        }
    }

    if (hover_.Step(delta_seconds)) {
        busy = true;
    }

    // 徽记形态由独立状态机推进：胶囊/速览悬浮时展翅，按压收翅，播放时轻振。
    const float logo_before = logo_motion_.energy();
    const MediaSnapshot* snapshot = MediaNow();
    const bool media_playing =
        snapshot != nullptr && snapshot->available && snapshot->playing;
    const bool pill_state =
        state_ == IslandState::Compact || state_ == IslandState::Peek;
    const bool logo_moving = logo_motion_.Step(
        AnimationClockSeconds(), pill_state && cursor_inside_ && !morphing_,
        pressed_ && pill_state, media_playing);
    if (logo_moving || logo_motion_.energy() != logo_before) {
        busy = true;
    }

    if (tab_transition_active_) {
        const float elapsed =
            static_cast<float>(AnimationClockSeconds() - tab_transition_started_);
        if (elapsed >= island_timing::kTabTransitionSeconds) {
            tab_transition_active_ = false;
        } else {
            busy = true;
        }
    }

    if (state_ == IslandState::Expanded) {
        if (!dragging_scroll_ && !seeking_) {
            float* value = ScrollValue(tab_);
            float* target = ScrollTarget(tab_);
            const float max_scroll = MaxScrollFor(tab_);
            *target = std::clamp(*target, 0.0f, max_scroll);
            bool scrolled = false;
            if (!AnimationsEnabled()) {
                // 减少动效：滚动不做惯性或平滑追赶，直接吸附到目标
                scroll_velocity_ = 0.0f;
                if (std::abs(*value - *target) > 0.01f) {
                    *value = *target;
                    scrolled = true;
                    busy = true;
                }
            } else if (scroll_velocity_ != 0.0f) {
                // 惯性阶段目标跟随当前值，不能再用旧的松手位置把抛掷拉回去
                *value = std::clamp(*value + scroll_velocity_ * delta_seconds, 0.0f,
                                    max_scroll);
                scroll_velocity_ *= std::exp(-delta_seconds / 0.09f);
                if (std::abs(scroll_velocity_) < 30.0f || *value <= 0.0f ||
                    *value >= max_scroll) {
                    scroll_velocity_ = 0.0f;
                }
                *target = *value;
                scrolled = true;
                busy = true;
            } else {
                const float before = *value;
                const float next = motion::Approach(*value, *target, delta_seconds, 0.055f);
                *value = std::clamp(next, 0.0f, max_scroll);
                if (std::abs(*value - *target) < 0.2f) {
                    *value = *target;
                }
                if (std::abs(*value - before) > 0.01f) {
                    scrolled = true;
                    busy = true;
                }
            }
            if (scrolled && cursor_inside_) {
                UpdateCursorHover(cursor_x_, cursor_y_);
            }
        }
    }

    if (toast_until_ > 0.0) {
        if (AnimationClockSeconds() >= toast_until_) {
            ClearToast();
            Refresh();
        } else {
            busy = true;
        }
    }

    if (busy) {
        Refresh();
    }
    return busy;
}

void IslandWindow::OnDpiChanged(unsigned) {
    environment_.Invalidate();
    if (!morphing_) {
        ApplyGeometry();
    }
}

void IslandWindow::OnDisplayChange() {
    environment_.Invalidate();
    if (!morphing_) {
        ApplyGeometry();
    }
}

void IslandWindow::OnSettingChange() {
    environment_.Invalidate();
    if (!morphing_) {
        ApplyGeometry();
    }
}

void IslandWindow::OnRevealEnded() {
    if (!visible_) {
        CancelPress();
        CancelSeek();
        // 隐藏已完成，状态在不可见时静默收敛，下一次展示从干净胶囊开始
        ResetToCompact();
        ApplyGeometry();
    }
}

}  // namespace gw
