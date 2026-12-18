// 灵动岛输入职责：命中解析、按下与释放语义、拖动滚动、光标悬停与窗口定时器。
// 该层不执行媒体、剪贴板或暂存动作，也不参与绘制。
#include "ui/island/island_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/island/island_click_away.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

bool PointIn(const RectF& rect, float x, float y) {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

}  // namespace

IslandHit IslandWindow::ResolveHit(float x, float y) const {
    IslandHitInput input;
    input.state = state_;
    input.tab = tab_;
    input.x = x;
    input.y = y;
    input.clipboard_count = static_cast<int>(clipboard_.entries().size());
    input.file_count = static_cast<int>(staging_.items().size());
    input.screenshot_count = static_cast<int>(screenshots_.entries().size());
    input.scroll = scroll_[static_cast<int>(tab_)];
    const MediaSnapshot* snapshot = MediaNow();
    if (snapshot != nullptr) {
        input.media_available = snapshot->available;
        input.media_can_toggle = snapshot->can_toggle;
        input.media_can_previous = snapshot->can_previous;
        input.media_can_next = snapshot->can_next;
        input.media_can_seek = snapshot->can_seek;
    }
    IslandHit hit = HitTestIsland(input);
    if (hit.kind == IslandHit::Kind::None && state_ == IslandState::Expanded &&
        ExpandedSurfaceContains(x, y)) {
        // 展开面板独占整个窗口矩形：圆角外的透明衬边属于壳层留白，
        // 点击它必须关闭面板，不能穿透到桌面形成无法关闭的死区
        hit.kind = IslandHit::Kind::ShellBlank;
        hit.enabled = false;
    }
    return hit;
}

bool IslandWindow::ExpandedSurfaceContains(float x, float y) const {
    const float unit = static_cast<float>(dpi());
    const float width =
        static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    return x >= 0.0f && y >= 0.0f && x <= width && y <= height;
}

bool IslandWindow::IsPressed(const IslandHit& hit) const {
    return pressed_ && press_inside_ && pressed_hit_ == hit;
}

bool IslandWindow::HasPeekContent() const {
    const MediaSnapshot* snapshot = MediaNow();
    return (snapshot != nullptr && snapshot->available) || !staging_.items().empty() ||
           !clipboard_.entries().empty() || !screenshots_.entries().empty();
}

bool IslandWindow::IsBlocked(POINT client) const {
    if (!visible_ || immersive_suppressed_ || morphing_) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const IslandHit hit = ResolveHit(x, y);
    const bool control = hit.kind == IslandHit::Kind::Play ||
                         hit.kind == IslandHit::Kind::Previous ||
                         hit.kind == IslandHit::Kind::Next ||
                         hit.kind == IslandHit::Kind::Progress;
    return control && !hit.enabled;
}

bool IslandWindow::HitTest(POINT client) const {
    // 可见即可命中：形变期间的点击由各输入处理器内部忽略，
    // 不能整窗返回 HTTRANSPARENT，否则点击会穿透到下方窗口并误触
    if (!visible_ || immersive_suppressed_ || presence() != Presence::Shown) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    if (state_ == IslandState::Expanded) {
        // 展开面板独占整个窗口矩形：圆角之外的透明衬边也属于面板表面，
        // 命中它才能按壳层留白关闭，不会穿透到桌面
        return ExpandedSurfaceContains(x, y);
    }
    const float width = static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, metrics_.radius, x, y);
}

bool IslandWindow::IsInteractive(POINT client) const {
    if (!visible_ || immersive_suppressed_ || morphing_) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return ResolveHit(x, y).actionable();
}

bool IslandWindow::OverrideCursor(POINT, LPCWSTR& cursor) const {
    if (!drag_out_active_) {
        return false;
    }
    // 拖拽期间光标保持普通箭头：不因经过岛内可交互控件而切换手型或禁止光标
    cursor = IDC_ARROW;
    return true;
}

bool IslandWindow::DefersRender() const {
    // 拖出会话在 OLE 模态循环内执行：禁止重入同步绘制，收尾后统一补绘
    return drag_out_active_;
}

