// 灵动岛输入职责：命中解析、按下与释放语义、拖动滚动、光标悬停与窗口定时器。
// 该层不执行媒体、剪贴板或暂存动作，也不参与绘制。
#include "ui/island/island_input.h"
#include "ui/island/island_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/island/island_click_away.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

bool PointIn(const RectF& rect, float x, float y) {
    return x >= rect.left && x <= rect.right && y >= rect.top && y <= rect.bottom;
}

}  // namespace

void IslandInput::ClearInteraction() {
    const bool captured = GetCapture() == owner_.hwnd();
    owner_.pressed_ = false;
    owner_.pressed_hit_ = {};
    owner_.press_inside_ = false;
    owner_.pressed_file_.clear();
    owner_.drag_out_blocked_ = false;
    owner_.outside_seen_ = false;
    owner_.dragging_scroll_ = false;
    owner_.seeking_ = false;
    owner_.scroll_velocity_ = 0.0f;
    owner_.hover_enter_armed_ = false;
    owner_.hover_leave_armed_ = false;
    owner_.hover_id_ = -1;
    owner_.hover_row_ = -1;
    owner_.hover_.Set(-1);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
    KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
    if (captured) {
        ReleaseCapture();
    }
}

IslandHit IslandInput::ResolveHit(float x, float y) const {
    IslandHitInput input;
    input.state = owner_.state_;
    input.tab = owner_.tab_;
    input.x = x;
    input.y = y;
    input.clipboard_count = static_cast<int>(owner_.clipboard_.entries().size());
    input.file_count = static_cast<int>(owner_.staging_.items().size());
    input.screenshot_count = static_cast<int>(owner_.screenshots_.entries().size());
    input.scroll = owner_.scroll_[static_cast<int>(owner_.tab_)];
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    if (snapshot != nullptr) {
        input.media_available = snapshot->available;
        input.media_can_toggle = snapshot->can_toggle;
        input.media_can_previous = snapshot->can_previous;
        input.media_can_next = snapshot->can_next;
        input.media_can_seek = snapshot->can_seek;
    }
    IslandHit hit = HitTestIsland(input);
    if (hit.kind == IslandHit::Kind::None && owner_.state_ == IslandState::Expanded &&
        owner_.input_.ExpandedSurfaceContains(x, y)) {
        // 展开面板独占整个窗口矩形：圆角外的透明衬边属于壳层留白，
        // 点击它必须关闭面板，不能穿透到桌面形成无法关闭的死区
        hit.kind = IslandHit::Kind::ShellBlank;
        hit.enabled = false;
    }
    return hit;
}

