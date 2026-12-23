// 灵动岛协调者：窗口生命周期、公开门面转发与帧/定时器编排。
// 状态机、几何、输入、绘制、轮播、信号、反馈、内容控制、拖放、点击空白与菜单
// 由友元协作者承接，全部数据成员仍由本类独占。
#include "ui/island/island_window.h"
#include "base/window_classes.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gw {

EntranceSpec IslandWindow::IslandEntranceSpec() {
    EntranceSpec spec;
    spec.shell_ms = IslandStateMachine::kIslandEnterShellSeconds * 1000.0f;
    spec.content_delay_ms = 80.0f;
    spec.content_ms = 220.0f;
    spec.content_exit_ms = 160.0f;
    spec.item_stagger_ms = 0.0f;
    spec.item_stagger_max = 0;
    spec.shell_delay_ms = 55.0f;
    spec.exit_shell_ms = IslandStateMachine::kIslandExitShellSeconds * 1000.0f;
    return spec;
}

bool IslandWindow::CreateInstance() {
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) {
        return false;
    }
    // 与任务栏同款的透明玻璃：不挂载背板模糊，桌面与动态壁纸由合成器
    // 逐像素实时透出，玻璃只由发丝边定义形状。
    SetGlassFrameInset(metric::kWindowPad, metrics_.radius);
    geometry_.ApplyGeometry();
    drop_controller_.EnsureDropTarget();
    return true;
}

void IslandWindow::SetActions(IslandActions actions) {
    actions_ = std::move(actions);
}