void IslandWindow::UpdateCursorHover(float x, float y) {
    if (!IsSurfaceActive()) {
        return;
    }
    const IslandHit hit = ResolveHit(x, y);
    int next_id = -1;
    int next_row = -1;
    if (state_ == IslandState::Peek) {
        next_id = hit.kind == IslandHit::Kind::PeekPlay ? 11 : -1;
    } else if (state_ == IslandState::Expanded) {
        switch (hit.kind) {
            case IslandHit::Kind::Tab:
                next_id = 1 + hit.index;
                break;
            case IslandHit::Kind::Play:
                next_id = 11;
                break;
            case IslandHit::Kind::Previous:
                next_id = 10;
                break;
            case IslandHit::Kind::Next:
                next_id = 12;
                break;
            case IslandHit::Kind::Progress:
                if (hit.enabled) {
                    next_id = 13;
                }
                break;
            case IslandHit::Kind::ClipboardRow:
                next_id = 100 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::ScreenshotRow:
            case IslandHit::Kind::ScreenshotImage:
                // 卡片与缩略图都是可点击目标，悬停高亮按行统一
                next_id = 800 + hit.index;
                next_row = hit.index;
                break;
            // 暂存格子：悬停即时生效、无淡入淡出，只同步悬停索引
            case IslandHit::Kind::FileCell:
                next_row = hit.index;
                break;
            default:
                break;
        }
    }

    bool changed = false;
    if (next_id != hover_id_) {
        hover_id_ = next_id;
        hover_.Set(next_id);
        changed = true;
    }
    if (next_row != hover_row_) {
        hover_row_ = next_row;
        changed = true;
    }
    if (changed) {
        StartFrames();
        Refresh();
    }
}

void IslandWindow::StartHoverAudit() {
    if (!IsSurfaceActive() || hover_audit_armed_ || hwnd() == nullptr) {
        return;
    }
    if (SetTimer(hwnd(), kHoverAuditTimer, island_timing::kHoverAuditMs, nullptr) != 0) {
        hover_audit_armed_ = true;
    }
}

void IslandWindow::StopHoverAudit() {
    if (!hover_audit_armed_) {
        return;
    }
    hover_audit_armed_ = false;
    if (hwnd() != nullptr) {
        KillTimer(hwnd(), kHoverAuditTimer);
    }
}

void IslandWindow::ArmPeekLeaveIfPointerOutside() {
    if (!IsSurfaceActive() || presence() != Presence::Shown || state_ != IslandState::Peek ||
        morphing_ || pressed_ || seeking_ || dragging_scroll_ || hover_leave_armed_) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT rect{};
    GetWindowRect(hwnd(), &rect);
    if (PtInRect(&rect, cursor)) {
        return;
    }
    // 按下后才移出窗口时 OnMouseLeave 会被捕获期间的状态拦下，
    // 释放后必须补一次离开判定，否则速览会一直停留
    hover_leave_armed_ = true;
    SetTimer(hwnd(), kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
}

void IslandWindow::BeginPress(const IslandHit& hit, float x, float y) {
    pressed_ = true;
    press_inside_ = true;
    pressed_hit_ = hit;
    press_x_ = x;
    press_y_ = y;
    press_scroll_ = *ScrollValue(tab_);
    // 每次按下都是新手势：上一次的拖出否决与出界起点不得残留
    drag_out_blocked_ = false;
    outside_seen_ = false;
    pressed_file_.clear();
    if (hit.kind == IslandHit::Kind::FileCell && hit.index >= 0 &&
        hit.index < static_cast<int>(staging_.items().size())) {
        // 按下瞬间快照路径：拖出只依赖快照，行集合变化不会让目标错位
        pressed_file_ = staging_.items()[static_cast<size_t>(hit.index)];
    }
    // 按下瞬间冻结平滑滚动，拖动位移必须从当前实际位置起算
    *ScrollTarget(tab_) = press_scroll_;
    dragging_scroll_ = false;
    scroll_velocity_ = 0.0f;
    drag_last_y_ = y;
    drag_last_ms_ = AnimationClockSeconds();
    SetCapture(hwnd());
    const bool logo_tab_press =
        state_ == IslandState::Expanded && hit.kind == IslandHit::Kind::Tab &&
        hit.index == static_cast<int>(IslandTab::Media);
    if (hit.kind == IslandHit::Kind::Expand || logo_tab_press) {
        // 胶囊与展开面板品牌页签按下即振翅，与任务栏徽记共用同一条点击脉冲曲线
        logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse);
    }
    StartFrames();
    Refresh();
}

