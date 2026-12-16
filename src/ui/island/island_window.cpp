// 灵动岛生命周期与状态机职责：窗口创建、显示与隐藏、三态形变几何、帧循环与反馈状态。
// 输入判定在 island_window_input.cpp，动作语义在 island_window_actions.cpp，
// 数据收敛在 island_window_data.cpp，拖放在 island_window_drop.cpp。
#include "ui/island/island_window.h"

#include "platform/media_timeline.h"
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
// 顶部入场行程：岛屿高度加顶距，确保起点完全在屏幕之外
constexpr float kIslandEnterOffsetDip = 60.0f;
constexpr float kIslandEnterShellSeconds = 0.45f;
constexpr float kIslandExitShellSeconds = 0.32f;

}  // namespace

EntranceSpec IslandWindow::IslandEntranceSpec() {
    EntranceSpec spec;
    spec.shell_ms = kIslandEnterShellSeconds * 1000.0f;
    spec.content_delay_ms = 80.0f;
    spec.content_ms = 220.0f;
    spec.content_exit_ms = 160.0f;
    spec.item_stagger_ms = 0.0f;
    spec.item_stagger_max = 0;
    spec.shell_delay_ms = 55.0f;
    return spec;
}

IslandWindow::IslandWindow(Graphics& graphics,
                           MediaSession& media,
                           ClipboardHistory& clipboard,
                           ScreenshotStore& screenshots,
                           StagingStore& staging,
                           IconCache& icons,
                           ShellEnvironmentCache& environment,
                           FileStatusCache& file_status)
    : CompositedWindow(graphics, kIslandClass),
      media_(media),
      clipboard_(clipboard),
      screenshots_(screenshots),
      staging_(staging),
      icons_(icons),
      environment_(environment),
      file_status_(file_status),
      media_snapshot_(media.Current()) {
    SetThemeTokens(ResolveTheme(ThemeKind::Glass, Tone::Dark,
                                SurfaceRole::IslandCapsule, SceneSample{}, Tone::Dark),
                   false);
    island_ = MakeIslandPaletteView(theme_tokens());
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
    // 与任务栏同款的透明玻璃：不挂载背板模糊，桌面与动态壁纸由合成器
    // 逐像素实时透出，玻璃只由发丝边与顶部受光定义形状。
    SetGlassFrameInset(metric::kWindowPad, metrics_.radius);
    ApplyGeometry();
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
    RaiseAboveAll();
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 退场途中重新展示：从当前进度反向接续
    if (entrance_.active() && entrance_.direction() == EntranceDirection::Exit) {
        entrance_.Reverse(now, 0);
    } else {
        entrance_.Start(EntranceDirection::Enter, now, animate);
    }
    exit_slide_pending_ = false;
    if (animate) {
        // 自屏幕顶部上方滑入：隐藏位置为负偏移，与底部任务栏的入场方向相反
        const float scale = static_cast<float>(dpi()) / 96.0f;
        SlideIn(-static_cast<int>(std::lround(kIslandEnterOffsetDip * scale)),
                kIslandEnterShellSeconds);
        MarkShown();
    } else {
        // 禁用动画时直接收敛，不留下反向接续的中间透明度
        entrance_.Stop();
        Show(SW_SHOWNOACTIVATE);
    }
    UpdateTimelineTimer();
    idle_from_ = AnimationClockSeconds();
    // 长曲目轮播与徽记形态都由帧循环推进：展示即启动，无敌帧时自然收敛
    StartFrames();
}

