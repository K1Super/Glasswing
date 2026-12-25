// 灵动岛协调者：窗口生命周期、公开门面转发与帧/定时器编排。
// 状态机、几何、输入、绘制、轮播、信号、反馈、内容控制、拖放、点击空白与菜单
// 由友元协作者承接，全部数据成员仍由本类独占。
#include "ui/island/island_window.h"
#include "base/window_classes.h"

#include "base/log.h"
#include "base/win_util.h"
#include "platform/shell/shortcut.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"
#include "ui/island/island_presentation.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gw {

EntranceSpec IslandWindow::IslandEntranceSpec() {
    EntranceSpec spec;
    spec.shell_ms = island_timers::kIslandEnterShellSeconds * 1000.0f;
    spec.content_delay_ms = 80.0f;
    spec.content_ms = 220.0f;
    spec.content_exit_ms = 160.0f;
    spec.item_stagger_ms = 0.0f;
    spec.item_stagger_max = 0;
    spec.shell_delay_ms = 55.0f;
    spec.exit_shell_ms = island_timers::kIslandExitShellSeconds * 1000.0f;
    return spec;
}

bool IslandWindow::CreateInstance() {
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) {
        return false;
    }
    // 与任务栏同款的透明玻璃：不挂载背板模糊，桌面与动态壁纸由合成器
    // 逐像素实时透出，玻璃只由发丝边定义形状。
    SetGlassFrameInset(metric::kWindowPad, domains_.presentation.metrics_.radius);
    geometry_.ApplyGeometry();
    drop_controller_.EnsureDropTarget();
    return true;
}

void IslandWindow::SetActions(IslandActions actions) {
    actions_ = std::move(actions);
}

// IslandHost：协作者通过端口获取宿主能力，不再持有窗口指针或访问私有成员。
bool IslandWindow::interactive() const {
    // 可交互资格与真实窗口可见性同源：内部标志、呈现状态与系统可见性三者缺一不可
    return ResolveIslandInteractive(domains_.presentation.visible_, presented(),
                                    hwnd() != nullptr && IsWindowVisible(hwnd()) != FALSE);
}

PresenceState IslandWindow::presence_state() const { return presence_axes_state(); }

void IslandWindow::RequestFrames() { StartFrames(); }

void IslandWindow::StopFrames() { CompositedWindow::StopFrames(); }

void IslandWindow::Invalidate() { Refresh(); }

void IslandWindow::ApplyGeometry() { geometry_.ApplyGeometry(); }

void IslandWindow::ShowFromHost(const ShowRequest& request) {
    if (request.immediate) {
        Show(SW_SHOWNOACTIVATE);
        return;
    }
    if (const auto* reveal = std::get_if<RevealSpec>(&request.motion)) {
        Show(MakeRevealRequest(reveal->anchor, reveal->start_scale, true, reveal->duration_seconds));
        return;
    }
    if (const auto* slide = std::get_if<SlideSpec>(&request.motion)) {
        Show(MakeSlideRequest(slide->hide_offset_px, slide->duration_seconds));
    }
}

void IslandWindow::HideFromHost(const ExitSpec& exit) {
    if (exit.immediate) {
        Hide();
        return;
    }
    if (exit.motion_hint == MotionKind::Slide) {
        const float duration = exit.duration_seconds > 0.0f ? exit.duration_seconds
                                                           : motion::timing::kSlideOutSeconds;
        Exit(MakeExitRequest(MotionKind::Slide, duration * exit.duration_scale, exit.hide_offset_px));
        return;
    }
    Exit(MakeExitRequest(MotionKind::Reveal));
}

void IslandWindow::SlideInFromHost(int hide_offset_px, float duration_seconds) {
    Show(MakeSlideRequest(hide_offset_px, duration_seconds));
}

void IslandWindow::ShowNow() { Show(SW_SHOWNOACTIVATE); }

void IslandWindow::HideNow() { Hide(); }

void IslandWindow::ResetTransient(ResetKind kind) {
    domains_.presentation.Reset(kind);
    domains_.gesture.Reset(kind);
    domains_.signal.Reset(kind);
    domains_.feedback.Reset(kind);
    domains_.content.Reset(kind);
    domains_.drop.Reset(kind);
    const MediaSnapshot* snapshot = content_controller_.MediaNow();
    domains_.media.Reset(kind, snapshot != nullptr && snapshot->available,
                         snapshot != nullptr && snapshot->artwork);
}