void IslandWindow::CancelPress() {
    const bool had_press = pressed_ || dragging_scroll_;
    pressed_ = false;
    press_inside_ = false;
    pressed_hit_ = {};
    pressed_file_.clear();
    dragging_scroll_ = false;
    if (had_press && GetCapture() == hwnd()) {
        ReleaseCapture();
    }
}

void IslandWindow::CancelSeek() {
    if (!seeking_) {
        return;
    }
    seeking_ = false;
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    Refresh();
}

bool IslandWindow::BeginScrollDrag(float y) {
    if (tab_ == IslandTab::Media || MaxScrollFor(tab_) <= 0.5f) {
        return false;
    }
    dragging_scroll_ = true;
    press_inside_ = false;
    hover_id_ = -1;
    hover_row_ = -1;
    hover_.Set(-1);
    drag_last_y_ = y;
    drag_last_ms_ = AnimationClockSeconds();
    scroll_velocity_ = 0.0f;
    Refresh();
    return true;
}

void IslandWindow::UpdateScrollDrag(float y) {
    float* value = ScrollValue(tab_);
    float* target = ScrollTarget(tab_);
    const float max_scroll = MaxScrollFor(tab_);
    *value = std::clamp(press_scroll_ - (y - press_y_), 0.0f, max_scroll);
    *target = *value;
    const double now = AnimationClockSeconds();
    const double elapsed = now - drag_last_ms_;
    if (elapsed > 0.0005) {
        const float delta = y - drag_last_y_;
        scroll_velocity_ = std::clamp(-delta / static_cast<float>(elapsed), -2400.0f, 2400.0f);
    }
    drag_last_y_ = y;
    drag_last_ms_ = now;
    Refresh();
}

void IslandWindow::EndScrollDrag() {
    const double now = AnimationClockSeconds();
    // 松手前已停顿，不应把停顿前残留的速度当成抛掷
    if (now - drag_last_ms_ > 0.08) {
        scroll_velocity_ = 0.0f;
    }
    if (std::abs(scroll_velocity_) < 80.0f) {
        scroll_velocity_ = 0.0f;
    }
    // 停顿松手即落位：网格页把目标对齐到整行；有惯性时由惯性停止点收尾
    const float grid_step = GridScrollStep(tab_);
    if (grid_step > 0.0f) {
        float* target = ScrollTarget(tab_);
        *target = SnapScrollToRow(*target, grid_step, MaxScrollFor(tab_));
    }
    dragging_scroll_ = false;
    pressed_ = false;
    press_inside_ = false;
    pressed_hit_ = {};
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    if (cursor_inside_) {
        UpdateCursorHover(cursor_x_, cursor_y_);
    }
    StartFrames();
    Refresh();
}