void IslandWindow::HideIsland(float time_scale) {
    if (!visible_) {
        return;
    }
    visible_ = false;
    logo_motion_.Reset();
    ClearInteraction();
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    StopHoverAudit();
    KillTimer(hwnd(), kOutsideTimer);
    KillTimer(hwnd(), kTimelineTimer);
    KillTimer(hwnd(), kFeedbackTimer);
    outside_watch_ = false;
    const bool animate = AnimationsEnabled() && hwnd() != nullptr && IsWindowVisible(hwnd());
    const double now = AnimationClockSeconds();
    // 入场途中隐藏：从当前进度反向接续，内容亮度不回到完整值
    if (entrance_.active() && entrance_.direction() == EntranceDirection::Enter) {
        entrance_.Reverse(now, 0);
    } else {
        entrance_.Start(EntranceDirection::Exit, now, animate, time_scale);
    }
    exit_slide_scale_ = time_scale > 0.05f ? time_scale : 1.0f;
    exit_slide_pending_ = animate;
    if (!animate) {
        Hide();
        ResetToCompact();
        ApplyGeometry();
        return;
    }
    // 内容先淡出，壳体在延迟之后向上收回；帧循环先行启动
    StartFrames();
}

void IslandWindow::Expand() {
    if (!visible_) {
        ShowIsland();
    }
    // 面板打开即整体置顶：玻璃表面与内容同属一个窗口，必须一起压在其他窗口之上
    RaiseAboveAll();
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
    StopHoverAudit();
    hover_intent_valid_ = false;
    hover_inside_since_ = 0.0;
    metrics_ = MetricsFor(IslandState::Compact);
    metrics_from_ = metrics_;
    for (int i = 0; i < kIslandTabCount; ++i) {
        scroll_[i] = 0.0f;
        scroll_target_[i] = 0.0f;
    }
    scroll_velocity_ = 0.0f;
    tab_transition_active_ = false;
    shot_open_id_ = 0;
    shot_opened_at_ = 0.0;
    if (shot_preview_identity_ != 0) {
        ForgetImage(shot_preview_identity_);
        shot_preview_identity_ = 0;
    }
    screenshots_.ReleasePreviews();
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
    copied_id_ = 0;
    copied_until_ = 0.0;
    copied_shot_id_ = 0;
    copied_shot_until_ = 0.0;
    confirm_remove_id_ = 0;
    confirm_remove_until_ = 0.0;
    confirm_shot_id_ = 0;
    confirm_shot_until_ = 0.0;
    peek_suppressed_ = false;
    cursor_inside_ = false;
    marquee_title_.clear();
    marquee_text_width_ = 0.0f;
    marquee_started_ = 0.0;
    marquee_last_ = 0.0;
    marquee_overflow_ = false;
    dock_hidden_ = 0.0f;
    dock_hidden_target_ = 0.0f;
    drag_tab_switched_ = false;
    drag_previous_tab_ = IslandTab::Media;
    top_hot_zone_ = false;
    KillTimer(hwnd(), kFilePollTimer);
    ClearToast();
    ApplyRoleTokens(false);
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
    const int base_y = bounds.top + top_inset +
                       static_cast<int>(std::lround(metric::kIslandTop * scale));
    // 自动隐藏：按同一进度把窗口上移，最终只把顶端一条玻璃边缘留在屏幕内
    const int strip_px =
        std::max(1, static_cast<int>(std::lround(island_timing::kDockStripDip * scale)));
    const int hidden_shift = static_cast<int>(std::lround(
        dock_hidden_ * static_cast<float>(base_y - bounds.top + height_px - strip_px)));
    const int y = base_y - hidden_shift;
    SetGlassFrameInset(metric::kWindowPad, metrics_.radius, x, y, width_px, height_px);
}