void IslandWindow::SetDpiScale(float scale) {
    // 有效 DPI 只由呈现缩放换算一次；协作者不再直接写基类 DPI 字段
    SetMonitorDpi(static_cast<unsigned>(std::lround(scale * 96.0f)));
}

unsigned IslandWindow::effective_dpi() const { return CompositedWindow::dpi(); }

unsigned IslandWindow::monitor_dpi() const { return dpi_; }

void IslandWindow::SetMonitorDpi(unsigned dpi) { CompositedWindow::SetMonitorDpi(dpi); }

HWND IslandWindow::window_handle() const { return hwnd(); }

RECT IslandWindow::window_rect() const { return final_rect(); }

void IslandWindow::ApplyGlassFrame(float inset_dip, float radius_dip, int x, int y, int width,
                                   int height) {
    SetGlassFrameInset(inset_dip, radius_dip, x, y, width, height);
}

void IslandWindow::ApplyThemeTokens(const ThemeTokens& tokens, bool animate) {
    SetThemeTokens(tokens, animate);
}

void IslandWindow::ResetMouseTracking() { CompositedWindow::ResetMouseTracking(); }

void IslandWindow::CancelDeviceRetry() { CompositedWindow::CancelDeviceRetry(); }

std::uint64_t IslandWindow::graphics_generation() const { return graphics_.generation(); }

Graphics& IslandWindow::graphics() { return graphics_; }

CompositorSurface* IslandWindow::compositor_surface() {
    return CompositedWindow::compositor_surface();
}

void IslandWindow::NotifyHidden() {
    // 隐藏收敛后只属于可见期的提示与关闭观察必须收口；两者均幂等
    signal_presenter_.ClearSignal();
    click_away_.DisarmClickAway();
    // 隐藏后媒体过渡不再有绘制消费者：释放保留快照并吸附相位，避免旧封面常驻
    domains_.media.outgoing_snapshot_ = {};
    domains_.media.swap_snapshot_ = {};
    domains_.media.content_swap_ = 1.0f;
    domains_.media.presence_ = domains_.media.presence_target_;
}

void IslandWindow::OpenPathAsync(const std::wstring& path) {
    if (actions_.open_path) {
        actions_.open_path(path);
        return;
    }
    if (!gw::OpenPathAsync(path)) {
        Log::Warn("打开任务投递失败: " + WideToUtf8(path));
    }
}

void IslandWindow::CopyEntry(std::uint64_t id) { services_.clipboard.Copy(id); }

void IslandWindow::RequestThumbnail(std::uint64_t id) {
    // 缩略图请求按库内缺失集合去重：目标条目存在时一次补齐即可
    for (const auto& entry : services_.clipboard.entries()) {
        if (entry.id == id) {
            services_.clipboard.RequestThumbnails();
            return;
        }
    }
}