void IslandWindow::OnLeftButtonDown(POINT point) {
    if (presence() != Presence::Shown || !visible_ || immersive_suppressed_) {
        return;
    }
    // 拖出期间 OLE 模态循环可能重入分发本窗口消息：不接受新的按下
    if (drag_out_active_) {
        return;
    }
    // 右键面板打开时，岛内第一次左键只负责收起面板，不触发卡片动作
    if (ContextMenuOpen()) {
        CloseContextMenu();
        return;
    }
    if (morphing_) {
        // 胶囊正在长成速览时用户已经点击：直接把这次点击当成展开意图，
        // 不让 320ms 的速览动画吞掉第一次点击
        if (to_state_ == IslandState::Peek) {
            SetState(IslandState::Expanded);
        } else if (to_state_ == IslandState::Expanded) {
            // 展开形变途中点击壳层留白仍是一次关闭意图：
            // 紧跟展开之后的点击不能被形变时长吞掉
            const float unit = static_cast<float>(dpi());
            const float x = static_cast<float>(point.x) * 96.0f / unit;
            const float y = static_cast<float>(point.y) * 96.0f / unit;
            const IslandHit hit = ResolveHit(x, y);
            if (IsDismissSurface(hit.kind)) {
                // 形变途中控件不可用，只有落在壳层留白上的点击才算关闭意图；
                // 内容表面保持惰性，避免面板刚长出来就被误关
                cursor_x_ = x;
                cursor_y_ = y;
                cursor_inside_ = true;
                BeginPress(hit, x, y);
            }
        }
        return;
    }
    // 收起状态下点击顶端边缘条：先立即唤出完整壳体，再执行原本的命中动作
    RevealFromTop();
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    cursor_x_ = x;
    cursor_y_ = y;
    cursor_inside_ = true;

    const IslandHit hit = ResolveHit(x, y);
    if (hit.kind == IslandHit::Kind::Progress) {
        if (!hit.enabled) {
            return;
        }
        seeking_ = true;
        *ScrollTarget(tab_) = *ScrollValue(tab_);
        scroll_velocity_ = 0.0f;
        const IslandLayout layout = CurrentLayout();
        seek_fraction_ = std::clamp(
            (x - layout.progress_track.left) /
                std::max(1.0f, layout.progress_track.width()),
            0.0f, 1.0f);
        SetCapture(hwnd());
        Refresh();
        return;
    }
    if (hit.kind == IslandHit::Kind::ShellBlank) {
        // 壳层留白按下先给反馈，释放仍落在留白才关闭，拖动到面板外不会误关
        BeginPress(hit, x, y);
        return;
    }
    if (!hit.actionable() && !hit.scrollable()) {
        return;
    }
    BeginPress(hit, x, y);
}

bool IslandWindow::OnLeftButtonUp(POINT point) {
    // 拖出会话期间释放属于 OLE 拖拽循环，不能当成一次点击收尾
    if (drag_out_active_) {
        return true;
    }
    if (immersive_suppressed_ || !visible_) {
        return true;
    }
    if (seeking_) {
        seeking_ = false;
        const double duration = DisplayDuration();
        if (GetCapture() == hwnd()) {
            ReleaseCapture();
        }
        const double target = seek_fraction_ * duration;
        if (media_.Seek(target)) {
            // 快照回读前先按目标位置绘制，进度条不回跳
            pending_seek_seconds_ = target;
            pending_seek_until_ = AnimationClockSeconds() + 1.2;
            StartFeedbackTimer(1200);
        } else {
            // 系统未接受跳转：进度条保持真实位置，并明确提示失败
            pending_seek_seconds_ = -1.0;
            ShowToast(L"跳转失败", false);
        }
        Refresh();
        return true;
    }
    if (dragging_scroll_) {
        EndScrollDrag();
        return true;
    }
    if (!pressed_) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandHit hit = ResolveHit(x, y);
    const IslandHit action = pressed_hit_;
    // 只有按下与释放都落在壳层留白才关闭；其间移到内容表面即取消这次关闭
    const bool dismiss = IsDismissSurface(action.kind);
    const bool same = hit == action || (dismiss && IsDismissSurface(hit.kind));
    pressed_ = false;
    pressed_hit_ = {};
    press_inside_ = false;
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    if (same && (action.actionable() || dismiss)) {
        ActivateHit(action);
    } else {
        Refresh();
    }
    ArmPeekLeaveIfPointerOutside();
    // 动作完成后空闲从此刻起算，避免刚点完就立刻收起
    idle_from_ = AnimationClockSeconds();
    return true;
}

