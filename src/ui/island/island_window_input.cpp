// 灵动岛输入职责：命中解析、按下与释放语义、拖动滚动、光标悬停与窗口定时器。
// 该层不执行媒体、剪贴板或暂存动作，也不参与绘制。
#include "ui/island/island_window.h"

#include "platform/win_util.h"
#include "ui/core/frame_clock.h"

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
    input.hover_row = hover_row_;
    input.scroll = scroll_[static_cast<int>(tab_)];
    input.screenshot_open = tab_ == IslandTab::Screenshots && shot_open_id_ != 0;
    const MediaSnapshot* snapshot = MediaNow();
    if (snapshot != nullptr) {
        input.media_available = snapshot->available;
        input.media_can_toggle = snapshot->can_toggle;
        input.media_can_previous = snapshot->can_previous;
        input.media_can_next = snapshot->can_next;
        input.media_can_seek = snapshot->can_seek;
    }
    return HitTestIsland(input);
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
    if (!visible_ || morphing_) {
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
    if (!visible_ || presence() != Presence::Shown) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width = static_cast<float>(final_rect().right - final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, metrics_.radius, x, y);
}

bool IslandWindow::IsInteractive(POINT client) const {
    if (!visible_ || morphing_) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return ResolveHit(x, y).actionable();
}