bool IslandWindow::OnFrame(float delta_seconds) {
    // 拖出会话期间帧循环停止推进：形变与提示重绘一律不得在
    // OLE 模态循环内重入执行，由拖拽收尾的 Refresh/StartFrames 统一接管
    if (domains_.drop.drag_out_active_) {
        return false;
    }
    const double now = AnimationClockSeconds();
    // 播放键指示形态与真实播放态逐帧对齐：乐观态到期与系统回读都在此收敛
    content_controller_.SyncPlayVisual();
    bool busy = false;
    // 入场/退场时间线：内容先隐，壳体在延迟之后向上收回；与底部任务栏镜像
    if (domains_.presentation.exit_slide_pending_) {
        const EntrancePhases phases = domains_.presentation.entrance_.Sample(now);
        if (phases.finished) {
            // 时间线已走完：直接收敛隐藏，避免以 0 时长回落为默认滑动时长。
            domains_.presentation.exit_slide_pending_ = false;
            domains_.presentation.entrance_.Stop();
            Hide();
        } else if (phases.shell < 0.999f) {
            const float remaining = domains_.presentation.entrance_.RemainingShellSeconds(now);
            if (remaining > 0.0005f) {
                Exit(MakeExitRequest(MotionKind::Slide, remaining));
            } else {
                Hide();
                domains_.presentation.entrance_.Stop();
            }
            domains_.presentation.exit_slide_pending_ = false;
        }
    }
    if (domains_.presentation.entrance_.active()) {
        const EntrancePhases phases = domains_.presentation.entrance_.Sample(now);
        if (phases.finished) {
            domains_.presentation.entrance_.Stop();
            // 入场收敛后补一次重绘：条带轮播在该次绘制中接管标题
            Refresh();
            if (domains_.presentation.visible_ && !domains_.presentation.immersive_suppressed_) {
                signal_presenter_.PumpSignal(now);
            }
        } else {
            busy = true;
        }
    }
    if (!domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_) {
        // 抑制与隐藏只允许退场分支运行，逐帧登记重绘直至时间线与滑动对齐结束。
        if (domains_.presentation.entrance_.active() || domains_.presentation.exit_slide_pending_) {
            Refresh();
            return true;
        }
        return false;
    }
    if (domains_.presentation.morphing_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(now - domains_.presentation.morph_started_), domains_.presentation.morph_duration_);
        domains_.presentation.morph_t_ = motion::SmoothStepUnit(unit);
        const IslandMetrics target = MetricsFor(domains_.presentation.to_state_);
        domains_.presentation.metrics_ = InterpolateMetrics(domains_.presentation.metrics_from_, target, domains_.presentation.morph_t_);
        geometry_.ApplyGeometry();
        busy = (unit < 1.0f) || busy;
        if (unit >= 1.0f) {
            domains_.presentation.morphing_ = false;
            domains_.presentation.metrics_ = target;
            geometry_.ApplyGeometry();
            if (domains_.signal.morph_from_signal_) {
                domains_.signal.morph_from_signal_ = false;
                domains_.signal.signal_snapshot_ = {};
                marquee_.CompensateMarqueeFreeze(now);
            }
            if (domains_.signal.has_pending_state_after_handoff_) {
                const IslandState queued = domains_.signal.pending_state_after_handoff_;
                domains_.signal.has_pending_state_after_handoff_ = false;
                domains_.signal.pending_state_after_handoff_ = IslandState::Compact;
                state_machine_.SetState(queued);
                // 交接收敛后立即启动下一段形变：本帧必须保持 busy，防止帧循环在 morph_t=0 停摆
                busy = true;
            } else {
                if (domains_.presentation.state_ == IslandState::Expanded) {
                    click_away_.ArmClickAway();
                }
                if (domains_.presentation.state_ == IslandState::Compact && domains_.gesture.cursor_inside_ && !domains_.gesture.peek_suppressed_ &&
                    !domains_.gesture.resume_hover_guard_ && input_.HasPeekContent()) {
                    domains_.gesture.hover_enter_armed_ = true;
                    SetTimer(hwnd(), island_timers::kHoverEnter, island_timing::kPeekIntentMs, nullptr);
                } else if (domains_.presentation.state_ == IslandState::Peek && !domains_.gesture.cursor_inside_) {
                    domains_.gesture.hover_leave_armed_ = true;
                    SetTimer(hwnd(), island_timers::kHoverLeave, island_timing::kPeekLeaveMs, nullptr);
                }
                state_machine_.UpdateTimelineTimer();
                // 形变结束按目标几何重绘一次：轮播需求也在此次绘制里重新裁决
                Refresh();
                // 形变结束时指针可能正停在目标形态的控件上，立即重新解析一次悬停目标
                if (domains_.gesture.cursor_inside_ && !domains_.drop.drag_out_active_) {
                    input_.UpdateCursorHover(domains_.gesture.cursor_x_, domains_.gesture.cursor_y_);
                }
                Refresh();
                signal_presenter_.PumpSignal(now);
            }
        }
    }

    if (domains_.gesture.hover_.Step(delta_seconds)) {
        busy = true;
    }

    // 徽记形态由独立状态机推进：胶囊/速览悬浮时展翅，按压收翅，播放时轻振；
    // 展开面板的徽记页签复用任务栏品牌交互：悬停展翅、按压收翅起飞，空闲收拢
    const float logo_before = domains_.presentation.logo_motion_.energy();
    const MediaSnapshot* snapshot = content_controller_.MediaNow();
    const bool media_playing =
        snapshot != nullptr && snapshot->available && snapshot->playing;
    const bool pill_state =
        domains_.presentation.state_ == IslandState::Compact || domains_.presentation.state_ == IslandState::Peek;
    bool logo_hovered = pill_state && domains_.gesture.cursor_inside_ && !domains_.presentation.morphing_;
    bool logo_pressed = domains_.gesture.pressed_ && pill_state;
    bool logo_media = media_playing;
    if (domains_.presentation.state_ == IslandState::Expanded) {
        logo_hovered = false;
        logo_pressed = false;
        logo_media = false;
        if (!domains_.presentation.morphing_) {
            if (domains_.gesture.cursor_inside_) {
                const IslandHit hover_hit = input_.ResolveHit(domains_.gesture.cursor_x_, domains_.gesture.cursor_y_);
                logo_hovered = hover_hit.kind == IslandHit::Kind::Tab &&
                               hover_hit.index == static_cast<int>(IslandTab::Media);
            }
            // 与任务栏品牌按压一致：按住期间保持收翅，不因拖离页签而提前释放
            logo_pressed = domains_.gesture.pressed_ && domains_.gesture.pressed_hit_.kind == IslandHit::Kind::Tab &&
                           domains_.gesture.pressed_hit_.index == static_cast<int>(IslandTab::Media);
        }
    }
    const bool logo_moving =
        domains_.presentation.logo_motion_.Step(now, logo_hovered, logo_pressed, logo_media);
    if (logo_moving || domains_.presentation.logo_motion_.energy() != logo_before) {
        busy = true;
    }

    if (domains_.content.tab_transition_active_) {
        const float elapsed = static_cast<float>(now - domains_.content.tab_transition_started_);
        if (elapsed >= island_timing::kTabTransitionSeconds) {
            domains_.content.tab_transition_active_ = false;
        } else {
            busy = true;
        }
    }

    if (domains_.presentation.state_ == IslandState::Expanded) {
        if (!domains_.gesture.dragging_scroll_ && !domains_.gesture.seeking_) {
            float* value = geometry_.ScrollValue(domains_.content.tab_);
            float* target = geometry_.ScrollTarget(domains_.content.tab_);
            const float max_scroll = geometry_.MaxScrollFor(domains_.content.tab_);
            *target = std::clamp(*target, 0.0f, max_scroll);
            bool scrolled = false;
            if (!AnimationsEnabled()) {
                // 减少动效：滚动不做惯性或平滑追赶，直接吸附到目标
                domains_.content.scroll_velocity_ = 0.0f;
                if (std::abs(*value - *target) > 0.01f) {
                    *value = *target;
                    scrolled = true;
                    busy = true;
                }
            } else if (domains_.content.scroll_velocity_ != 0.0f) {
                // 惯性阶段目标跟随当前值，不能再用旧的松手位置把抛掷拉回去
                *value = std::clamp(*value + domains_.content.scroll_velocity_ * delta_seconds, 0.0f,
                                    max_scroll);
                domains_.content.scroll_velocity_ *= std::exp(-delta_seconds / 0.09f);
                if (std::abs(domains_.content.scroll_velocity_) < 30.0f || *value <= 0.0f ||
                    *value >= max_scroll) {
                    domains_.content.scroll_velocity_ = 0.0f;
                    // 惯性停止即落位：网格页对齐到整行，列表页保持自由位置
                    const float step = geometry_.GridScrollStep(domains_.content.tab_);
                    if (step > 0.0f && !domains_.gesture.pressed_) {
                        *value = SnapScrollToRow(*value, step, max_scroll);
                    }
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
            if (scrolled && domains_.gesture.cursor_inside_ && !domains_.drop.drag_out_active_) {
                input_.UpdateCursorHover(domains_.gesture.cursor_x_, domains_.gesture.cursor_y_);
            }
        }
    }

    // 自动隐藏位移：显式缓动 + 固定时长，收起与恢复都平滑起步、缓缓落位
    if (domains_.presentation.dock_hidden_ != domains_.presentation.dock_hidden_target_) {
        const float unit = motion::SmoothStepUnit(
            motion::ElapsedUnit(static_cast<float>(now - domains_.presentation.dock_anim_started_), domains_.presentation.dock_anim_duration_));
        domains_.presentation.dock_hidden_ = domains_.presentation.dock_anim_from_ + (domains_.presentation.dock_hidden_target_ - domains_.presentation.dock_anim_from_) * unit;
        if (unit >= 1.0f || std::abs(domains_.presentation.dock_hidden_ - domains_.presentation.dock_hidden_target_) < 0.002f) {
            domains_.presentation.dock_hidden_ = domains_.presentation.dock_hidden_target_;
        }
        geometry_.ApplyGeometry();
        busy = true;
    }

    // 媒体在场相位：出现/消失的交接由绘制层按该相位采样，推进保持线性，
    // 曲线只在绘制层应用一次；收敛到 0 时释放退场保留快照
    if (domains_.media.presence_ != domains_.media.presence_target_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(now - domains_.media.presence_started_),
            domains_.media.presence_duration_);
        domains_.media.presence_ =
            domains_.media.presence_from_ +
            (domains_.media.presence_target_ - domains_.media.presence_from_) * unit;
        if (unit >= 1.0f ||
            std::abs(domains_.media.presence_ - domains_.media.presence_target_) < 0.002f) {
            domains_.media.presence_ = domains_.media.presence_target_;
            if (domains_.media.presence_target_ <= 0.0001f) {
                domains_.media.outgoing_snapshot_ = {};
            }
        }
        busy = true;
    }

    // 换曲交叉淡化：旧内容与退场快照在同一进度轴上，收敛后释放旧内容
    if (domains_.media.content_swap_ < 1.0f) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(now - domains_.media.content_swap_started_),
            island_timing::kMediaSwapSeconds);
        domains_.media.content_swap_ = unit;
        if (unit >= 1.0f) {
            domains_.media.content_swap_ = 1.0f;
            domains_.media.swap_snapshot_ = {};
        }
        busy = true;
    }

    // 封面槽让位/回收：与自动隐藏同为显式缓动，位移连续不跳字
    if (domains_.media.artwork_span_ != domains_.media.artwork_span_target_) {
        const float unit = motion::SmoothStepUnit(motion::ElapsedUnit(
            static_cast<float>(now - domains_.media.artwork_span_started_), island_timing::kArtworkSpanSeconds));
        domains_.media.artwork_span_ =
            domains_.media.artwork_span_from_ + (domains_.media.artwork_span_target_ - domains_.media.artwork_span_from_) * unit;
        if (unit >= 1.0f || std::abs(domains_.media.artwork_span_ - domains_.media.artwork_span_target_) < 0.002f) {
            domains_.media.artwork_span_ = domains_.media.artwork_span_target_;
        }
        busy = true;
    }

    // 频谱跳动能量交接：跳动与静止共用一条进度轴，收敛后吸附目标
    if (domains_.media.play_visual_ != domains_.media.play_visual_target_) {
        const float unit = motion::SmoothStepUnit(motion::ElapsedUnit(
            static_cast<float>(now - domains_.media.play_visual_started_),
            island_timing::kPlayVisualSeconds));
        domains_.media.play_visual_ =
            domains_.media.play_visual_from_ +
            (domains_.media.play_visual_target_ - domains_.media.play_visual_from_) * unit;
        if (unit >= 1.0f) {
            domains_.media.play_visual_ = domains_.media.play_visual_target_;
        }
        busy = true;
    }

    // 播放中的频谱由时钟连续采样：媒体在场且指示完全展开时逐帧推进；
    // 暂停、退场、切到非媒体页签或壳体收进顶端边缘条后帧循环自然收束
    const bool spectrum_face =
        domains_.presentation.state_ != IslandState::Expanded ||
        domains_.content.tab_ == IslandTab::Media;
    if (AnimationsEnabled() && spectrum_face && content_controller_.DisplayPlayingVisual() &&
        domains_.media.play_visual_ >= 0.999f && domains_.media.presence_ > 0.001f &&
        domains_.presentation.dock_hidden_ < 0.999f) {
        busy = true;
    }

    if (signal_presenter_.AdvanceSignalFrame(now)) {
        busy = true;
    }

    if (domains_.feedback.toast_until_ > 0.0) {
        if (now >= domains_.feedback.toast_until_) {
            feedback_.ClearToast();
            Refresh();
        } else {
            busy = true;
        }
    }

    // 长曲目轮播由合成器条带推进，帧循环不参与；位置与相位全部由条带动画承担
    if (busy) {
        Refresh();
    }
    return busy;
}