void IslandWindow::OnMouseMove(POINT point) {
    if (presence() != Presence::Shown || !visible_ || immersive_suppressed_) {
        return;
    }
    // 拖出期间 OLE 模态循环可能重入分发本窗口消息：
    // 此时指针属于系统拖拽，不接受新的悬停与手势输入
    if (drag_out_active_) {
        return;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    cursor_x_ = x;
    cursor_y_ = y;
    // 捕获期间窗口仍会收到窗口外的移动坐标，指针是否在岛内必须以客户区判定，
    // 否则拖出窗口后 cursor_inside_ 会一直为真，影响关闭后的悬停抑制
    RECT client{};
    GetClientRect(hwnd(), &client);
    const bool was_inside = cursor_inside_;
    cursor_inside_ =
        point.x >= 0 && point.y >= 0 && point.x < client.right && point.y < client.bottom;
    // 出界判定取原始客户区结果：cursor_inside_ 会被顶端热区分支按屏幕矩形放宽，
    // 拖出手势必须按真实的"离开面板"判定
    const bool pointer_outside = !cursor_inside_;
    if (pointer_outside) {
        // 指针真实离窗即解除恢复悬停守卫，下一次进入才允许速览
        resume_hover_guard_ = false;
    }
    float outside_extra = 0.0f;
    if (pointer_outside) {
        if (!outside_seen_) {
            // 每次出界都重新记录起点：回内再出界的外移距离按本次出界起算
            outside_seen_ = true;
            outside_origin_x_ = x;
            outside_origin_y_ = y;
        } else {
            const float ox = x - outside_origin_x_;
            const float oy = y - outside_origin_y_;
            outside_extra = std::sqrt(ox * ox + oy * oy);
        }
    } else {
        outside_seen_ = false;
    }
    // 光标落在顶端边缘条上：进入顶端热区，唤出过程中保持在交互态
    if (cursor_inside_ && dock_hidden_ > 0.5f) {
        top_hot_zone_ = true;
    }
    if (!cursor_inside_ && top_hot_zone_) {
        // 壳体下滑后光标会停在壳体上方：热区内仍算“在岛上”，
        // 否则刚唤出就被判为离开，悬停速览永远不会触发
        POINT screen = point;
        ClientToScreen(hwnd(), &screen);
        RECT window{};
        GetWindowRect(hwnd(), &window);
        cursor_inside_ = screen.y >= 0 && screen.y <= window.bottom &&
                         screen.x >= window.left && screen.x < window.right;
    }
    if (!cursor_inside_) {
        // 指针已离开：下一次进入必须从新的锚点与新的悬停起点计时
        hover_intent_valid_ = false;
        hover_inside_since_ = 0.0;
    } else if (!was_inside) {
        hover_inside_since_ = AnimationClockSeconds();
    }
    if (cursor_inside_ && signal_phase_ != SignalPhase::Idle) {
        // 真实鼠标进入胶囊视为用户交互：唤醒后不再自动回隐
        signal_interacted_ = true;
    }
    if (cursor_inside_) {
        // 指针进入壳体即开始/延续交互：重置闲置起点，并在收起状态下立即唤出
        idle_from_ = AnimationClockSeconds();
        RevealFromTop();
    }
    if (cursor_inside_) {
        // 只有指针确实在岛内才撤销离开计时；捕获期间窗口外的移动不能取消收起
        KillTimer(hwnd(), kHoverLeaveTimer);
        hover_leave_armed_ = false;
    }

    if (seeking_) {
        const IslandLayout layout = CurrentLayout();
        seek_fraction_ = std::clamp(
            (x - layout.progress_track.left) /
                std::max(1.0f, layout.progress_track.width()),
            0.0f, 1.0f);
        Refresh();
        return;
    }
    if (pressed_) {
        if (!dragging_scroll_ && pressed_hit_.scrollable()) {
            // 暂存格子先裁决拖出：指针离开面板是拖出的物理前提，
            // 面板内纵向移动仍然归滚动，两条手势互不抢占
            if (pressed_hit_.kind == IslandHit::Kind::FileCell && !pressed_file_.empty() &&
                !drag_out_blocked_) {
                const RowDragIntent intent = ClassifyRowDrag(
                    x - press_x_, y - press_y_, pointer_outside, outside_extra, false);
                if (intent == RowDragIntent::DragOut) {
                    if (TryBeginDragOut()) {
                        return;
                    }
                    // 触摸端不支持 OLE 拖出：本次手势剩余部分回落滚动
                    drag_out_blocked_ = true;
                }
            }
            const float dy = y - press_y_;
            if (std::abs(dy) > island_timing::kDragThresholdDip) {
                if (BeginScrollDrag(y)) {
                    return;
                }
            }
        }
        if (dragging_scroll_) {
            // 滚动中把指针拖出面板并继续外移：转入拖出；
            // 门槛按本次出界之后的额外位移计算，正常滚动不会达到
            if (pressed_hit_.kind == IslandHit::Kind::FileCell && !pressed_file_.empty() &&
                !drag_out_blocked_) {
                const RowDragIntent intent = ClassifyRowDrag(
                    x - press_x_, y - press_y_, pointer_outside, outside_extra, true);
                if (intent == RowDragIntent::DragOut) {
                    if (TryBeginDragOut()) {
                        return;
                    }
                    drag_out_blocked_ = true;
                }
            }
            UpdateScrollDrag(y);
            return;
        }
        const bool inside = ResolveHit(x, y) == pressed_hit_;
        if (inside != press_inside_) {
            press_inside_ = inside;
            Refresh();
        }
        return;
    }
    if (morphing_) {
        return;
    }
    UpdateCursorHover(x, y);

    if (cursor_inside_ && state_ == IslandState::Compact && HasPeekContent() &&
        !peek_suppressed_ && !resume_hover_guard_) {
        // 只有明显位移才重置意图计时：小幅抖动不应无限推迟展开，
        // 明显移动仍会取消计时，保留路过岛面不展开的抑制
        const float dx = x - hover_intent_x_;
        const float dy = y - hover_intent_y_;
        const float threshold = island_timing::kHoverJitterDip;
        const bool moved =
            !hover_intent_valid_ || dx * dx + dy * dy > threshold * threshold;
        if (moved) {
            hover_intent_x_ = x;
            hover_intent_y_ = y;
            hover_intent_valid_ = true;
            hover_enter_armed_ = true;
            SetTimer(hwnd(), kHoverEnterTimer, island_timing::kPeekIntentMs, nullptr);
        }
    }
    // 指针位于胶囊/速览上时立即推进徽记振翅，不等速览意图计时结束
    if (state_ == IslandState::Compact || state_ == IslandState::Peek) {
        // 重新布防悬停巡检：意图或离开消息在切换中丢失时由真实指针位置自愈
        StartHoverAudit();
        StartFrames();
    }
    if (state_ == IslandState::Peek) {
        KillTimer(hwnd(), kHoverEnterTimer);
        hover_enter_armed_ = false;
    }
}

void IslandWindow::OnMouseLeave() {
    if (immersive_suppressed_ || !visible_) {
        top_hot_zone_ = false;
        cursor_inside_ = false;
        hover_intent_valid_ = false;
        hover_inside_since_ = 0.0;
        resume_hover_guard_ = false;
        return;
    }
    // 顶端热区：壳体下滑离开光标不是“用户离开”，保持交互态让速览继续
    if (top_hot_zone_) {
        POINT cursor{};
        GetCursorPos(&cursor);
        RECT window{};
        GetWindowRect(hwnd(), &window);
        if (cursor.y >= 0 && cursor.y <= window.bottom && cursor.x >= window.left &&
            cursor.x < window.right) {
            return;
        }
        top_hot_zone_ = false;
    }
    // 捕获期间也可能收到离开消息，先在事实层面记录指针已不在岛内
    cursor_inside_ = false;
    hover_intent_valid_ = false;
    hover_inside_since_ = 0.0;
    resume_hover_guard_ = false;
    if (pressed_ || dragging_scroll_ || seeking_) {
        return;
    }
    // 指针离岛即解除“关闭后抑制悬停展开”，下次进入可以重新速览
    peek_suppressed_ = false;
    KillTimer(hwnd(), kHoverEnterTimer);
    hover_enter_armed_ = false;
    StopHoverAudit();
    bool changed = false;
    if (hover_id_ != -1 || hover_row_ != -1) {
        hover_id_ = -1;
        hover_row_ = -1;
        hover_.Set(-1);
        changed = true;
    }
    if (changed) {
        StartFrames();
        Refresh();
    }
    if (state_ == IslandState::Peek && !morphing_ && !hover_leave_armed_) {
        hover_leave_armed_ = true;
        SetTimer(hwnd(), kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
    }
    // 指针离开从此刻起算闲置：离开即视为最后一次交互
    idle_from_ = AnimationClockSeconds();
}

void IslandWindow::OnMouseWheel(POINT point, int delta) {
    if (presence() != Presence::Shown || !visible_ || immersive_suppressed_ ||
        state_ != IslandState::Expanded || morphing_ || dragging_scroll_ || pressed_ ||
        seeking_ || drag_out_active_) {
        return;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandLayout layout = CurrentLayout();
    if (!PointIn(layout.list, x, y)) {
        return;
    }
    const float max_scroll = MaxScrollFor(tab_);
    if (max_scroll <= 0.5f) {
        return;
    }
    // 网格页按整行步进；细粒度滚轮增量保持比例且不吸附，
    // 否则小于一格阈值的触控板滚动会被 round 吞掉而无法滚动
    const float grid_step = GridScrollStep(tab_);
    const float wheel_step = grid_step > 0.0f ? grid_step : 64.0f;
    float* target = ScrollTarget(tab_);
    *target = std::clamp(*target - static_cast<float>(delta) / 120.0f * wheel_step, 0.0f,
                         max_scroll);
    if (grid_step > 0.0f && std::abs(delta) >= 120) {
        *target = SnapScrollToRow(*target, grid_step, max_scroll);
    }
    scroll_velocity_ = 0.0f;
    if (!AnimationsEnabled()) {
        // 减少动效：滚轮直接落到目标位置，不做平滑追赶
        *ScrollValue(tab_) = *target;
        Refresh();
        return;
    }
    StartFrames();
    UpdateCursorHover(x, y);
}

void IslandWindow::OnRightClick(POINT point) {
    if (!visible_ || immersive_suppressed_ || morphing_ || presence() != Presence::Shown ||
        drag_out_active_) {
        return;
    }
    if (state_ == IslandState::Expanded) {
        // 截图、剪贴板与暂存页的卡片、格子与内容表面打开操作面板；
        // 媒体页与壳层留白保持右键收起
        if (!OpenContextMenu(point)) {
            CloseContextMenu();
            Dismiss();
        }
    } else if (state_ == IslandState::Peek) {
        SetState(IslandState::Compact);
    }
}

void IslandWindow::OnCaptureChanged() {
    if (immersive_suppressed_ || !visible_) {
        seeking_ = false;
        pressed_ = false;
        press_inside_ = false;
        pressed_hit_ = {};
        pressed_file_.clear();
        dragging_scroll_ = false;
        scroll_velocity_ = 0.0f;
        return;
    }
    if (seeking_) {
        seeking_ = false;
        Refresh();
    }
    if (pressed_ || dragging_scroll_) {
        pressed_ = false;
        press_inside_ = false;
        pressed_hit_ = {};
        pressed_file_.clear();
        dragging_scroll_ = false;
        scroll_velocity_ = 0.0f;
        Refresh();
    }
    ArmPeekLeaveIfPointerOutside();
    idle_from_ = AnimationClockSeconds();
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
        hover_enter_armed_ = false;
        if (cursor_inside_ && state_ == IslandState::Compact && !morphing_ &&
            !peek_suppressed_ && !resume_hover_guard_ && HasPeekContent() &&
            presence() == Presence::Shown) {
            SetState(IslandState::Peek);
        }
        return;
    }
    if (timer_id == kHoverLeaveTimer) {
        hover_leave_armed_ = false;
        if (!cursor_inside_ && state_ == IslandState::Peek && !morphing_ && !pressed_) {
            SetState(IslandState::Compact);
        }
        return;
    }
    if (timer_id == kHoverAuditTimer) {
        if (state_ != IslandState::Compact && state_ != IslandState::Peek) {
            StopHoverAudit();
            return;
        }
        if (presence() == Presence::Hidden || presence() == Presence::Leaving) {
            StopHoverAudit();
            return;
        }
        if (presence() != Presence::Shown) {
            // 入场完成后再判定；巡检保留，接住呈现切换期间被吞掉的展开意图
            return;
        }
        if (morphing_ || pressed_ || seeking_ || dragging_scroll_) {
            return;
        }
        POINT cursor{};
        GetCursorPos(&cursor);
        RECT rect{};
        GetWindowRect(hwnd(), &rect);
        const bool inside = PtInRect(&rect, cursor) != FALSE;
        if (state_ == IslandState::Peek) {
            if (inside) {
                cursor_inside_ = true;
                return;
            }
            // 窗口形变可能让系统漏发 WM_MOUSELEAVE，以真实指针位置为准补发离开处理，
            // 并复位一次性跟踪位，保证下一次进入后离开仍能正常通知
            ResetMouseTracking();
            OnMouseLeave();
            if (state_ == IslandState::Peek && !hover_leave_armed_) {
                hover_leave_armed_ = true;
                SetTimer(hwnd(), kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
            }
            return;
        }
        // 胶囊态：兜住离开消息丢失后的抑制残留，以及形变/呈现切换吞掉的展开意图
        if (!inside) {
            resume_hover_guard_ = false;
        }
        if (resume_hover_guard_) {
            cursor_inside_ = inside;
            return;
        }
        if (!inside) {
            ResetMouseTracking();
            if (cursor_inside_) {
                OnMouseLeave();
            } else {
                // 系统漏发离开时抑制标记会永久为真，导致再次悬浮永远不展开
                peek_suppressed_ = false;
            }
            StopHoverAudit();
            return;
        }
        cursor_inside_ = true;
        const double now = AnimationClockSeconds();
        if (hover_inside_since_ <= 0.0) {
            hover_inside_since_ = now;
        }
        const bool long_hover =
            now - hover_inside_since_ >=
            static_cast<double>(island_timing::kHoverMaxDwellMs) / 1000.0;
        if (!peek_suppressed_ && !resume_hover_guard_ && HasPeekContent() &&
            (long_hover || !hover_enter_armed_)) {
            if (long_hover) {
                // 持续在岛内移动超过兜底时长：直接进入速览，避免抖动无限推迟
                SetState(IslandState::Peek);
            } else {
                // 意图计时一旦被切换吞掉不会自行恢复，这里按真实悬停重新布防
                hover_intent_x_ = cursor_x_;
                hover_intent_y_ = cursor_y_;
                hover_intent_valid_ = true;
                hover_enter_armed_ = true;
                SetTimer(hwnd(), kHoverEnterTimer, island_timing::kPeekIntentMs, nullptr);
            }
        }
        return;
    }
    if (timer_id == kClickAwayTimer) {
        // 钩子无法安装时的回退轮询：周期采样按键状态，补上外部点击
        PollClickAway();
        return;
    }
    if (timer_id == kTimelineTimer) {
        // 信号提示覆盖常驻内容时不重新布防/重绘，等相位结束再恢复
        if (!SignalCoversResidentContent() && dock_hidden_ < 0.999f) {
            Refresh();
        }
        return;
    }
    if (timer_id == kFilePollTimer) {
        PollFileStatus();
        return;
    }
    if (timer_id == kFeedbackTimer) {
        const double now = AnimationClockSeconds();
        bool changed = false;
        if (copied_id_ != 0 && now >= copied_until_) {
            copied_id_ = 0;
            changed = true;
        }
        if (copied_shot_id_ != 0 && now >= copied_shot_until_) {
            copied_shot_id_ = 0;
            changed = true;
        }
        if (pending_seek_seconds_ >= 0.0 && now >= pending_seek_until_) {
            pending_seek_seconds_ = -1.0;
            changed = true;
        }
        // 播放键乐观状态到期仍未见匹配快照：放弃假设，回到真实播放态
        if (optimistic_active_ && now >= optimistic_until_) {
            optimistic_active_ = false;
            UpdateTimelineTimer();
            changed = true;
        }
        if (changed) {
            Refresh();
        }
        AdvanceSignalDeadline(now);
        // 截止时间统一由 ArmFeedbackTimer 计算，避免多处各自推进同一枚定时器
        ArmFeedbackTimer();
        return;
    }
}

}  // namespace gw