bool IslandWindow::OnFrame(float delta_seconds) {
    // 拖出会话期间帧循环停止推进：形变、轮播与提示重绘一律不得在
    // OLE 模态循环内重入执行，由拖拽收尾的 Refresh/StartFrames 统一接管
    if (drag_out_active_) {
        return false;
    }
    const double now = AnimationClockSeconds();
    bool busy = false;
    // 入场/退场时间线：内容先隐，壳体在延迟之后向上收回；与底部任务栏镜像
    if (exit_slide_pending_) {
        const EntrancePhases phases = entrance_.Sample(now);
        if (phases.finished) {
            // 时间线已走完：直接收敛隐藏，避免以 0 时长回落为默认滑动时长。
            exit_slide_pending_ = false;
            entrance_.Stop();
            Hide();
        } else if (phases.shell < 0.999f) {
            const float remaining = entrance_.RemainingShellSeconds(now);
            if (remaining > 0.0005f) {
                SlideOut(remaining);
            } else {
                Hide();
                entrance_.Stop();
            }
            exit_slide_pending_ = false;
        }
    }
    if (entrance_.active()) {
        const EntrancePhases phases = entrance_.Sample(now);
        if (phases.finished) {
            entrance_.Stop();
            // 入场收敛后补一次重绘：条带轮播在该次绘制中接管标题
            Refresh();
            if (visible_ && !immersive_suppressed_) {
                signal_presenter_.PumpSignal(now);
            }
        } else {
            busy = true;
        }
    }
    if (!visible_ || immersive_suppressed_) {
        // 抑制与隐藏只允许退场分支运行，逐帧登记重绘直至时间线与滑动对齐结束。
        if (entrance_.active() || exit_slide_pending_) {
            Refresh();
            return true;
        }
        return false;
    }
    if (morphing_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(now - morph_started_), morph_duration_);
        morph_t_ = motion::SmoothStepUnit(unit);
        const IslandMetrics target = MetricsFor(to_state_);
        metrics_ = InterpolateMetrics(metrics_from_, target, morph_t_);
        geometry_.ApplyGeometry();
        busy = (unit < 1.0f) || busy;
        if (unit >= 1.0f) {
            morphing_ = false;
            metrics_ = target;
            geometry_.ApplyGeometry();
            if (morph_from_signal_) {
                morph_from_signal_ = false;
                signal_snapshot_ = {};
                marquee_.CompensateMarqueeFreeze(now);
            }
            if (has_pending_state_after_handoff_) {
                const IslandState queued = pending_state_after_handoff_;
                has_pending_state_after_handoff_ = false;
                pending_state_after_handoff_ = IslandState::Compact;
                state_machine_.SetState(queued);
                // 交接收敛后立即启动下一段形变：本帧必须保持 busy，防止帧循环在 morph_t=0 停摆
                busy = true;
            } else {
                if (state_ == IslandState::Expanded) {
                    click_away_.ArmClickAway();
                }
                if (state_ == IslandState::Compact && cursor_inside_ && !peek_suppressed_ &&
                    !resume_hover_guard_ && input_.HasPeekContent()) {
                    hover_enter_armed_ = true;
                    SetTimer(hwnd(), kHoverEnterTimer, island_timing::kPeekIntentMs, nullptr);
                } else if (state_ == IslandState::Peek && !cursor_inside_) {
                    hover_leave_armed_ = true;
                    SetTimer(hwnd(), kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
                }
                state_machine_.UpdateTimelineTimer();
                // 形变结束按目标几何重绘一次：轮播需求也在此次绘制里重新裁决
                Refresh();
                // 形变结束时指针可能正停在目标形态的控件上，立即重新解析一次悬停目标
                if (cursor_inside_ && !drag_out_active_) {
                    input_.UpdateCursorHover(cursor_x_, cursor_y_);
                }
                Refresh();
                signal_presenter_.PumpSignal(now);
            }
        }
    }

    if (hover_.Step(delta_seconds)) {
        busy = true;
    }

    // 徽记形态由独立状态机推进：胶囊/速览悬浮时展翅，按压收翅，播放时轻振；
    // 展开面板的徽记页签复用任务栏品牌交互：悬停展翅、按压收翅起飞，空闲收拢
    const float logo_before = logo_motion_.energy();
    const MediaSnapshot* snapshot = content_controller_.MediaNow();
    const bool media_playing =
        snapshot != nullptr && snapshot->available && snapshot->playing;
    const bool pill_state =
        state_ == IslandState::Compact || state_ == IslandState::Peek;
    bool logo_hovered = pill_state && cursor_inside_ && !morphing_;
    bool logo_pressed = pressed_ && pill_state;
    bool logo_media = media_playing;
    if (state_ == IslandState::Expanded) {
        logo_hovered = false;
        logo_pressed = false;
        logo_media = false;
        if (!morphing_) {
            if (cursor_inside_) {
                const IslandHit hover_hit = input_.ResolveHit(cursor_x_, cursor_y_);
                logo_hovered = hover_hit.kind == IslandHit::Kind::Tab &&
                               hover_hit.index == static_cast<int>(IslandTab::Media);
            }
            // 与任务栏品牌按压一致：按住期间保持收翅，不因拖离页签而提前释放
            logo_pressed = pressed_ && pressed_hit_.kind == IslandHit::Kind::Tab &&
                           pressed_hit_.index == static_cast<int>(IslandTab::Media);
        }
    }
    const bool logo_moving =
        logo_motion_.Step(now, logo_hovered, logo_pressed, logo_media);
    if (logo_moving || logo_motion_.energy() != logo_before) {
        busy = true;
    }

    if (tab_transition_active_) {
        const float elapsed = static_cast<float>(now - tab_transition_started_);
        if (elapsed >= island_timing::kTabTransitionSeconds) {
            tab_transition_active_ = false;
        } else {
            busy = true;
        }
    }

    if (state_ == IslandState::Expanded) {
        if (!dragging_scroll_ && !seeking_) {
            float* value = geometry_.ScrollValue(tab_);
            float* target = geometry_.ScrollTarget(tab_);
            const float max_scroll = geometry_.MaxScrollFor(tab_);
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
                    // 惯性停止即落位：网格页对齐到整行，列表页保持自由位置
                    const float step = geometry_.GridScrollStep(tab_);
                    if (step > 0.0f && !pressed_) {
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
            if (scrolled && cursor_inside_ && !drag_out_active_) {
                input_.UpdateCursorHover(cursor_x_, cursor_y_);
            }
        }
    }

    // 自动隐藏位移：显式缓动 + 固定时长，收起与恢复都平滑起步、缓缓落位
    if (dock_hidden_ != dock_hidden_target_) {
        const float unit = motion::SmoothStepUnit(
            motion::ElapsedUnit(static_cast<float>(now - dock_anim_started_), dock_anim_duration_));
        dock_hidden_ = dock_anim_from_ + (dock_hidden_target_ - dock_anim_from_) * unit;
        if (unit >= 1.0f || std::abs(dock_hidden_ - dock_hidden_target_) < 0.002f) {
            dock_hidden_ = dock_hidden_target_;
        }
        geometry_.ApplyGeometry();
        busy = true;
    }

    // 封面槽让位/回收：与自动隐藏同为显式缓动，位移连续不跳字
    if (artwork_span_ != artwork_span_target_) {
        const float unit = motion::SmoothStepUnit(motion::ElapsedUnit(
            static_cast<float>(now - artwork_span_started_), island_timing::kArtworkSpanSeconds));
        artwork_span_ =
            artwork_span_from_ + (artwork_span_target_ - artwork_span_from_) * unit;
        if (unit >= 1.0f || std::abs(artwork_span_ - artwork_span_target_) < 0.002f) {
            artwork_span_ = artwork_span_target_;
        }
        busy = true;
    }

    if (signal_presenter_.AdvanceSignalFrame(now)) {
        busy = true;
    }

    if (toast_until_ > 0.0) {
        if (now >= toast_until_) {
            feedback_.ClearToast();
            Refresh();
        } else {
            busy = true;
        }
    }

    // 长曲目轮播：帧循环保持运行，按固定 60fps 节拍推进，
    // 位置由时钟推导，节拍只决定重绘密度，不累积漂移
    bool frame_hold = false;
    bool painted = false;
    if (marquee_overflow_ && AnimationsEnabled() && dock_hidden_ < 0.5f) {
        frame_hold = true;
        if (now >= marquee_next_) {
            // 截止时刻按固定步长累加：144Hz 合成器下不会因 2/3 拍量化掉到 48fps；
            // 首次进入或长时间停帧后直接对齐当前时刻，避免补帧风暴
            if (marquee_next_ <= 0.0 || now - marquee_next_ > 0.25) {
                marquee_next_ = now;
            }
            while (marquee_next_ <= now) {
                marquee_next_ += island_timing::kMarqueeFrameSeconds;
            }
            Refresh();
            painted = true;
        }
    }

    if (busy && !painted) {
        Refresh();
    }
    return busy || frame_hold;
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
      media_snapshot_(media.Current()),
      state_machine_(*this),
      geometry_(*this),
      input_(*this),
      renderer_(*this),
      content_renderer_(*this),
      marquee_(*this),
      signal_presenter_(*this),
      feedback_(*this),
      content_controller_(*this),
      drop_controller_(*this),
      click_away_(*this),
      menu_controller_(*this) {
    SetThemeTokens(ResolveTheme(ThemeKind::Glass, Tone::Dark,
                                SurfaceRole::IslandCapsule, SceneSample{}, Tone::Dark),
                   false);
    island_ = MakeIslandPaletteView(theme_tokens());
    metrics_ = MetricsFor(IslandState::Compact);
    metrics_from_ = metrics_;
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

void IslandWindow::SetAppearance(ThemeKind kind, Tone system_tone,
                                 const SceneSample& capsule_scene,
                                 const SceneSample& panel_scene, bool animate) {
    content_controller_.SetAppearance(kind, system_tone, capsule_scene, panel_scene, animate);
}

void IslandWindow::SetSceneSample(const SceneSample& capsule_scene,
                                  const SceneSample& panel_scene, bool animate) {
    content_controller_.SetSceneSample(capsule_scene, panel_scene, animate);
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
    if (drag_out_active_ && timer_id != kClickAwayTimer) {
        return;
    }
    if (immersive_suppressed_ || !visible_) {
        return;
    }
    if (timer_id == kHoverEnterTimer) {
        input_.OnHoverEnterTimer();
        return;
    }
    if (timer_id == kHoverLeaveTimer) {
        input_.OnHoverLeaveTimer();
        return;
    }
    if (timer_id == kHoverAuditTimer) {
        input_.OnHoverAuditTimer();
        return;
    }
    if (timer_id == kClickAwayTimer) {
        click_away_.OnClickAwayTimer();
        return;
    }
    if (timer_id == kTimelineTimer) {
        state_machine_.OnTimelineTimer();
        return;
    }
    if (timer_id == kFilePollTimer) {
        content_controller_.OnFilePollTimer();
        return;
    }
    if (timer_id == kStripPollTimer) {
        marquee_.OnStripPollTimer();
        return;
    }
    if (timer_id == kFeedbackTimer) {
        feedback_.OnFeedbackTimer();
        return;
    }
}

}  // namespace gw