IslandWindow::IslandWindow(Graphics& graphics,
                           MediaSession& media,
                           ClipboardHistory& clipboard,
                           ScreenshotStore& screenshots,
                           StagingStore& staging,
                           IconCache& icons,
                           ShellEnvironmentCache& environment,
                           FileStatusCache& file_status,
                           ThemeKind kind,
                           Tone system_tone)
    : CompositedWindow(graphics, kIslandClass,
                       ResolveTheme(kind, system_tone, SurfaceRole::IslandCapsule)),
      services_{media, clipboard, screenshots, staging, icons, environment, file_status, nullptr},
      state_machine_(domains_, *this, services_, peers_),
      geometry_(domains_, *this, services_, peers_),
      input_(domains_, *this, services_, peers_),
      renderer_(domains_, *this, services_, peers_),
      content_renderer_(domains_, *this, services_, peers_),
      marquee_(domains_, *this, services_, peers_),
      signal_presenter_(domains_, *this, services_, peers_),
      feedback_(domains_, *this, services_, peers_),
      content_controller_(domains_, *this, services_, peers_),
      drop_controller_(domains_, *this, services_, peers_),
      click_away_(domains_, *this, services_, peers_),
      menu_controller_(domains_, *this, services_, peers_) {
    services_.actions = &actions_;
    // 协作者窄接口在全部对象构造完成后一次性接线，构造期不产生跨域调用
    peers_.state_machine = &state_machine_;
    peers_.geometry = &geometry_;
    peers_.input = &input_;
    peers_.renderer = &renderer_;
    peers_.content_renderer = &content_renderer_;
    peers_.marquee = &marquee_;
    peers_.signal_presenter = &signal_presenter_;
    peers_.feedback = &feedback_;
    peers_.content_controller = &content_controller_;
    peers_.drop_controller = &drop_controller_;
    peers_.click_away = &click_away_;
    peers_.menu_controller = &menu_controller_;
    domains_.presentation.entrance_ = EntranceTimeline(IslandEntranceSpec());
    domains_.presentation.metrics_ = MetricsFor(IslandState::Compact);
    domains_.presentation.metrics_from_ = domains_.presentation.metrics_;
    // 首帧令牌由内容协调者按当前表面角色（常驻胶囊）解析，与注入的主题完全一致；
    // 外观域同时登记主题与系统色调，后续状态切换沿用同一解析路径。
    content_controller_.SetAppearance(kind, system_tone, false);
}