bool IslandInput::ExpandedSurfaceContains(float x, float y) const {
    const float unit = static_cast<float>(owner_.dpi());
    const float width =
        static_cast<float>(owner_.final_rect().right - owner_.final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(owner_.final_rect().bottom - owner_.final_rect().top) * 96.0f / unit;
    return x >= 0.0f && y >= 0.0f && x <= width && y <= height;
}

bool IslandInput::IsPressed(const IslandHit& hit) const {
    return owner_.pressed_ && owner_.press_inside_ && owner_.pressed_hit_ == hit;
}

bool IslandInput::HasPeekContent() const {
    const MediaSnapshot* snapshot = owner_.content_controller_.MediaNow();
    return (snapshot != nullptr && snapshot->available) || !owner_.staging_.items().empty() ||
           !owner_.clipboard_.entries().empty() || !owner_.screenshots_.entries().empty();
}

bool IslandInput::IsBlocked(POINT client) const {
    if (!owner_.visible_ || owner_.immersive_suppressed_ || owner_.morphing_) {
        return false;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const IslandHit hit = owner_.input_.ResolveHit(x, y);
    const bool control = hit.kind == IslandHit::Kind::Play ||
                         hit.kind == IslandHit::Kind::Previous ||
                         hit.kind == IslandHit::Kind::Next ||
                         hit.kind == IslandHit::Kind::Progress;
    return control && !hit.enabled;
}

bool IslandInput::HitTest(POINT client) const {
    // 可见即可命中：形变期间的点击由各输入处理器内部忽略，
    // 不能整窗返回 HTTRANSPARENT，否则点击会穿透到下方窗口并误触
    if (!owner_.visible_ || owner_.immersive_suppressed_ || owner_.presence() != IslandWindow::Presence::Shown) {
        return false;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    if (owner_.state_ == IslandState::Expanded) {
        // 展开面板独占整个窗口矩形：圆角之外的透明衬边也属于面板表面，
        // 命中它才能按壳层留白关闭，不会穿透到桌面
        return owner_.input_.ExpandedSurfaceContains(x, y);
    }
    const float width = static_cast<float>(owner_.final_rect().right - owner_.final_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(owner_.final_rect().bottom - owner_.final_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, owner_.metrics_.radius, x, y);
}

bool IslandInput::IsInteractive(POINT client) const {
    if (!owner_.visible_ || owner_.immersive_suppressed_ || owner_.morphing_) {
        return false;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return owner_.input_.ResolveHit(x, y).actionable();
}

bool IslandInput::OverrideCursor(POINT, LPCWSTR& cursor) const {
    if (!owner_.drag_out_active_) {
        return false;
    }
    // 拖拽期间光标保持普通箭头：不因经过岛内可交互控件而切换手型或禁止光标
    cursor = IDC_ARROW;
    return true;
}

bool IslandInput::DefersRender() const {
    // 拖出会话在 OLE 模态循环内执行：禁止重入同步绘制，收尾后统一补绘
    return owner_.drag_out_active_;
}

void IslandInput::UpdateCursorHover(float x, float y) {
    if (!owner_.state_machine_.IsSurfaceActive()) {
        return;
    }
    const IslandHit hit = owner_.input_.ResolveHit(x, y);
    int next_id = -1;
    int next_row = -1;
    if (owner_.state_ == IslandState::Peek) {
        next_id = hit.kind == IslandHit::Kind::PeekPlay ? 11 : -1;
    } else if (owner_.state_ == IslandState::Expanded) {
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
    if (next_id != owner_.hover_id_) {
        owner_.hover_id_ = next_id;
        owner_.hover_.Set(next_id);
        changed = true;
    }
    if (next_row != owner_.hover_row_) {
        owner_.hover_row_ = next_row;
        changed = true;
    }
    if (changed) {
        owner_.StartFrames();
        owner_.Refresh();
    }
}

void IslandInput::StartHoverAudit() {
    if (!owner_.state_machine_.IsSurfaceActive() || owner_.hover_audit_armed_ || owner_.hwnd() == nullptr) {
        return;
    }
    if (SetTimer(owner_.hwnd(), IslandWindow::kHoverAuditTimer, island_timing::kHoverAuditMs, nullptr) != 0) {
        owner_.hover_audit_armed_ = true;
    }
}

void IslandInput::StopHoverAudit() {
    if (!owner_.hover_audit_armed_) {
        return;
    }
    owner_.hover_audit_armed_ = false;
    if (owner_.hwnd() != nullptr) {
        KillTimer(owner_.hwnd(), IslandWindow::kHoverAuditTimer);
    }
}

void IslandInput::ArmPeekLeaveIfPointerOutside() {
    if (!owner_.state_machine_.IsSurfaceActive() || owner_.presence() != IslandWindow::Presence::Shown || owner_.state_ != IslandState::Peek ||
        owner_.morphing_ || owner_.pressed_ || owner_.seeking_ || owner_.dragging_scroll_ || owner_.hover_leave_armed_) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT rect{};
    GetWindowRect(owner_.hwnd(), &rect);
    if (PtInRect(&rect, cursor)) {
        return;
    }
    // 按下后才移出窗口时 OnMouseLeave 会被捕获期间的状态拦下，
    // 释放后必须补一次离开判定，否则速览会一直停留
    owner_.hover_leave_armed_ = true;
    SetTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
}

void IslandInput::BeginPress(const IslandHit& hit, float x, float y) {
    owner_.pressed_ = true;
    owner_.press_inside_ = true;
    owner_.pressed_hit_ = hit;
    owner_.press_x_ = x;
    owner_.press_y_ = y;
    owner_.press_scroll_ = *owner_.geometry_.ScrollValue(owner_.tab_);
    // 每次按下都是新手势：上一次的拖出否决与出界起点不得残留
    owner_.drag_out_blocked_ = false;
    owner_.outside_seen_ = false;
    owner_.pressed_file_.clear();
    if (hit.kind == IslandHit::Kind::FileCell && hit.index >= 0 &&
        hit.index < static_cast<int>(owner_.staging_.items().size())) {
        // 按下瞬间快照路径：拖出只依赖快照，行集合变化不会让目标错位
        owner_.pressed_file_ = owner_.staging_.items()[static_cast<size_t>(hit.index)];
    }
    // 按下瞬间冻结平滑滚动，拖动位移必须从当前实际位置起算
    *owner_.geometry_.ScrollTarget(owner_.tab_) = owner_.press_scroll_;
    owner_.dragging_scroll_ = false;
    owner_.scroll_velocity_ = 0.0f;
    owner_.drag_last_y_ = y;
    owner_.drag_last_ms_ = AnimationClockSeconds();
    SetCapture(owner_.hwnd());
    const bool logo_tab_press =
        owner_.state_ == IslandState::Expanded && hit.kind == IslandHit::Kind::Tab &&
        hit.index == static_cast<int>(IslandTab::Media);
    if (hit.kind == IslandHit::Kind::Expand || logo_tab_press) {
        // 胶囊与展开面板品牌页签按下即振翅，与任务栏徽记共用同一条点击脉冲曲线
        owner_.logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse);
    }
    owner_.StartFrames();
    owner_.Refresh();
}

void IslandInput::CancelPress() {
    const bool had_press = owner_.pressed_ || owner_.dragging_scroll_;
    owner_.pressed_ = false;
    owner_.press_inside_ = false;
    owner_.pressed_hit_ = {};
    owner_.pressed_file_.clear();
    owner_.dragging_scroll_ = false;
    if (had_press && GetCapture() == owner_.hwnd()) {
        ReleaseCapture();
    }
}

void IslandInput::CancelSeek() {
    if (!owner_.seeking_) {
        return;
    }
    owner_.seeking_ = false;
    if (GetCapture() == owner_.hwnd()) {
        ReleaseCapture();
    }
    owner_.Refresh();
}

bool IslandInput::BeginScrollDrag(float y) {
    if (owner_.tab_ == IslandTab::Media || owner_.geometry_.MaxScrollFor(owner_.tab_) <= 0.5f) {
        return false;
    }
    owner_.dragging_scroll_ = true;
    owner_.press_inside_ = false;
    owner_.hover_id_ = -1;
    owner_.hover_row_ = -1;
    owner_.hover_.Set(-1);
    owner_.drag_last_y_ = y;
    owner_.drag_last_ms_ = AnimationClockSeconds();
    owner_.scroll_velocity_ = 0.0f;
    owner_.Refresh();
    return true;
}

void IslandInput::UpdateScrollDrag(float y) {
    float* value = owner_.geometry_.ScrollValue(owner_.tab_);
    float* target = owner_.geometry_.ScrollTarget(owner_.tab_);
    const float max_scroll = owner_.geometry_.MaxScrollFor(owner_.tab_);
    *value = std::clamp(owner_.press_scroll_ - (y - owner_.press_y_), 0.0f, max_scroll);
    *target = *value;
    const double now = AnimationClockSeconds();
    const double elapsed = now - owner_.drag_last_ms_;
    if (elapsed > 0.0005) {
        const float delta = y - owner_.drag_last_y_;
        owner_.scroll_velocity_ = std::clamp(-delta / static_cast<float>(elapsed), -2400.0f, 2400.0f);
    }
    owner_.drag_last_y_ = y;
    owner_.drag_last_ms_ = now;
    owner_.Refresh();
}

void IslandInput::EndScrollDrag() {
    const double now = AnimationClockSeconds();
    // 松手前已停顿，不应把停顿前残留的速度当成抛掷
    if (now - owner_.drag_last_ms_ > 0.08) {
        owner_.scroll_velocity_ = 0.0f;
    }
    if (std::abs(owner_.scroll_velocity_) < 80.0f) {
        owner_.scroll_velocity_ = 0.0f;
    }
    // 停顿松手即落位：网格页把目标对齐到整行；有惯性时由惯性停止点收尾
    const float grid_step = owner_.geometry_.GridScrollStep(owner_.tab_);
    if (grid_step > 0.0f) {
        float* target = owner_.geometry_.ScrollTarget(owner_.tab_);
        *target = SnapScrollToRow(*target, grid_step, owner_.geometry_.MaxScrollFor(owner_.tab_));
    }
    owner_.dragging_scroll_ = false;
    owner_.pressed_ = false;
    owner_.press_inside_ = false;
    owner_.pressed_hit_ = {};
    if (GetCapture() == owner_.hwnd()) {
        ReleaseCapture();
    }
    if (owner_.cursor_inside_) {
        owner_.input_.UpdateCursorHover(owner_.cursor_x_, owner_.cursor_y_);
    }
    owner_.StartFrames();
    owner_.Refresh();
}

void IslandInput::OnLeftButtonDown(POINT point) {
    if (owner_.presence() != IslandWindow::Presence::Shown || !owner_.visible_ || owner_.immersive_suppressed_) {
        return;
    }
    // 拖出期间 OLE 模态循环可能重入分发本窗口消息：不接受新的按下
    if (owner_.drag_out_active_) {
        return;
    }
    // 右键面板打开时，岛内第一次左键只负责收起面板，不触发卡片动作
    if (owner_.menu_controller_.ContextMenuOpen()) {
        owner_.menu_controller_.CloseContextMenu();
        return;
    }
    if (owner_.morphing_) {
        // 胶囊正在长成速览时用户已经点击：直接把这次点击当成展开意图，
        // 不让 320ms 的速览动画吞掉第一次点击
        if (owner_.to_state_ == IslandState::Peek) {
            owner_.state_machine_.SetState(IslandState::Expanded);
        } else if (owner_.to_state_ == IslandState::Expanded) {
            // 展开形变途中点击壳层留白仍是一次关闭意图：
            // 紧跟展开之后的点击不能被形变时长吞掉
            const float unit = static_cast<float>(owner_.dpi());
            const float x = static_cast<float>(point.x) * 96.0f / unit;
            const float y = static_cast<float>(point.y) * 96.0f / unit;
            const IslandHit hit = owner_.input_.ResolveHit(x, y);
            if (IsDismissSurface(hit.kind)) {
                // 形变途中控件不可用，只有落在壳层留白上的点击才算关闭意图；
                // 内容表面保持惰性，避免面板刚长出来就被误关
                owner_.cursor_x_ = x;
                owner_.cursor_y_ = y;
                owner_.cursor_inside_ = true;
                owner_.input_.BeginPress(hit, x, y);
            }
        }
        return;
    }
    // 收起状态下点击顶端边缘条：先立即唤出完整壳体，再执行原本的命中动作
    owner_.state_machine_.RevealFromTop();
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    owner_.cursor_x_ = x;
    owner_.cursor_y_ = y;
    owner_.cursor_inside_ = true;

    const IslandHit hit = owner_.input_.ResolveHit(x, y);
    if (hit.kind == IslandHit::Kind::Progress) {
        if (!hit.enabled) {
            return;
        }
        owner_.seeking_ = true;
        *owner_.geometry_.ScrollTarget(owner_.tab_) = *owner_.geometry_.ScrollValue(owner_.tab_);
        owner_.scroll_velocity_ = 0.0f;
        const IslandLayout layout = owner_.geometry_.CurrentLayout();
        owner_.seek_fraction_ = std::clamp(
            (x - layout.progress_track.left) /
                std::max(1.0f, layout.progress_track.width()),
            0.0f, 1.0f);
        SetCapture(owner_.hwnd());
        owner_.Refresh();
        return;
    }
    if (hit.kind == IslandHit::Kind::ShellBlank) {
        // 壳层留白按下先给反馈，释放仍落在留白才关闭，拖动到面板外不会误关
        owner_.input_.BeginPress(hit, x, y);
        return;
    }
    if (!hit.actionable() && !hit.scrollable()) {
        return;
    }
    owner_.input_.BeginPress(hit, x, y);
}

bool IslandInput::OnLeftButtonUp(POINT point) {
    // 拖出会话期间释放属于 OLE 拖拽循环，不能当成一次点击收尾
    if (owner_.drag_out_active_) {
        return true;
    }
    if (owner_.immersive_suppressed_ || !owner_.visible_) {
        return true;
    }
    if (owner_.seeking_) {
        owner_.seeking_ = false;
        const double duration = owner_.content_controller_.DisplayDuration();
        if (GetCapture() == owner_.hwnd()) {
            ReleaseCapture();
        }
        const double target = owner_.seek_fraction_ * duration;
        if (owner_.media_.Seek(target)) {
            // 快照回读前先按目标位置绘制，进度条不回跳
            owner_.pending_seek_seconds_ = target;
            owner_.pending_seek_until_ = AnimationClockSeconds() + 1.2;
            owner_.feedback_.StartFeedbackTimer(1200);
        } else {
            // 系统未接受跳转：进度条保持真实位置，并明确提示失败
            owner_.pending_seek_seconds_ = -1.0;
            owner_.feedback_.ShowToast(L"跳转失败", false);
        }
        owner_.Refresh();
        return true;
    }
    if (owner_.dragging_scroll_) {
        owner_.input_.EndScrollDrag();
        return true;
    }
    if (!owner_.pressed_) {
        return false;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandHit hit = owner_.input_.ResolveHit(x, y);
    const IslandHit action = owner_.pressed_hit_;
    // 只有按下与释放都落在壳层留白才关闭；其间移到内容表面即取消这次关闭
    const bool dismiss = IsDismissSurface(action.kind);
    const bool same = hit == action || (dismiss && IsDismissSurface(hit.kind));
    owner_.pressed_ = false;
    owner_.pressed_hit_ = {};
    owner_.press_inside_ = false;
    if (GetCapture() == owner_.hwnd()) {
        ReleaseCapture();
    }
    if (same && (action.actionable() || dismiss)) {
        owner_.content_controller_.ActivateHit(action);
    } else {
        owner_.Refresh();
    }
    owner_.input_.ArmPeekLeaveIfPointerOutside();
    // 动作完成后空闲从此刻起算，避免刚点完就立刻收起
    owner_.idle_from_ = AnimationClockSeconds();
    return true;
}

void IslandInput::OnMouseMove(POINT point) {
    if (owner_.presence() != IslandWindow::Presence::Shown || !owner_.visible_ || owner_.immersive_suppressed_) {
        return;
    }
    // 拖出期间 OLE 模态循环可能重入分发本窗口消息：
    // 此时指针属于系统拖拽，不接受新的悬停与手势输入
    if (owner_.drag_out_active_) {
        return;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    owner_.cursor_x_ = x;
    owner_.cursor_y_ = y;
    // 捕获期间窗口仍会收到窗口外的移动坐标，指针是否在岛内必须以客户区判定，
    // 否则拖出窗口后 cursor_inside_ 会一直为真，影响关闭后的悬停抑制
    RECT client{};
    GetClientRect(owner_.hwnd(), &client);
    const bool was_inside = owner_.cursor_inside_;
    owner_.cursor_inside_ =
        point.x >= 0 && point.y >= 0 && point.x < client.right && point.y < client.bottom;
    // 出界判定取原始客户区结果：cursor_inside_ 会被顶端热区分支按屏幕矩形放宽，
    // 拖出手势必须按真实的"离开面板"判定
    const bool pointer_outside = !owner_.cursor_inside_;
    if (pointer_outside) {
        // 指针真实离窗即解除恢复悬停守卫，下一次进入才允许速览
        owner_.resume_hover_guard_ = false;
    }
    float outside_extra = 0.0f;
    if (pointer_outside) {
        if (!owner_.outside_seen_) {
            // 每次出界都重新记录起点：回内再出界的外移距离按本次出界起算
            owner_.outside_seen_ = true;
            owner_.outside_origin_x_ = x;
            owner_.outside_origin_y_ = y;
        } else {
            const float ox = x - owner_.outside_origin_x_;
            const float oy = y - owner_.outside_origin_y_;
            outside_extra = std::sqrt(ox * ox + oy * oy);
        }
    } else {
        owner_.outside_seen_ = false;
    }
    // 光标落在顶端边缘条上：进入顶端热区，唤出过程中保持在交互态
    if (owner_.cursor_inside_ && owner_.dock_hidden_ > 0.5f) {
        owner_.top_hot_zone_ = true;
    }
    if (!owner_.cursor_inside_ && owner_.top_hot_zone_) {
        // 壳体下滑后光标会停在壳体上方：热区内仍算“在岛上”，
        // 否则刚唤出就被判为离开，悬停速览永远不会触发
        POINT screen = point;
        ClientToScreen(owner_.hwnd(), &screen);
        RECT window{};
        GetWindowRect(owner_.hwnd(), &window);
        owner_.cursor_inside_ = screen.y >= 0 && screen.y <= window.bottom &&
                         screen.x >= window.left && screen.x < window.right;
    }
    if (!owner_.cursor_inside_) {
        // 指针已离开：下一次进入必须从新的锚点与新的悬停起点计时
        owner_.hover_intent_valid_ = false;
        owner_.hover_inside_since_ = 0.0;
    } else if (!was_inside) {
        owner_.hover_inside_since_ = AnimationClockSeconds();
    }
    if (owner_.cursor_inside_ && owner_.signal_phase_ != SignalPhase::Idle) {
        // 真实鼠标进入胶囊视为用户交互：唤醒后不再自动回隐
        owner_.signal_interacted_ = true;
    }
    if (owner_.cursor_inside_) {
        // 指针进入壳体即开始/延续交互：重置闲置起点，并在收起状态下立即唤出
        owner_.idle_from_ = AnimationClockSeconds();
        owner_.state_machine_.RevealFromTop();
    }
    if (owner_.cursor_inside_) {
        // 只有指针确实在岛内才撤销离开计时；捕获期间窗口外的移动不能取消收起
        KillTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer);
        owner_.hover_leave_armed_ = false;
    }

    if (owner_.seeking_) {
        const IslandLayout layout = owner_.geometry_.CurrentLayout();
        owner_.seek_fraction_ = std::clamp(
            (x - layout.progress_track.left) /
                std::max(1.0f, layout.progress_track.width()),
            0.0f, 1.0f);
        owner_.Refresh();
        return;
    }
    if (owner_.pressed_) {
        if (!owner_.dragging_scroll_ && owner_.pressed_hit_.scrollable()) {
            // 暂存格子先裁决拖出：指针离开面板是拖出的物理前提，
            // 面板内纵向移动仍然归滚动，两条手势互不抢占
            if (owner_.pressed_hit_.kind == IslandHit::Kind::FileCell && !owner_.pressed_file_.empty() &&
                !owner_.drag_out_blocked_) {
                const RowDragIntent intent = ClassifyRowDrag(
                    x - owner_.press_x_, y - owner_.press_y_, pointer_outside, outside_extra, false);
                if (intent == RowDragIntent::DragOut) {
                    if (owner_.drop_controller_.TryBeginDragOut()) {
                        return;
                    }
                    // 触摸端不支持 OLE 拖出：本次手势剩余部分回落滚动
                    owner_.drag_out_blocked_ = true;
                }
            }
            const float dy = y - owner_.press_y_;
            if (std::abs(dy) > island_timing::kDragThresholdDip) {
                if (owner_.input_.BeginScrollDrag(y)) {
                    return;
                }
            }
        }
        if (owner_.dragging_scroll_) {
            // 滚动中把指针拖出面板并继续外移：转入拖出；
            // 门槛按本次出界之后的额外位移计算，正常滚动不会达到
            if (owner_.pressed_hit_.kind == IslandHit::Kind::FileCell && !owner_.pressed_file_.empty() &&
                !owner_.drag_out_blocked_) {
                const RowDragIntent intent = ClassifyRowDrag(
                    x - owner_.press_x_, y - owner_.press_y_, pointer_outside, outside_extra, true);
                if (intent == RowDragIntent::DragOut) {
                    if (owner_.drop_controller_.TryBeginDragOut()) {
                        return;
                    }
                    owner_.drag_out_blocked_ = true;
                }
            }
            owner_.input_.UpdateScrollDrag(y);
            return;
        }
        const bool inside = owner_.input_.ResolveHit(x, y) == owner_.pressed_hit_;
        if (inside != owner_.press_inside_) {
            owner_.press_inside_ = inside;
            owner_.Refresh();
        }
        return;
    }
    if (owner_.morphing_) {
        return;
    }
    owner_.input_.UpdateCursorHover(x, y);

    if (owner_.cursor_inside_ && owner_.state_ == IslandState::Compact && owner_.input_.HasPeekContent() &&
        !owner_.peek_suppressed_ && !owner_.resume_hover_guard_) {
        // 只有明显位移才重置意图计时：小幅抖动不应无限推迟展开，
        // 明显移动仍会取消计时，保留路过岛面不展开的抑制
        const float dx = x - owner_.hover_intent_x_;
        const float dy = y - owner_.hover_intent_y_;
        const float threshold = island_timing::kHoverJitterDip;
        const bool moved =
            !owner_.hover_intent_valid_ || dx * dx + dy * dy > threshold * threshold;
        if (moved) {
            owner_.hover_intent_x_ = x;
            owner_.hover_intent_y_ = y;
            owner_.hover_intent_valid_ = true;
            owner_.hover_enter_armed_ = true;
            SetTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer, island_timing::kPeekIntentMs, nullptr);
        }
    }
    // 指针位于胶囊/速览上时立即推进徽记振翅，不等速览意图计时结束
    if (owner_.state_ == IslandState::Compact || owner_.state_ == IslandState::Peek) {
        // 重新布防悬停巡检：意图或离开消息在切换中丢失时由真实指针位置自愈
        owner_.input_.StartHoverAudit();
        owner_.StartFrames();
    }
    if (owner_.state_ == IslandState::Peek) {
        KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
        owner_.hover_enter_armed_ = false;
    }
}

void IslandInput::OnMouseLeave() {
    if (owner_.immersive_suppressed_ || !owner_.visible_) {
        owner_.top_hot_zone_ = false;
        owner_.cursor_inside_ = false;
        owner_.hover_intent_valid_ = false;
        owner_.hover_inside_since_ = 0.0;
        owner_.resume_hover_guard_ = false;
        return;
    }
    // 顶端热区：壳体下滑离开光标不是“用户离开”，保持交互态让速览继续
    if (owner_.top_hot_zone_) {
        POINT cursor{};
        GetCursorPos(&cursor);
        RECT window{};
        GetWindowRect(owner_.hwnd(), &window);
        if (cursor.y >= 0 && cursor.y <= window.bottom && cursor.x >= window.left &&
            cursor.x < window.right) {
            return;
        }
        owner_.top_hot_zone_ = false;
    }
    // 捕获期间也可能收到离开消息，先在事实层面记录指针已不在岛内
    owner_.cursor_inside_ = false;
    owner_.hover_intent_valid_ = false;
    owner_.hover_inside_since_ = 0.0;
    owner_.resume_hover_guard_ = false;
    if (owner_.pressed_ || owner_.dragging_scroll_ || owner_.seeking_) {
        return;
    }
    // 指针离岛即解除“关闭后抑制悬停展开”，下次进入可以重新速览
    owner_.peek_suppressed_ = false;
    KillTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer);
    owner_.hover_enter_armed_ = false;
    owner_.input_.StopHoverAudit();
    bool changed = false;
    if (owner_.hover_id_ != -1 || owner_.hover_row_ != -1) {
        owner_.hover_id_ = -1;
        owner_.hover_row_ = -1;
        owner_.hover_.Set(-1);
        changed = true;
    }
    if (changed) {
        owner_.StartFrames();
        owner_.Refresh();
    }
    if (owner_.state_ == IslandState::Peek && !owner_.morphing_ && !owner_.hover_leave_armed_) {
        owner_.hover_leave_armed_ = true;
        SetTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
    }
    // 指针离开从此刻起算闲置：离开即视为最后一次交互
    owner_.idle_from_ = AnimationClockSeconds();
}

void IslandInput::OnMouseWheel(POINT point, int delta) {
    if (owner_.presence() != IslandWindow::Presence::Shown || !owner_.visible_ || owner_.immersive_suppressed_ ||
        owner_.state_ != IslandState::Expanded || owner_.morphing_ || owner_.dragging_scroll_ || owner_.pressed_ ||
        owner_.seeking_ || owner_.drag_out_active_) {
        return;
    }
    const float unit = static_cast<float>(owner_.dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandLayout layout = owner_.geometry_.CurrentLayout();
    if (!PointIn(layout.list, x, y)) {
        return;
    }
    const float max_scroll = owner_.geometry_.MaxScrollFor(owner_.tab_);
    if (max_scroll <= 0.5f) {
        return;
    }
    // 网格页按整行步进；细粒度滚轮增量保持比例且不吸附，
    // 否则小于一格阈值的触控板滚动会被 round 吞掉而无法滚动
    const float grid_step = owner_.geometry_.GridScrollStep(owner_.tab_);
    const float wheel_step = grid_step > 0.0f ? grid_step : 64.0f;
    float* target = owner_.geometry_.ScrollTarget(owner_.tab_);
    *target = std::clamp(*target - static_cast<float>(delta) / 120.0f * wheel_step, 0.0f,
                         max_scroll);
    if (grid_step > 0.0f && std::abs(delta) >= 120) {
        *target = SnapScrollToRow(*target, grid_step, max_scroll);
    }
    owner_.scroll_velocity_ = 0.0f;
    if (!AnimationsEnabled()) {
        // 减少动效：滚轮直接落到目标位置，不做平滑追赶
        *owner_.geometry_.ScrollValue(owner_.tab_) = *target;
        owner_.Refresh();
        return;
    }
    owner_.StartFrames();
    owner_.input_.UpdateCursorHover(x, y);
}

void IslandInput::OnRightClick(POINT point) {
    if (!owner_.visible_ || owner_.immersive_suppressed_ || owner_.morphing_ || owner_.presence() != IslandWindow::Presence::Shown ||
        owner_.drag_out_active_) {
        return;
    }
    if (owner_.state_ == IslandState::Expanded) {
        // 截图、剪贴板与暂存页的卡片、格子与内容表面打开操作面板；
        // 媒体页与壳层留白保持右键收起
        if (!owner_.menu_controller_.OpenContextMenu(point)) {
            owner_.menu_controller_.CloseContextMenu();
            owner_.state_machine_.Dismiss();
        }
    } else if (owner_.state_ == IslandState::Peek) {
        owner_.state_machine_.SetState(IslandState::Compact);
    }
}

void IslandInput::OnCaptureChanged() {
    if (owner_.immersive_suppressed_ || !owner_.visible_) {
        owner_.seeking_ = false;
        owner_.pressed_ = false;
        owner_.press_inside_ = false;
        owner_.pressed_hit_ = {};
        owner_.pressed_file_.clear();
        owner_.dragging_scroll_ = false;
        owner_.scroll_velocity_ = 0.0f;
        return;
    }
    if (owner_.seeking_) {
        owner_.seeking_ = false;
        owner_.Refresh();
    }
    if (owner_.pressed_ || owner_.dragging_scroll_) {
        owner_.pressed_ = false;
        owner_.press_inside_ = false;
        owner_.pressed_hit_ = {};
        owner_.pressed_file_.clear();
        owner_.dragging_scroll_ = false;
        owner_.scroll_velocity_ = 0.0f;
        owner_.Refresh();
    }
    owner_.input_.ArmPeekLeaveIfPointerOutside();
    owner_.idle_from_ = AnimationClockSeconds();
}

void IslandInput::OnHoverEnterTimer() {
    owner_.hover_enter_armed_ = false;
    if (owner_.cursor_inside_ && owner_.state_ == IslandState::Compact && !owner_.morphing_ &&
        !owner_.peek_suppressed_ && !owner_.resume_hover_guard_ && owner_.input_.HasPeekContent() &&
        owner_.presence() == IslandWindow::Presence::Shown) {
        owner_.state_machine_.SetState(IslandState::Peek);
    }
}

void IslandInput::OnHoverLeaveTimer() {
    owner_.hover_leave_armed_ = false;
    if (!owner_.cursor_inside_ && owner_.state_ == IslandState::Peek && !owner_.morphing_ && !owner_.pressed_) {
        owner_.state_machine_.SetState(IslandState::Compact);
    }
}

void IslandInput::OnHoverAuditTimer() {
    if (owner_.state_ != IslandState::Compact && owner_.state_ != IslandState::Peek) {
        owner_.input_.StopHoverAudit();
        return;
    }
    if (owner_.presence() == IslandWindow::Presence::Hidden || owner_.presence() == IslandWindow::Presence::Leaving) {
        owner_.input_.StopHoverAudit();
        return;
    }
    if (owner_.presence() != IslandWindow::Presence::Shown) {
        // 入场完成后再判定；巡检保留，接住呈现切换期间被吞掉的展开意图
        return;
    }
    if (owner_.morphing_ || owner_.pressed_ || owner_.seeking_ || owner_.dragging_scroll_) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT rect{};
    GetWindowRect(owner_.hwnd(), &rect);
    const bool inside = PtInRect(&rect, cursor) != FALSE;
    if (owner_.state_ == IslandState::Peek) {
        if (inside) {
            owner_.cursor_inside_ = true;
            return;
        }
        // 窗口形变可能让系统漏发 WM_MOUSELEAVE，以真实指针位置为准补发离开处理，
        // 并复位一次性跟踪位，保证下一次进入后离开仍能正常通知
        owner_.ResetMouseTracking();
        owner_.input_.OnMouseLeave();
        if (owner_.state_ == IslandState::Peek && !owner_.hover_leave_armed_) {
            owner_.hover_leave_armed_ = true;
            SetTimer(owner_.hwnd(), IslandWindow::kHoverLeaveTimer, island_timing::kPeekLeaveMs, nullptr);
        }
        return;
    }
    // 胶囊态：兜住离开消息丢失后的抑制残留，以及形变/呈现切换吞掉的展开意图
    if (!inside) {
        owner_.resume_hover_guard_ = false;
    }
    if (owner_.resume_hover_guard_) {
        owner_.cursor_inside_ = inside;
        return;
    }
    if (!inside) {
        owner_.ResetMouseTracking();
        if (owner_.cursor_inside_) {
            owner_.input_.OnMouseLeave();
        } else {
            // 系统漏发离开时抑制标记会永久为真，导致再次悬浮永远不展开
            owner_.peek_suppressed_ = false;
        }
        owner_.input_.StopHoverAudit();
        return;
    }
    owner_.cursor_inside_ = true;
    const double now = AnimationClockSeconds();
    if (owner_.hover_inside_since_ <= 0.0) {
        owner_.hover_inside_since_ = now;
    }
    const bool long_hover =
        now - owner_.hover_inside_since_ >=
        static_cast<double>(island_timing::kHoverMaxDwellMs) / 1000.0;
    if (!owner_.peek_suppressed_ && !owner_.resume_hover_guard_ && owner_.input_.HasPeekContent() &&
        (long_hover || !owner_.hover_enter_armed_)) {
        if (long_hover) {
            // 持续在岛内移动超过兜底时长：直接进入速览，避免抖动无限推迟
            owner_.state_machine_.SetState(IslandState::Peek);
        } else {
            // 意图计时一旦被切换吞掉不会自行恢复，这里按真实悬停重新布防
            owner_.hover_intent_x_ = owner_.cursor_x_;
            owner_.hover_intent_y_ = owner_.cursor_y_;
            owner_.hover_intent_valid_ = true;
            owner_.hover_enter_armed_ = true;
            SetTimer(owner_.hwnd(), IslandWindow::kHoverEnterTimer, island_timing::kPeekIntentMs, nullptr);
        }
    }
}

}  // namespace gw