void IslandWindow::UpdateCursorHover(float x, float y) {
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
            case IslandHit::Kind::Clear:
                next_id = 20 + static_cast<int>(tab_);
                break;
            case IslandHit::Kind::ClipboardRow:
                next_id = 100 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::ClipboardRemove:
                next_id = 500 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::ScreenshotRow:
                next_id = 800 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::ScreenshotCopy:
                next_id = 900 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::ScreenshotRemove:
                next_id = 1000 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::ScreenshotPreviewCopy:
            case IslandHit::Kind::ScreenshotPreviewOpen:
            case IslandHit::Kind::ScreenshotPreviewReveal:
            case IslandHit::Kind::ScreenshotPreviewRemove:
                next_id = 30 + hit.index;
                break;
            case IslandHit::Kind::FileRow:
                next_id = 200 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::FileShow:
                next_id = 300 + hit.index;
                next_row = hit.index;
                break;
            case IslandHit::Kind::FileRemove:
                next_id = 400 + hit.index;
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
    if (hover_audit_armed_ || hwnd() == nullptr) {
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
    if (!visible_ || presence() != Presence::Shown || state_ != IslandState::Peek ||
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

void IslandWindow::BeginPress(const IslandHit& hit, float y) {
    pressed_ = true;
    press_inside_ = true;
    pressed_hit_ = hit;
    press_y_ = y;
    press_scroll_ = *ScrollValue(tab_);
    // 按下瞬间冻结平滑滚动，拖动位移必须从当前实际位置起算
    *ScrollTarget(tab_) = press_scroll_;
    dragging_scroll_ = false;
    scroll_velocity_ = 0.0f;
    drag_last_y_ = y;
    drag_last_ms_ = AnimationClockSeconds();
    SetCapture(hwnd());
    if (hit.kind == IslandHit::Kind::Expand) {
        // 胶囊按下即振翅，与任务栏徽记共用同一条点击脉冲曲线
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
    if (tab_ == IslandTab::Media ||
        (tab_ == IslandTab::Screenshots && shot_open_id_ != 0) ||
        MaxScrollFor(tab_) <= 0.5f) {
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
    if (presence() != Presence::Shown || !visible_) {
        return;
    }
    if (morphing_) {
        // 胶囊正在长成速览时用户已经点击：直接把这次点击当成展开意图，
        // 不让 320ms 的速览动画吞掉第一次点击
        if (to_state_ == IslandState::Peek) {
            SetState(IslandState::Expanded);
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
    if (hit.kind == IslandHit::Kind::ScreenshotPreview &&
        AnimationClockSeconds() - shot_opened_at_ < island_timing::kPreviewOpenGuardSeconds) {
        // 双击打开预览时第二次按下会落在预览表面：保护窗口内不把它当成返回意图
        return;
    }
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
    if (hit.kind == IslandHit::Kind::Blank) {
        // 空白区按下先给反馈，释放仍落在空白才关闭，拖动到面板外不会误关
        BeginPress(hit, y);
        return;
    }
    if (!hit.actionable() && !hit.scrollable()) {
        return;
    }
    BeginPress(hit, y);
}

bool IslandWindow::OnLeftButtonUp(POINT point) {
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
    const bool same = hit == pressed_hit_;
    const IslandHit action = pressed_hit_;
    pressed_ = false;
    pressed_hit_ = {};
    press_inside_ = false;
    if (GetCapture() == hwnd()) {
        ReleaseCapture();
    }
    const bool dismiss = action.kind == IslandHit::Kind::Blank ||
                         action.kind == IslandHit::Kind::ListSurface;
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

void IslandWindow::OnLeftButtonDoubleClick(POINT point) {
    if (presence() != Presence::Shown || state_ != IslandState::Expanded ||
        tab_ != IslandTab::Files || morphing_) {
        return;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandHit hit = ResolveHit(x, y);
    if (hit.kind != IslandHit::Kind::FileRow || !hit.enabled) {
        return;
    }
    const auto& files = staging_.items();
    if (hit.index < 0 || hit.index >= static_cast<int>(files.size()) || !actions_.open_path) {
        return;
    }
    actions_.open_path(files[static_cast<size_t>(hit.index)]);
}

void IslandWindow::OnMouseMove(POINT point) {
    if (presence() != Presence::Shown) {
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
            const float dy = y - press_y_;
            if (std::abs(dy) > island_timing::kDragThresholdDip) {
                if (BeginScrollDrag(y)) {
                    return;
                }
            }
        }
        if (dragging_scroll_) {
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
        !peek_suppressed_) {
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
    if (presence() != Presence::Shown || state_ != IslandState::Expanded || morphing_ ||
        dragging_scroll_ || pressed_ || seeking_ ||
        (tab_ == IslandTab::Screenshots && shot_open_id_ != 0)) {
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
    float* target = ScrollTarget(tab_);
    *target = std::clamp(*target - static_cast<float>(delta) / 120.0f * 64.0f, 0.0f,
                         max_scroll);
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

void IslandWindow::OnRightClick(POINT) {
    if (!visible_ || morphing_ || presence() != Presence::Shown) {
        return;
    }
    if (state_ == IslandState::Expanded) {
        Dismiss();
    } else if (state_ == IslandState::Peek) {
        SetState(IslandState::Compact);
    }
}

void IslandWindow::OnCaptureChanged() {
    if (seeking_) {
        seeking_ = false;
        Refresh();
    }
    if (pressed_ || dragging_scroll_) {
        pressed_ = false;
        press_inside_ = false;
        pressed_hit_ = {};
        dragging_scroll_ = false;
        scroll_velocity_ = 0.0f;
        Refresh();
    }
    ArmPeekLeaveIfPointerOutside();
    idle_from_ = AnimationClockSeconds();
}

void IslandWindow::OnTimer(UINT timer_id) {
    if (timer_id == kHoverEnterTimer) {
        hover_enter_armed_ = false;
        if (cursor_inside_ && state_ == IslandState::Compact && !morphing_ &&
            !peek_suppressed_ && HasPeekContent() && presence() == Presence::Shown) {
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
        if (!peek_suppressed_ && HasPeekContent() &&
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
    if (timer_id == kOutsideTimer) {
        if (state_ != IslandState::Expanded) {
            UpdateOutsideWatch(false);
            return;
        }
        if (seeking_ || drop_active_ || pressed_ || dragging_scroll_) {
            // 拖动进度或文件过程中不把按住操作误判为外部点击
            outside_button_down_ = true;
            outside_press_outside_ = false;
            return;
        }
        const bool left = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        const bool right = (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;
        const bool down = left || right;
        POINT cursor{};
        GetCursorPos(&cursor);
        RECT rect{};
        GetWindowRect(hwnd(), &rect);
        if (down && !outside_button_down_) {
            outside_press_outside_ = !PtInRect(&rect, cursor);
        }
        if (!down && outside_button_down_ && outside_press_outside_ &&
            !PtInRect(&rect, cursor)) {
            Dismiss();
        }
        if (!down) {
            outside_press_outside_ = false;
        }
        outside_button_down_ = down;
        return;
    }
    if (timer_id == kTimelineTimer) {
        // 壳体已收进顶端边缘时不再逐秒重绘不可见内容
        if (dock_hidden_ < 0.999f) {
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
        // 移除确认过期：按钮从「确认」回到「移除」，必须重绘一次
        if (confirm_remove_id_ != 0 && now >= confirm_remove_until_) {
            confirm_remove_id_ = 0;
            confirm_remove_until_ = 0.0;
            changed = true;
        }
        if (confirm_shot_id_ != 0 && now >= confirm_shot_until_) {
            confirm_shot_id_ = 0;
            confirm_shot_until_ = 0.0;
            changed = true;
        }
        if (changed) {
            Refresh();
        }
        // 截止时间统一由 ArmFeedbackTimer 计算，避免多处各自推进同一枚定时器
        ArmFeedbackTimer();
        return;
    }
}

}  // namespace gw