IslandWindow::~IslandWindow() {
    drop_controller_.ReleaseDropTarget();
}

void IslandWindow::AttachMenu(MenuWindow* menu) { menu_controller_.AttachMenu(menu); }

void IslandWindow::ShowIsland() { state_machine_.ShowIsland(); }

void IslandWindow::HideIsland(float time_scale) { state_machine_.HideIsland(time_scale); }

void IslandWindow::SetQuitting() { signal_presenter_.SetQuitting(); }

void IslandWindow::Expand() { state_machine_.Expand(); }

void IslandWindow::SetImmersiveSuppressed(bool suppressed) {
    state_machine_.SetImmersiveSuppressed(suppressed);
}

void IslandWindow::RegisterDeferredRestore() { state_machine_.RegisterDeferredRestore(); }

void IslandWindow::HardHide() { state_machine_.HardHide(); }

void IslandWindow::SetAppearance(ThemeKind kind, Tone system_tone, bool animate) {
    content_controller_.SetAppearance(kind, system_tone, animate);
}

void IslandWindow::OnMediaChanged() { content_controller_.OnMediaChanged(); }

void IslandWindow::OnClipboardChanged() { content_controller_.OnClipboardChanged(); }

void IslandWindow::OnCopyCompleted() { feedback_.OnCopyCompleted(); }