void IslandWindow::SetState(IslandState next) {
    // 形变目标已经等于 next 时不重启动画：中断只发生在目标改变时
    if (next == state_) {
        return;
    }
    CancelPress();
    CancelSeek();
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
    // 胶囊与速览期开启低频指针巡检：不依赖可能被形变或呈现切换吃掉的一次性进入/离开消息
    if (next == IslandState::Compact || next == IslandState::Peek) {
        StartHoverAudit();
    } else {
        StopHoverAudit();
    }
    // 胶囊与面板的内容密度不同，令牌随形态一起切换；基类负责颜色过渡。
    ApplyRoleTokens(animate);
    hover_id_ = -1;
    hover_row_ = -1;
    hover_.Set(-1);
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    hover_enter_armed_ = false;
    hover_leave_armed_ = false;
    hover_intent_valid_ = false;
    hover_inside_since_ =
        (next == IslandState::Compact && cursor_inside_) ? AnimationClockSeconds() : 0.0;
    tab_transition_active_ = false;
    if (next == IslandState::Expanded) {
        // 展开的面板绝不自动隐藏：立即把壳体带回完整位置并重置闲置起点
        SetDockHidden(0.0f);
        idle_from_ = AnimationClockSeconds();
        UpdateOutsideWatch(true);
        if (tab_ == IslandTab::Clipboard) {
            clipboard_.RequestThumbnails();
        } else if (tab_ == IslandTab::Screenshots) {
            screenshots_.RequestThumbnails();
        } else if (tab_ == IslandTab::Files) {
            RequestFileIcons();
            PollFileStatus();
        }
    } else {
        UpdateOutsideWatch(false);
        selected_file_.clear();
        CloseScreenshotPreview();
        KillTimer(hwnd(), kFilePollTimer);
        ClearToast();
    }
    UpdateTimelineTimer();
    idle_from_ = AnimationClockSeconds();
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
    // 播放态取展示值：点击后立即按新状态启停进度推进，不等快照回读
    const bool playing = snapshot != nullptr && snapshot->available && DisplayPlaying() &&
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

bool IslandWindow::MediaPresent() const {
    const MediaSnapshot* snapshot = MediaNow();
    return snapshot != nullptr && snapshot->available;
}

bool IslandWindow::DisplayPlaying() const {
    if (optimistic_active_ && AnimationClockSeconds() < optimistic_until_) {
        return optimistic_playing_;
    }
    const MediaSnapshot* snapshot = MediaNow();
    return snapshot != nullptr && snapshot->available && snapshot->playing;
}

void IslandWindow::RaiseAboveAll() {
    if (hwnd() == nullptr) {
        return;
    }
    // 顶级置顶窗口之间仍有前后次序：每次展示或展开都重新置顶一次，
    // 保证整个玻璃面板（而不只是内容）压在其他任意窗口之上。
    SetWindowPos(hwnd(), HWND_TOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool IslandWindow::CanAutoHide() const {
    // 任何交互、形变、拖放、反馈都视为活跃：自动隐藏只在完全静止的常驻态发生；
    // 入场与退场期间同样禁用，避免入场未完成就被收起
    return visible_ && AnimationsEnabled() && presence() == Presence::Shown &&
           !entrance_.active() && state_ == IslandState::Compact && !morphing_ &&
           !cursor_inside_ && !pressed_ && !dragging_scroll_ && !seeking_ &&
           !drop_active_ && toast_until_ <= 0.0;
}

void IslandWindow::TickIdleWatch() {
    if (!visible_ || presence() != Presence::Shown) {
        return;
    }
    const double now = AnimationClockSeconds();
    // 正在被使用或不在常驻态：闲置起点持续后移，离开即从最后一刻起算
    if (!CanAutoHide()) {
        idle_from_ = now;
        return;
    }
    if (dock_hidden_target_ > 0.5f) {
        return;
    }
    const double limit = (MediaPresent() && DisplayPlaying())
                             ? static_cast<double>(island_timing::kAutoHideMediaMs) / 1000.0
                             : static_cast<double>(island_timing::kAutoHideMs) / 1000.0;
    if (now - idle_from_ >= limit) {
        SetDockHidden(1.0f);
    }
}

void IslandWindow::SetDockHidden(float target) {
    if (dock_hidden_target_ == target) {
        return;
    }
    dock_hidden_target_ = target;
    dock_anim_from_ = dock_hidden_;
    dock_anim_started_ = AnimationClockSeconds();
    // 恢复比收起略快一点：唤出要跟手，收起要从容
    dock_anim_duration_ = target >= 1.0f ? 0.46f : 0.40f;
    StartFrames();
}

void IslandWindow::RevealFromTop() {
    if (dock_hidden_target_ > 0.0f) {
        idle_from_ = AnimationClockSeconds();
        // 唤出时重新置顶：用户此刻正在与壳体交互，面板必须完整可见
        RaiseAboveAll();
        SetDockHidden(0.0f);
    }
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
    // 投影规则集中在一个纯函数里：界面与单测使用同一套外推与夹取语义
    return ProjectMediaPosition(*snapshot, DisplayPlaying(), GetTickCount64());
}

IslandLayout IslandWindow::CurrentLayout() const {
    return ComputeLayout(state_, tab_, metrics_.width, metrics_.height,
                         static_cast<int>(clipboard_.entries().size()),
                         static_cast<int>(staging_.items().size()),
                         static_cast<int>(screenshots_.entries().size()));
}

int IslandWindow::ItemCountFor(IslandTab tab) const {
    switch (tab) {
        case IslandTab::Clipboard:
            return static_cast<int>(clipboard_.entries().size());
        case IslandTab::Screenshots:
            return static_cast<int>(screenshots_.entries().size());
        case IslandTab::Files:
            return static_cast<int>(staging_.items().size());
        case IslandTab::Media:
            break;
    }
    return 0;
}

float* IslandWindow::ScrollValue(IslandTab tab) {
    return &scroll_[static_cast<int>(tab)];
}

float* IslandWindow::ScrollTarget(IslandTab tab) {
    return &scroll_target_[static_cast<int>(tab)];
}

float IslandWindow::MaxScrollFor(IslandTab tab) const {
    const IslandMetrics expanded = MetricsFor(IslandState::Expanded);
    const IslandLayout layout = ComputeLayout(
        IslandState::Expanded, tab, expanded.width, expanded.height,
        static_cast<int>(clipboard_.entries().size()),
        static_cast<int>(staging_.items().size()),
        static_cast<int>(screenshots_.entries().size()));
    return MaxScrollOffset(ItemCountFor(tab), layout.row_height, kRowGap,
                           layout.list.height());
}

void IslandWindow::ClampScrolls() {
    for (int i = 0; i < kIslandTabCount; ++i) {
        const IslandTab tab = static_cast<IslandTab>(i);
        const float max_scroll = MaxScrollFor(tab);
        scroll_[i] = std::clamp(scroll_[i], 0.0f, max_scroll);
        scroll_target_[i] = std::clamp(scroll_target_[i], 0.0f, max_scroll);
    }
}

void IslandWindow::StartFeedbackTimer(UINT milliseconds) {
    SetTimer(hwnd(), kFeedbackTimer, milliseconds, nullptr);
}

void IslandWindow::ArmFeedbackTimer() {
    const double now = AnimationClockSeconds();
    double next = 0.0;
    const auto track = [&next](double deadline) {
        if (deadline <= 0.0) {
            return;
        }
        next = next > 0.0 ? std::min(next, deadline) : deadline;
    };
    if (copied_id_ != 0) {
        track(copied_until_);
    }
    if (pending_seek_seconds_ >= 0.0) {
        track(pending_seek_until_);
    }
    if (optimistic_active_) {
        track(optimistic_until_);
    }
    if (confirm_remove_id_ != 0) {
        track(confirm_remove_until_);
    }
    if (copied_shot_id_ != 0) {
        track(copied_shot_until_);
    }
    if (confirm_shot_id_ != 0) {
        track(confirm_shot_until_);
    }
    if (next > now) {
        SetTimer(hwnd(), kFeedbackTimer,
                 static_cast<UINT>(std::max(20.0, (next - now) * 1000.0)), nullptr);
    } else {
        KillTimer(hwnd(), kFeedbackTimer);
    }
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
    // 提示结束即恢复闲置计时：反馈期间不自动隐藏，结束后从此刻重新起算
    idle_from_ = AnimationClockSeconds();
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
    tab_ = tab;
    CloseScreenshotPreview();
    tab_transition_started_ = AnimationClockSeconds();
    tab_transition_active_ = AnimationsEnabled();
    scroll_velocity_ = 0.0f;
    hover_row_ = -1;
    hover_id_ = -1;
    hover_.Set(-1);
    // 切页即撤销两套列表尚未确认的删除意图
    confirm_remove_id_ = 0;
    confirm_remove_until_ = 0.0;
    confirm_shot_id_ = 0;
    confirm_shot_until_ = 0.0;
    if (tab == IslandTab::Clipboard) {
        clipboard_.RequestThumbnails();
        KillTimer(hwnd(), kFilePollTimer);
    } else if (tab == IslandTab::Screenshots) {
        screenshots_.RequestThumbnails();
        KillTimer(hwnd(), kFilePollTimer);
    } else if (tab == IslandTab::Files) {
        RequestFileIcons();
        PollFileStatus();
    } else {
        // 离开暂存页即停表，不在不可见页上做任何周期探测
        KillTimer(hwnd(), kFilePollTimer);
    }
    UpdateTimelineTimer();
    Refresh();
    StartFrames();
    // 切页后指针可能已经停在新页的行上，立即建立悬停与操作可见性
    if (cursor_inside_) {
        UpdateCursorHover(cursor_x_, cursor_y_);
    }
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
    // 交互结束即撤销尚未确认的移除意图，任何隐藏或失焦都不会遗留布防状态
    confirm_remove_id_ = 0;
    confirm_remove_until_ = 0.0;
    confirm_shot_id_ = 0;
    confirm_shot_until_ = 0.0;
    KillTimer(hwnd(), kHoverEnterTimer);
    KillTimer(hwnd(), kHoverLeaveTimer);
    if (captured) {
        ReleaseCapture();
    }
}

bool IslandWindow::OnFrame(float delta_seconds) {
    bool busy = false;
    // 入场/退场时间线：内容先隐，壳体在延迟之后向上收回；与底部任务栏镜像
    if (exit_slide_pending_) {
        const EntrancePhases phases = entrance_.Sample(AnimationClockSeconds());
        if (phases.shell < 0.999f) {
            SlideOut(kIslandExitShellSeconds * exit_slide_scale_);
            exit_slide_pending_ = false;
        }
    }
    if (entrance_.active()) {
        const EntrancePhases phases = entrance_.Sample(AnimationClockSeconds());
        if (phases.finished) {
            entrance_.Stop();
        }
        busy = true;
    }
    if (morphing_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - morph_started_), morph_duration_);
        morph_t_ = motion::SmoothStepUnit(unit);
        const IslandMetrics target = MetricsFor(to_state_);
        metrics_ = InterpolateMetrics(metrics_from_, target, morph_t_);
        ApplyGeometry();
        busy = (unit < 1.0f) || busy;
        if (unit >= 1.0f) {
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
            // 形变结束按目标几何重绘一次：轮播需求也在此次绘制里重新裁决
            Refresh();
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
        if (!dragging_scroll_ && !seeking_ &&
            !(tab_ == IslandTab::Screenshots && shot_open_id_ != 0)) {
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

    // 自动隐藏位移：显式缓动 + 固定时长，收起与恢复都平滑起步、缓缓落位
    if (dock_hidden_ != dock_hidden_target_) {
        const float unit = motion::SmoothStepUnit(motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - dock_anim_started_),
            dock_anim_duration_));
        dock_hidden_ = dock_anim_from_ + (dock_hidden_target_ - dock_anim_from_) * unit;
        if (unit >= 1.0f || std::abs(dock_hidden_ - dock_hidden_target_) < 0.002f) {
            dock_hidden_ = dock_hidden_target_;
        }
        ApplyGeometry();
        busy = true;
    }

    if (toast_until_ > 0.0) {
        if (AnimationClockSeconds() >= toast_until_) {
            ClearToast();
            Refresh();
        } else {
            busy = true;
        }
    }

    // 长曲目轮播：帧循环保持运行，按 90fps 步进重绘，
    // 按合成器节拍逐帧推进，滚动条带连续无跳格
    bool frame_hold = false;
    bool painted = false;
    if (marquee_overflow_ && AnimationsEnabled() && dock_hidden_ < 0.5f) {
        frame_hold = true;
        const double now = AnimationClockSeconds();
        if (now - marquee_last_ >= 1.0 / 90.0) {
            marquee_last_ = now;
            Refresh();
            painted = true;
        }
    }

    if (busy && !painted) {
        Refresh();
    }
    return busy || frame_hold;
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

}  // namespace gw