void IslandWindow::OnScreenshotsChanged() { content_controller_.OnScreenshotsChanged(); }

void IslandWindow::OnStagingChanged() { content_controller_.OnStagingChanged(); }

void IslandWindow::OnImagesReady() { content_controller_.OnImagesReady(); }

void IslandWindow::OnFileStatusChanged() { content_controller_.OnFileStatusChanged(); }

void IslandWindow::NotifyMoveFinalized(bool moved) { drop_controller_.NotifyMoveFinalized(moved); }

void IslandWindow::TickIdleWatch() { state_machine_.TickIdleWatch(); }

void IslandWindow::ApplyEnvironmentGeometry() { geometry_.ApplyEnvironmentGeometry(); }

void IslandWindow::ExternalDragEnter(std::vector<std::wstring> paths) {
    drop_controller_.ExternalDragEnter(std::move(paths));
}

void IslandWindow::ExternalDragOver(POINT screen_point, bool acceptable) {
    drop_controller_.ExternalDragOver(screen_point, acceptable);
}

void IslandWindow::ExternalDragLeave() { drop_controller_.ExternalDragLeave(); }

void IslandWindow::ExternalDrop(POINT screen_point, bool acceptable) {
    drop_controller_.ExternalDrop(screen_point, acceptable);
}

bool IslandWindow::HitTest(POINT client) const { return input_.HitTest(client); }

bool IslandWindow::IsInteractive(POINT client) const { return input_.IsInteractive(client); }

bool IslandWindow::IsBlocked(POINT client) const { return input_.IsBlocked(client); }

bool IslandWindow::OverrideCursor(POINT client, LPCWSTR& cursor) const {
    return input_.OverrideCursor(client, cursor);
}

bool IslandWindow::DefersRender() const { return input_.DefersRender(); }

void IslandWindow::DesiredSurfaceCapacity(int required_width,
                                          int required_height,
                                          int* capacity_width,
                                          int* capacity_height) const {
    geometry_.DesiredSurfaceCapacity(required_width, required_height, capacity_width,
                                     capacity_height);
}

void IslandWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    renderer_.Draw(painter, width_dip, height_dip);
}

HRESULT IslandWindow::DrawCompositorLayers(Painter& painter) {
    return marquee_.DrawCompositorLayers(painter);
}

void IslandWindow::OnLeftButtonDown(POINT point) { input_.OnLeftButtonDown(point); }

bool IslandWindow::OnLeftButtonUp(POINT point) { return input_.OnLeftButtonUp(point); }

void IslandWindow::OnRightClick(POINT point) { input_.OnRightClick(point); }

void IslandWindow::OnMouseMove(POINT point) { input_.OnMouseMove(point); }

void IslandWindow::OnMouseLeave() { input_.OnMouseLeave(); }

void IslandWindow::OnMouseWheel(POINT point, int delta) { input_.OnMouseWheel(point, delta); }

void IslandWindow::OnDpiChanged(unsigned dpi) { geometry_.OnDpiChanged(dpi); }

void IslandWindow::OnDisplayChange() { geometry_.OnDisplayChange(); }

void IslandWindow::OnSettingChange() { geometry_.OnSettingChange(); }

void IslandWindow::OnCaptureChanged() { input_.OnCaptureChanged(); }

void IslandWindow::OnThemeApplied(const ThemeTokens& tokens) {
    content_controller_.OnThemeApplied(tokens);
}

bool IslandWindow::OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result) {
    return click_away_.OnMessage(message, wparam, lparam, result);
}

void IslandWindow::OnTimer(UINT timer_id) {
    // 拖出模态闸门：OLE 拖拽循环重入期间除关闭观察外的全部定时器静默，
    // 形变、重绘与周期探测由拖拽收尾统一补齐，避免与拖拽影像窗口交错
    if (domains_.drop.drag_out_active_ && timer_id != island_timers::kClickAway) {
        return;
    }
    if (domains_.presentation.immersive_suppressed_ || !domains_.presentation.visible_) {
        return;
    }
    if (timer_id == island_timers::kHoverEnter) {
        input_.OnHoverEnterTimer();
        return;
    }
    if (timer_id == island_timers::kHoverLeave) {
        input_.OnHoverLeaveTimer();
        return;
    }
    if (timer_id == island_timers::kHoverAudit) {
        input_.OnHoverAuditTimer();
        return;
    }
    if (timer_id == island_timers::kClickAway) {
        click_away_.OnClickAwayTimer();
        return;
    }
    if (timer_id == island_timers::kTimeline) {
        state_machine_.OnTimelineTimer();
        return;
    }
    if (timer_id == island_timers::kFilePoll) {
        content_controller_.OnFilePollTimer();
        return;
    }
    if (timer_id == island_timers::kStripPoll) {
        marquee_.OnStripPollTimer();
        return;
    }
    if (timer_id == island_timers::kFeedback) {
        feedback_.OnFeedbackTimer();
        return;
    }
}

}  // namespace gw
