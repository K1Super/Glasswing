// 灵动岛输入职责：命中解析、按下与释放语义、拖动滚动、光标悬停与窗口定时器。
// 该层不执行媒体、剪贴板或暂存动作，也不参与绘制。
#include "ui/island/island_input.h"
#include "ui/island/island_window.h"

#include "base/i18n/strings.h"
#include "base/win_util.h"
#include "platform/media/media_timeline.h"
#include "ui/core/window/input_policy.h"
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
    domains_.gesture.keyboard_index_ = -1;
    const bool captured = GetCapture() == host_.window_handle();
    domains_.gesture.pressed_ = false;
    domains_.gesture.pressed_hit_ = {};
    domains_.gesture.press_inside_ = false;
    domains_.gesture.pressed_file_.clear();
    domains_.drop.drag_out_blocked_ = false;
    domains_.gesture.outside_seen_ = false;
    domains_.gesture.dragging_scroll_ = false;
    domains_.gesture.seeking_ = false;
    domains_.content.scroll_velocity_ = 0.0f;
    domains_.gesture.hover_enter_armed_ = false;
    domains_.gesture.hover_leave_armed_ = false;
    domains_.gesture.hover_id_ = -1;
    domains_.gesture.hover_row_ = -1;
    domains_.gesture.hover_.Set(-1);
    KillTimer(host_.window_handle(), island_timers::kHoverEnter);
    KillTimer(host_.window_handle(), island_timers::kHoverLeave);
    if (captured) {
        ReleaseCapture();
    }
}

IslandHit IslandInput::ResolveHit(float x, float y) const {
    IslandHitInput input;
    input.state = domains_.presentation.state_;
    // 形变期绘制使用插值度量：命中必须同源，否则播放键等控件会在动画中错位
    input.metrics = domains_.presentation.metrics_;
    input.metrics_valid = domains_.presentation.morphing_;
    input.tab = domains_.content.tab_;
    input.x = x;
    input.y = y;
    input.clipboard_count = static_cast<int>(services_.clipboard.entries().size());
    input.file_count = static_cast<int>(services_.staging.items().size());
    input.screenshot_count = static_cast<int>(services_.screenshots.entries().size());
    input.scroll = domains_.content.scroll_[static_cast<int>(domains_.content.tab_)];
    const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
    if (snapshot != nullptr) {
        input.media_available = snapshot->available;
        input.media_can_toggle = snapshot->can_toggle;
        input.media_can_previous = snapshot->can_previous;
        input.media_can_next = snapshot->can_next;
        // 时长未知的直播流不开放 seek：进度语义与绘制层共用同一解析函数
        input.media_can_seek =
            ResolveMediaProgress(snapshot->duration_seconds > 0.0, snapshot->can_seek)
                .seekable;
    }
    IslandHit hit = HitTestIsland(input);
    if (hit.kind == IslandHit::Kind::None && domains_.presentation.state_ == IslandState::Expanded &&
        peers_.input->ExpandedSurfaceContains(x, y)) {
        // 展开面板独占整个窗口矩形：圆角外的透明衬边属于壳层留白，
        // 点击它必须关闭面板，不能穿透到桌面形成无法关闭的死区
        hit.kind = IslandHit::Kind::ShellBlank;
        hit.enabled = false;
    }
    return hit;
}

bool IslandInput::ExpandedSurfaceContains(float x, float y) const {
    const float unit = static_cast<float>(host_.effective_dpi());
    const float width =
        static_cast<float>(host_.window_rect().right - host_.window_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(host_.window_rect().bottom - host_.window_rect().top) * 96.0f / unit;
    return x >= 0.0f && y >= 0.0f && x <= width && y <= height;
}

bool IslandInput::IsPressed(const IslandHit& hit) const {
    return domains_.gesture.pressed_ && domains_.gesture.press_inside_ && domains_.gesture.pressed_hit_ == hit;
}

bool IslandInput::HasPeekContent() const {
    const MediaSnapshot* snapshot = peers_.content_controller->MediaNow();
    return (snapshot != nullptr && snapshot->available) || !services_.staging.items().empty() ||
           !services_.clipboard.entries().empty() || !services_.screenshots.entries().empty();
}

bool IslandInput::IsBlocked(POINT client) const {
    if (!domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_ || domains_.presentation.morphing_) {
        return false;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const IslandHit hit = peers_.input->ResolveHit(x, y);
    const bool control = hit.kind == IslandHit::Kind::Play ||
                         hit.kind == IslandHit::Kind::Previous ||
                         hit.kind == IslandHit::Kind::Next ||
                         hit.kind == IslandHit::Kind::Progress;
    return control && !hit.enabled;
}

bool IslandInput::HitTest(POINT client) const {
    // 可见即可命中：形变期间的点击由各输入处理器内部忽略，
    // 不能整窗返回 HTTRANSPARENT，否则点击会穿透到下方窗口并误触
    if (!domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_ || !host_.interactive()) {
        return false;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    if (domains_.presentation.state_ == IslandState::Expanded) {
        // 展开面板独占整个窗口矩形：圆角之外的透明衬边也属于面板表面，
        // 命中它才能按壳层留白关闭，不会穿透到桌面
        return peers_.input->ExpandedSurfaceContains(x, y);
    }
    const float width = static_cast<float>(host_.window_rect().right - host_.window_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(host_.window_rect().bottom - host_.window_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, domains_.presentation.metrics_.radius, x, y);
}

bool IslandInput::IsInteractive(POINT client) const {
    if (!domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_ || domains_.presentation.morphing_) {
        return false;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return peers_.input->ResolveHit(x, y).actionable();
}

bool IslandInput::OverrideCursor(POINT, LPCWSTR& cursor) const {
    if (!domains_.drop.drag_out_active_) {
        return false;
    }
    // 拖拽期间光标保持普通箭头：不因经过岛内可交互控件而切换手型或禁止光标
    cursor = IDC_ARROW;
    return true;
}

bool IslandInput::DefersRender() const {
    // 拖出会话在 OLE 模态循环内执行：禁止重入同步绘制，收尾后统一补绘
    return domains_.drop.drag_out_active_;
}

void IslandInput::UpdateCursorHover(float x, float y) {
    if (!peers_.state_machine->IsSurfaceActive()) {
        return;
    }
    const IslandHit hit = peers_.input->ResolveHit(x, y);
    int next_id = -1;
    int next_row = -1;
    if (domains_.presentation.state_ == IslandState::Peek) {
        next_id = hit.kind == IslandHit::Kind::PeekPlay ? 11 : -1;
    } else if (domains_.presentation.state_ == IslandState::Expanded) {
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
    if (next_id != domains_.gesture.hover_id_) {
        domains_.gesture.hover_id_ = next_id;
        domains_.gesture.hover_.Set(next_id);
        changed = true;
    }
    if (next_row != domains_.gesture.hover_row_) {
        domains_.gesture.hover_row_ = next_row;
        changed = true;
    }
    if (changed) {
        host_.RequestFrames();
        host_.Invalidate();
    }
}

void IslandInput::StartHoverAudit() {
    if (!peers_.state_machine->IsSurfaceActive() || domains_.gesture.hover_audit_armed_ || host_.window_handle() == nullptr) {
        return;
    }
    if (SetTimer(host_.window_handle(), island_timers::kHoverAudit, island_timing::kHoverAuditMs, nullptr) != 0) {
        domains_.gesture.hover_audit_armed_ = true;
    }
}

void IslandInput::StopHoverAudit() {
    if (!domains_.gesture.hover_audit_armed_) {
        return;
    }
    domains_.gesture.hover_audit_armed_ = false;
    if (host_.window_handle() != nullptr) {
        KillTimer(host_.window_handle(), island_timers::kHoverAudit);
    }
}

void IslandInput::ArmPeekLeaveIfPointerOutside() {
    if (!peers_.state_machine->IsSurfaceActive() || !host_.interactive() || domains_.presentation.state_ != IslandState::Peek ||
        domains_.presentation.morphing_ || domains_.gesture.pressed_ || domains_.gesture.seeking_ || domains_.gesture.dragging_scroll_ || domains_.gesture.hover_leave_armed_) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT rect{};
    GetWindowRect(host_.window_handle(), &rect);
    if (PtInRect(&rect, cursor)) {
        return;
    }
    // 按下后才移出窗口时 OnMouseLeave 会被捕获期间的状态拦下，
    // 释放后必须补一次离开判定，否则速览会一直停留
    domains_.gesture.hover_leave_armed_ = true;
    SetTimer(host_.window_handle(), island_timers::kHoverLeave, island_timing::kPeekLeaveMs, nullptr);
}

void IslandInput::BeginPress(const IslandHit& hit, float x, float y) {
    domains_.gesture.pressed_ = true;
    domains_.gesture.press_inside_ = true;
    domains_.gesture.pressed_hit_ = hit;
    domains_.gesture.press_x_ = x;
    domains_.gesture.press_y_ = y;
    domains_.gesture.press_scroll_ = *peers_.geometry->ScrollValue(domains_.content.tab_);
    // 每次按下都是新手势：上一次的拖出否决与出界起点不得残留
    domains_.drop.drag_out_blocked_ = false;
    domains_.gesture.outside_seen_ = false;
    domains_.gesture.pressed_file_.clear();
    if (hit.kind == IslandHit::Kind::FileCell && hit.index >= 0 &&
        hit.index < static_cast<int>(services_.staging.items().size())) {
        // 按下瞬间快照路径：拖出只依赖快照，行集合变化不会让目标错位
        domains_.gesture.pressed_file_ = services_.staging.items()[static_cast<size_t>(hit.index)];
    }
    // 按下瞬间冻结平滑滚动，拖动位移必须从当前实际位置起算
    *peers_.geometry->ScrollTarget(domains_.content.tab_) = domains_.gesture.press_scroll_;
    domains_.gesture.dragging_scroll_ = false;
    domains_.content.scroll_velocity_ = 0.0f;
    domains_.gesture.drag_last_y_ = y;
    domains_.gesture.drag_last_ms_ = AnimationClockSeconds();
    SetCapture(host_.window_handle());
    const bool logo_tab_press =
        domains_.presentation.state_ == IslandState::Expanded && hit.kind == IslandHit::Kind::Tab &&
        hit.index == static_cast<int>(IslandTab::Media);
    if (hit.kind == IslandHit::Kind::Expand || logo_tab_press) {
        // 胶囊与展开面板品牌页签按下即振翅，与任务栏徽记共用同一条点击脉冲曲线
        domains_.presentation.logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse);
    }
    host_.RequestFrames();
    host_.Invalidate();
}

void IslandInput::CancelPress() {
    const bool had_press = domains_.gesture.pressed_ || domains_.gesture.dragging_scroll_;
    domains_.gesture.pressed_ = false;
    domains_.gesture.press_inside_ = false;
    domains_.gesture.pressed_hit_ = {};
    domains_.gesture.pressed_file_.clear();
    domains_.gesture.dragging_scroll_ = false;
    if (had_press && GetCapture() == host_.window_handle()) {
        ReleaseCapture();
    }
}

void IslandInput::CancelSeek() {
    if (!domains_.gesture.seeking_) {
        return;
    }
    domains_.gesture.seeking_ = false;
    if (GetCapture() == host_.window_handle()) {
        ReleaseCapture();
    }
    host_.Invalidate();
}

bool IslandInput::BeginScrollDrag(float y) {
    if (domains_.content.tab_ == IslandTab::Media || peers_.geometry->MaxScrollFor(domains_.content.tab_) <= 0.5f) {
        return false;
    }
    domains_.gesture.dragging_scroll_ = true;
    domains_.gesture.press_inside_ = false;
    domains_.gesture.hover_id_ = -1;
    domains_.gesture.hover_row_ = -1;
    domains_.gesture.hover_.Set(-1);
    domains_.gesture.drag_last_y_ = y;
    domains_.gesture.drag_last_ms_ = AnimationClockSeconds();
    domains_.content.scroll_velocity_ = 0.0f;
    host_.Invalidate();
    return true;
}

void IslandInput::UpdateScrollDrag(float y) {
    float* value = peers_.geometry->ScrollValue(domains_.content.tab_);
    float* target = peers_.geometry->ScrollTarget(domains_.content.tab_);
    const float max_scroll = peers_.geometry->MaxScrollFor(domains_.content.tab_);
    *value = std::clamp(domains_.gesture.press_scroll_ - (y - domains_.gesture.press_y_), 0.0f, max_scroll);
    *target = *value;
    const double now = AnimationClockSeconds();
    const double elapsed = now - domains_.gesture.drag_last_ms_;
    if (elapsed > 0.0005) {
        const float delta = y - domains_.gesture.drag_last_y_;
        domains_.content.scroll_velocity_ = std::clamp(-delta / static_cast<float>(elapsed), -2400.0f, 2400.0f);
    }
    domains_.gesture.drag_last_y_ = y;
    domains_.gesture.drag_last_ms_ = now;
    host_.Invalidate();
}

void IslandInput::EndScrollDrag() {
    const double now = AnimationClockSeconds();
    // 松手前已停顿，不应把停顿前残留的速度当成抛掷
    if (now - domains_.gesture.drag_last_ms_ > 0.08) {
        domains_.content.scroll_velocity_ = 0.0f;
    }
    if (std::abs(domains_.content.scroll_velocity_) < 80.0f) {
        domains_.content.scroll_velocity_ = 0.0f;
    }
    // 停顿松手即落位：网格页把目标对齐到整行；有惯性时由惯性停止点收尾
    const float grid_step = peers_.geometry->GridScrollStep(domains_.content.tab_);
    if (grid_step > 0.0f) {
        float* target = peers_.geometry->ScrollTarget(domains_.content.tab_);
        *target = SnapScrollToRow(*target, grid_step, peers_.geometry->MaxScrollFor(domains_.content.tab_));
    }
    domains_.gesture.dragging_scroll_ = false;
    domains_.gesture.pressed_ = false;
    domains_.gesture.press_inside_ = false;
    domains_.gesture.pressed_hit_ = {};
    if (GetCapture() == host_.window_handle()) {
        ReleaseCapture();
    }
    if (domains_.gesture.cursor_inside_) {
        peers_.input->UpdateCursorHover(domains_.gesture.cursor_x_, domains_.gesture.cursor_y_);
    }
    host_.RequestFrames();
    host_.Invalidate();
}

void IslandInput::OnLeftButtonDown(POINT point) {
    if (!host_.interactive() || !domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_) {
        return;
    }
    // 拖出期间 OLE 模态循环可能重入分发本窗口消息：不接受新的按下
    if (domains_.drop.drag_out_active_) {
        return;
    }
    // 右键面板打开时，岛内第一次左键只负责收起面板，不触发卡片动作
    if (peers_.menu_controller->ContextMenuOpen()) {
        peers_.menu_controller->CloseContextMenu();
        return;
    }
    if (domains_.presentation.morphing_) {
        // 胶囊正在长成速览时用户已经点击：直接把这次点击当成展开意图，
        // 不让 320ms 的速览动画吞掉第一次点击
        if (domains_.presentation.to_state_ == IslandState::Peek) {
            peers_.state_machine->SetState(IslandState::Expanded);
        } else if (domains_.presentation.to_state_ == IslandState::Expanded) {
            // 展开形变途中点击壳层留白仍是一次关闭意图：
            // 紧跟展开之后的点击不能被形变时长吞掉
            const float unit = static_cast<float>(host_.effective_dpi());
            const float x = static_cast<float>(point.x) * 96.0f / unit;
            const float y = static_cast<float>(point.y) * 96.0f / unit;
            const IslandHit hit = peers_.input->ResolveHit(x, y);
            if (IsDismissSurface(hit.kind)) {
                // 形变途中控件不可用，只有落在壳层留白上的点击才算关闭意图；
                // 内容表面保持惰性，避免面板刚长出来就被误关
                domains_.gesture.cursor_x_ = x;
                domains_.gesture.cursor_y_ = y;
                domains_.gesture.cursor_inside_ = true;
                peers_.input->BeginPress(hit, x, y);
            }
        }
        return;
    }
    // 收起状态下点击顶端边缘条：先立即唤出完整壳体，再执行原本的命中动作
    peers_.state_machine->RevealFromTop();
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    domains_.gesture.cursor_x_ = x;
    domains_.gesture.cursor_y_ = y;
    domains_.gesture.cursor_inside_ = true;

    const IslandHit hit = peers_.input->ResolveHit(x, y);
    if (hit.kind == IslandHit::Kind::Progress) {
        if (!hit.enabled) {
            return;
        }
        domains_.gesture.seeking_ = true;
        *peers_.geometry->ScrollTarget(domains_.content.tab_) = *peers_.geometry->ScrollValue(domains_.content.tab_);
        domains_.content.scroll_velocity_ = 0.0f;
        const IslandLayout layout = peers_.geometry->CurrentLayout();
        domains_.gesture.seek_fraction_ = std::clamp(
            (x - layout.progress_track.left) /
                std::max(1.0f, layout.progress_track.width()),
            0.0f, 1.0f);
        SetCapture(host_.window_handle());
        host_.Invalidate();
        return;
    }
    if (hit.kind == IslandHit::Kind::ShellBlank) {
        // 壳层留白按下先给反馈，释放仍落在留白才关闭，拖动到面板外不会误关
        peers_.input->BeginPress(hit, x, y);
        return;
    }
    if (!hit.actionable() && !hit.scrollable()) {
        return;
    }
    peers_.input->BeginPress(hit, x, y);
}

bool IslandInput::OnLeftButtonUp(POINT point) {
    // 拖出会话期间释放属于 OLE 拖拽循环，不能当成一次点击收尾
    if (domains_.drop.drag_out_active_) {
        return true;
    }
    if (domains_.presentation.immersive_suppressed_ || !domains_.presentation.visible_) {
        return true;
    }
    if (domains_.gesture.seeking_) {
        domains_.gesture.seeking_ = false;
        const double duration = peers_.content_controller->DisplayDuration();
        if (GetCapture() == host_.window_handle()) {
            ReleaseCapture();
        }
        const double target = domains_.gesture.seek_fraction_ * duration;
        if (services_.media.Seek(target)) {
            // 快照回读前先按目标位置绘制，进度条不回跳
            domains_.media.pending_seek_seconds_ = target;
            domains_.media.pending_seek_until_ = AnimationClockSeconds() + 1.2;
            peers_.feedback->StartFeedbackTimer(1200);
        } else {
            // 系统未接受跳转：进度条保持真实位置，并明确提示失败
            domains_.media.pending_seek_seconds_ = -1.0;
            peers_.feedback->ShowToast(i18n::StringId::ToastSeekFailed, false);
        }
        host_.Invalidate();
        return true;
    }
    if (domains_.gesture.dragging_scroll_) {
        peers_.input->EndScrollDrag();
        return true;
    }
    if (!domains_.gesture.pressed_) {
        return false;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandHit hit = peers_.input->ResolveHit(x, y);
    const IslandHit action = domains_.gesture.pressed_hit_;
    // 只有按下与释放都落在壳层留白才关闭；其间移到内容表面即取消这次关闭
    const bool dismiss = IsDismissSurface(action.kind);
    const bool same = hit == action || (dismiss && IsDismissSurface(hit.kind));
    domains_.gesture.pressed_ = false;
    domains_.gesture.pressed_hit_ = {};
    domains_.gesture.press_inside_ = false;
    if (GetCapture() == host_.window_handle()) {
        ReleaseCapture();
    }
    if (same && (action.actionable() || dismiss)) {
        peers_.content_controller->ActivateHit(action);
    } else {
        host_.Invalidate();
    }
    peers_.input->ArmPeekLeaveIfPointerOutside();
    // 动作完成后空闲从此刻起算，避免刚点完就立刻收起
    domains_.presentation.idle_from_ = AnimationClockSeconds();
    return true;
}

void IslandInput::OnMouseMove(POINT point) {
    if (!host_.interactive() || !domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_) {
        return;
    }
    // 拖出期间 OLE 模态循环可能重入分发本窗口消息：
    // 此时指针属于系统拖拽，不接受新的悬停与手势输入
    if (domains_.drop.drag_out_active_) {
        return;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    domains_.gesture.cursor_x_ = x;
    domains_.gesture.cursor_y_ = y;
    // 指针接管悬停通道：键盘焦点让位，避免两套高亮同时存在
    domains_.gesture.keyboard_index_ = -1;
    // Esc 收起后的抑制只针对原位置：明显移动后解除，允许重新悬停展开
    if (domains_.gesture.peek_suppressed_ && domains_.gesture.hover_intent_valid_) {
        const float dx = x - domains_.gesture.hover_intent_x_;
        const float dy = y - domains_.gesture.hover_intent_y_;
        const float threshold = metric::kIslandHoverJitterDip * 4.0f;
        if (dx * dx + dy * dy > threshold * threshold) {
            domains_.gesture.peek_suppressed_ = false;
            domains_.gesture.hover_intent_valid_ = false;
        }
    }
    // 捕获期间窗口仍会收到窗口外的移动坐标，指针是否在岛内必须以客户区判定，
    // 否则拖出窗口后 cursor_inside_ 会一直为真，影响关闭后的悬停抑制
    RECT client{};
    GetClientRect(host_.window_handle(), &client);
    const bool was_inside = domains_.gesture.cursor_inside_;
    domains_.gesture.cursor_inside_ =
        point.x >= 0 && point.y >= 0 && point.x < client.right && point.y < client.bottom;
    // 出界判定取原始客户区结果：cursor_inside_ 会被顶端热区分支按屏幕矩形放宽，
    // 拖出手势必须按真实的"离开面板"判定
    const bool pointer_outside = !domains_.gesture.cursor_inside_;
    if (pointer_outside) {
        // 指针真实离窗即解除恢复悬停守卫，下一次进入才允许速览
        domains_.gesture.resume_hover_guard_ = false;
    }
    float outside_extra = 0.0f;
    if (pointer_outside) {
        if (!domains_.gesture.outside_seen_) {
            // 每次出界都重新记录起点：回内再出界的外移距离按本次出界起算
            domains_.gesture.outside_seen_ = true;
            domains_.gesture.outside_origin_x_ = x;
            domains_.gesture.outside_origin_y_ = y;
        } else {
            const float ox = x - domains_.gesture.outside_origin_x_;
            const float oy = y - domains_.gesture.outside_origin_y_;
            outside_extra = std::sqrt(ox * ox + oy * oy);
        }
    } else {
        domains_.gesture.outside_seen_ = false;
    }
    // 光标落在顶端边缘条上：进入顶端热区，唤出过程中保持在交互态
    if (domains_.gesture.cursor_inside_ && domains_.presentation.dock_hidden_ > 0.5f) {
        domains_.gesture.top_hot_zone_ = true;
    }
    if (!domains_.gesture.cursor_inside_ && domains_.gesture.top_hot_zone_) {
        // 壳体下滑后光标会停在壳体上方：热区内仍算“在岛上”，
        // 否则刚唤出就被判为离开，悬停速览永远不会触发
        POINT screen = point;
        ClientToScreen(host_.window_handle(), &screen);
        RECT window{};
        GetWindowRect(host_.window_handle(), &window);
        domains_.gesture.cursor_inside_ = screen.y >= 0 && screen.y <= window.bottom &&
                         screen.x >= window.left && screen.x < window.right;
    }
    if (!domains_.gesture.cursor_inside_) {
        // 指针已离开：下一次进入必须从新的锚点与新的悬停起点计时
        domains_.gesture.hover_intent_valid_ = false;
        domains_.gesture.hover_inside_since_ = 0.0;
    } else if (!was_inside) {
        domains_.gesture.hover_inside_since_ = AnimationClockSeconds();
    }
    if (domains_.gesture.cursor_inside_ && domains_.signal.signal_phase_ != SignalPhase::Idle) {
        // 真实鼠标进入胶囊视为用户交互：唤醒后不再自动回隐
        domains_.signal.signal_interacted_ = true;
    }
    if (domains_.gesture.cursor_inside_) {
        // 指针进入壳体即开始/延续交互：重置闲置起点，并在收起状态下立即唤出
        domains_.presentation.idle_from_ = AnimationClockSeconds();
        peers_.state_machine->RevealFromTop();
    }
    if (domains_.gesture.cursor_inside_) {
        // 只有指针确实在岛内才撤销离开计时；捕获期间窗口外的移动不能取消收起
        KillTimer(host_.window_handle(), island_timers::kHoverLeave);
        domains_.gesture.hover_leave_armed_ = false;
    }

    if (domains_.gesture.seeking_) {
        const IslandLayout layout = peers_.geometry->CurrentLayout();
        domains_.gesture.seek_fraction_ = std::clamp(
            (x - layout.progress_track.left) /
                std::max(1.0f, layout.progress_track.width()),
            0.0f, 1.0f);
        host_.Invalidate();
        return;
    }
    if (domains_.gesture.pressed_) {
        if (!domains_.gesture.dragging_scroll_ && domains_.gesture.pressed_hit_.scrollable()) {
            // 暂存格子先裁决拖出：指针离开面板是拖出的物理前提，
            // 面板内纵向移动仍然归滚动，两条手势互不抢占
            if (domains_.gesture.pressed_hit_.kind == IslandHit::Kind::FileCell && !domains_.gesture.pressed_file_.empty() &&
                !domains_.drop.drag_out_blocked_) {
                const RowDragIntent intent = ClassifyRowDrag(
                    x - domains_.gesture.press_x_, y - domains_.gesture.press_y_, pointer_outside, outside_extra, false);
                if (intent == RowDragIntent::DragOut) {
                    if (peers_.drop_controller->TryBeginDragOut()) {
                        return;
                    }
                    // 触摸端不支持 OLE 拖出：本次手势剩余部分回落滚动
                    domains_.drop.drag_out_blocked_ = true;
                }
            }
            const float dy = y - domains_.gesture.press_y_;
            if (std::abs(dy) > metric::kIslandDragThresholdDip) {
                if (peers_.input->BeginScrollDrag(y)) {
                    return;
                }
            }
        }
        if (domains_.gesture.dragging_scroll_) {
            // 滚动中把指针拖出面板并继续外移：转入拖出；
            // 门槛按本次出界之后的额外位移计算，正常滚动不会达到
            if (domains_.gesture.pressed_hit_.kind == IslandHit::Kind::FileCell && !domains_.gesture.pressed_file_.empty() &&
                !domains_.drop.drag_out_blocked_) {
                const RowDragIntent intent = ClassifyRowDrag(
                    x - domains_.gesture.press_x_, y - domains_.gesture.press_y_, pointer_outside, outside_extra, true);
                if (intent == RowDragIntent::DragOut) {
                    if (peers_.drop_controller->TryBeginDragOut()) {
                        return;
                    }
                    domains_.drop.drag_out_blocked_ = true;
                }
            }
            peers_.input->UpdateScrollDrag(y);
            return;
        }
        const bool inside = peers_.input->ResolveHit(x, y) == domains_.gesture.pressed_hit_;
        if (inside != domains_.gesture.press_inside_) {
            domains_.gesture.press_inside_ = inside;
            host_.Invalidate();
        }
        return;
    }
    if (domains_.presentation.morphing_) {
        return;
    }
    peers_.input->UpdateCursorHover(x, y);

    if (domains_.gesture.cursor_inside_ && domains_.presentation.state_ == IslandState::Compact && peers_.input->HasPeekContent() &&
        !domains_.gesture.peek_suppressed_ && !domains_.gesture.resume_hover_guard_) {
        // 只有明显位移才重置意图计时：小幅抖动不应无限推迟展开，
        // 明显移动仍会取消计时，保留路过岛面不展开的抑制
        const float dx = x - domains_.gesture.hover_intent_x_;
        const float dy = y - domains_.gesture.hover_intent_y_;
        const float threshold = metric::kIslandHoverJitterDip;
        const bool moved =
            !domains_.gesture.hover_intent_valid_ || dx * dx + dy * dy > threshold * threshold;
        if (moved) {
            domains_.gesture.hover_intent_x_ = x;
            domains_.gesture.hover_intent_y_ = y;
            domains_.gesture.hover_intent_valid_ = true;
            domains_.gesture.hover_enter_armed_ = true;
            SetTimer(host_.window_handle(), island_timers::kHoverEnter, island_timing::kPeekIntentMs, nullptr);
        }
    }
    // 指针位于胶囊/速览上时立即推进徽记振翅，不等速览意图计时结束
    if (domains_.presentation.state_ == IslandState::Compact || domains_.presentation.state_ == IslandState::Peek) {
        // 重新布防悬停巡检：意图或离开消息在切换中丢失时由真实指针位置自愈
        peers_.input->StartHoverAudit();
        host_.RequestFrames();
    }
    if (domains_.presentation.state_ == IslandState::Peek) {
        KillTimer(host_.window_handle(), island_timers::kHoverEnter);
        domains_.gesture.hover_enter_armed_ = false;
    }
}

void IslandInput::OnMouseLeave() {
    // 指针离开即解除 Esc 收起后的悬停抑制，下次进入允许重新展开
    domains_.gesture.peek_suppressed_ = false;
    domains_.gesture.keyboard_index_ = -1;
    if (domains_.presentation.immersive_suppressed_ || !domains_.presentation.visible_) {
        domains_.gesture.top_hot_zone_ = false;
        domains_.gesture.cursor_inside_ = false;
        domains_.gesture.hover_intent_valid_ = false;
        domains_.gesture.hover_inside_since_ = 0.0;
        domains_.gesture.resume_hover_guard_ = false;
        return;
    }
    // 顶端热区：壳体下滑离开光标不是“用户离开”，保持交互态让速览继续
    if (domains_.gesture.top_hot_zone_) {
        POINT cursor{};
        GetCursorPos(&cursor);
        RECT window{};
        GetWindowRect(host_.window_handle(), &window);
        if (cursor.y >= 0 && cursor.y <= window.bottom && cursor.x >= window.left &&
            cursor.x < window.right) {
            return;
        }
        domains_.gesture.top_hot_zone_ = false;
    }
    // 捕获期间也可能收到离开消息，先在事实层面记录指针已不在岛内
    domains_.gesture.cursor_inside_ = false;
    domains_.gesture.hover_intent_valid_ = false;
    domains_.gesture.hover_inside_since_ = 0.0;
    domains_.gesture.resume_hover_guard_ = false;
    if (domains_.gesture.pressed_ || domains_.gesture.dragging_scroll_ || domains_.gesture.seeking_) {
        return;
    }
    // 指针离岛即解除“关闭后抑制悬停展开”，下次进入可以重新速览
    domains_.gesture.peek_suppressed_ = false;
    KillTimer(host_.window_handle(), island_timers::kHoverEnter);
    domains_.gesture.hover_enter_armed_ = false;
    peers_.input->StopHoverAudit();
    bool changed = false;
    if (domains_.gesture.hover_id_ != -1 || domains_.gesture.hover_row_ != -1) {
        domains_.gesture.hover_id_ = -1;
        domains_.gesture.hover_row_ = -1;
        domains_.gesture.hover_.Set(-1);
        changed = true;
    }
    if (changed) {
        host_.RequestFrames();
        host_.Invalidate();
    }
    if (domains_.presentation.state_ == IslandState::Peek && !domains_.presentation.morphing_ && !domains_.gesture.hover_leave_armed_) {
        domains_.gesture.hover_leave_armed_ = true;
        SetTimer(host_.window_handle(), island_timers::kHoverLeave, island_timing::kPeekLeaveMs, nullptr);
    }
    // 指针离开从此刻起算闲置：离开即视为最后一次交互
    domains_.presentation.idle_from_ = AnimationClockSeconds();
}

void IslandInput::OnMouseWheel(POINT point, int delta) {
    if (!host_.interactive() || !domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_ ||
        domains_.presentation.state_ != IslandState::Expanded || domains_.presentation.morphing_ || domains_.gesture.dragging_scroll_ || domains_.gesture.pressed_ ||
        domains_.gesture.seeking_ || domains_.drop.drag_out_active_) {
        return;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const IslandLayout layout = peers_.geometry->CurrentLayout();
    if (!PointIn(layout.list, x, y)) {
        return;
    }
    const float max_scroll = peers_.geometry->MaxScrollFor(domains_.content.tab_);
    if (max_scroll <= 0.5f) {
        return;
    }
    // 网格页按整行步进；细粒度滚轮增量保持比例且不吸附，
    // 否则小于一格阈值的触控板滚动会被 round 吞掉而无法滚动
    const float grid_step = peers_.geometry->GridScrollStep(domains_.content.tab_);
    const float wheel_step = grid_step > 0.0f ? grid_step : 64.0f;
    float* target = peers_.geometry->ScrollTarget(domains_.content.tab_);
    *target = std::clamp(*target - static_cast<float>(delta) / 120.0f * wheel_step, 0.0f,
                         max_scroll);
    if (grid_step > 0.0f && std::abs(delta) >= 120) {
        *target = SnapScrollToRow(*target, grid_step, max_scroll);
    }
    domains_.content.scroll_velocity_ = 0.0f;
    if (!AnimationsEnabled()) {
        // 减少动效：滚轮直接落到目标位置，不做平滑追赶
        *peers_.geometry->ScrollValue(domains_.content.tab_) = *target;
        host_.Invalidate();
        return;
    }
    host_.RequestFrames();
    peers_.input->UpdateCursorHover(x, y);
}

void IslandInput::OnRightClick(POINT point) {
    if (!domains_.presentation.visible_ || domains_.presentation.immersive_suppressed_ || domains_.presentation.morphing_ || !host_.interactive() ||
        domains_.drop.drag_out_active_) {
        return;
    }
    if (domains_.presentation.state_ == IslandState::Expanded) {
        // 截图、剪贴板与暂存页的卡片、格子与内容表面打开操作面板；
        // 媒体页与壳层留白保持右键收起
        if (!peers_.menu_controller->OpenContextMenu(point)) {
            peers_.menu_controller->CloseContextMenu();
            peers_.state_machine->Dismiss();
        }
    } else if (domains_.presentation.state_ == IslandState::Peek) {
        peers_.state_machine->SetState(IslandState::Compact);
    }
}

void IslandInput::OnCaptureChanged() {
    if (domains_.presentation.immersive_suppressed_ || !domains_.presentation.visible_) {
        domains_.gesture.seeking_ = false;
        domains_.gesture.pressed_ = false;
        domains_.gesture.press_inside_ = false;
        domains_.gesture.pressed_hit_ = {};
        domains_.gesture.pressed_file_.clear();
        domains_.gesture.dragging_scroll_ = false;
        domains_.content.scroll_velocity_ = 0.0f;
        return;
    }
    if (domains_.gesture.seeking_) {
        domains_.gesture.seeking_ = false;
        host_.Invalidate();
    }
    if (domains_.gesture.pressed_ || domains_.gesture.dragging_scroll_) {
        domains_.gesture.pressed_ = false;
        domains_.gesture.press_inside_ = false;
        domains_.gesture.pressed_hit_ = {};
        domains_.gesture.pressed_file_.clear();
        domains_.gesture.dragging_scroll_ = false;
        domains_.content.scroll_velocity_ = 0.0f;
        host_.Invalidate();
    }
    peers_.input->ArmPeekLeaveIfPointerOutside();
    domains_.presentation.idle_from_ = AnimationClockSeconds();
}

void IslandInput::OnHoverEnterTimer() {
    domains_.gesture.hover_enter_armed_ = false;
    if (domains_.gesture.cursor_inside_ && domains_.presentation.state_ == IslandState::Compact && !domains_.presentation.morphing_ &&
        !domains_.gesture.peek_suppressed_ && !domains_.gesture.resume_hover_guard_ && peers_.input->HasPeekContent() &&
        host_.interactive()) {
        peers_.state_machine->SetState(IslandState::Peek);
    }
}

void IslandInput::OnHoverLeaveTimer() {
    domains_.gesture.hover_leave_armed_ = false;
    if (!domains_.gesture.cursor_inside_ && domains_.presentation.state_ == IslandState::Peek && !domains_.presentation.morphing_ && !domains_.gesture.pressed_) {
        peers_.state_machine->SetState(IslandState::Compact);
    }
}

void IslandInput::OnHoverAuditTimer() {
    if (domains_.presentation.state_ != IslandState::Compact && domains_.presentation.state_ != IslandState::Peek) {
        peers_.input->StopHoverAudit();
        return;
    }
    if (host_.presence_state() == PresenceState::Hidden || host_.presence_state() == PresenceState::Leaving) {
        peers_.input->StopHoverAudit();
        return;
    }
    if (!host_.interactive()) {
        // 入场完成后再判定；巡检保留，接住呈现切换期间被吞掉的展开意图
        return;
    }
    if (domains_.presentation.morphing_ || domains_.gesture.pressed_ || domains_.gesture.seeking_ || domains_.gesture.dragging_scroll_) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT rect{};
    GetWindowRect(host_.window_handle(), &rect);
    const bool inside = PtInRect(&rect, cursor) != FALSE;
    if (domains_.presentation.state_ == IslandState::Peek) {
        if (inside) {
            domains_.gesture.cursor_inside_ = true;
            return;
        }
        // 窗口形变可能让系统漏发 WM_MOUSELEAVE，以真实指针位置为准补发离开处理，
        // 并复位一次性跟踪位，保证下一次进入后离开仍能正常通知
        host_.ResetMouseTracking();
        peers_.input->OnMouseLeave();
        if (domains_.presentation.state_ == IslandState::Peek && !domains_.gesture.hover_leave_armed_) {
            domains_.gesture.hover_leave_armed_ = true;
            SetTimer(host_.window_handle(), island_timers::kHoverLeave, island_timing::kPeekLeaveMs, nullptr);
        }
        return;
    }
    // 胶囊态：兜住离开消息丢失后的抑制残留，以及形变/呈现切换吞掉的展开意图
    if (!inside) {
        domains_.gesture.resume_hover_guard_ = false;
    }
    if (domains_.gesture.resume_hover_guard_) {
        domains_.gesture.cursor_inside_ = inside;
        return;
    }
    if (!inside) {
        host_.ResetMouseTracking();
        if (domains_.gesture.cursor_inside_) {
            peers_.input->OnMouseLeave();
        } else {
            // 系统漏发离开时抑制标记会永久为真，导致再次悬浮永远不展开
            domains_.gesture.peek_suppressed_ = false;
        }
        peers_.input->StopHoverAudit();
        return;
    }
    domains_.gesture.cursor_inside_ = true;
    const double now = AnimationClockSeconds();
    if (domains_.gesture.hover_inside_since_ <= 0.0) {
        domains_.gesture.hover_inside_since_ = now;
    }
    const bool long_hover =
        now - domains_.gesture.hover_inside_since_ >=
        static_cast<double>(island_timing::kHoverMaxDwellMs) / 1000.0;
    if (!domains_.gesture.peek_suppressed_ && !domains_.gesture.resume_hover_guard_ && peers_.input->HasPeekContent() &&
        (long_hover || !domains_.gesture.hover_enter_armed_)) {
        if (long_hover) {
            // 持续在岛内移动超过兜底时长：直接进入速览，避免抖动无限推迟
            peers_.state_machine->SetState(IslandState::Peek);
        } else {
            // 意图计时一旦被切换吞掉不会自行恢复，这里按真实悬停重新布防
            domains_.gesture.hover_intent_x_ = domains_.gesture.cursor_x_;
            domains_.gesture.hover_intent_y_ = domains_.gesture.cursor_y_;
            domains_.gesture.hover_intent_valid_ = true;
            domains_.gesture.hover_enter_armed_ = true;
            SetTimer(host_.window_handle(), island_timers::kHoverEnter, island_timing::kPeekIntentMs, nullptr);
        }
    }
}

void IslandInput::MoveKeyboardFocus(int delta) {
    if (domains_.presentation.state_ != IslandState::Expanded) {
        return;
    }
    const int count = peers_.content_controller->ItemCountFor(domains_.content.tab_);
    const int next = input::StepFocus(domains_.gesture.keyboard_index_, count, delta);
    if (next < 0) {
        domains_.gesture.keyboard_index_ = -1;
        return;
    }
    domains_.gesture.keyboard_index_ = next;
    // 键盘焦点复用悬停通道：暂存格与列表行都按 hover_row_ 绘制选中背景，
    // 指针进入时由 OnMouseMove 清空本索引，两种输入不叠加两套高亮
    domains_.gesture.hover_row_ = next;
    domains_.gesture.hover_id_ = -1;
    domains_.gesture.hover_.Reset();
    // 焦点必须始终可见：按行几何把滚动偏移夹取到包含该条目的最小位移，
    // 键盘步进不做平滑追赶，避免焦点先越过视口再滚回
    const IslandLayout layout = peers_.geometry->CurrentLayout();
    float* target = peers_.geometry->ScrollTarget(domains_.content.tab_);
    const float max_scroll = peers_.geometry->MaxScrollFor(domains_.content.tab_);
    const float scroll = ScrollToRevealRow(
        next, layout.columns, layout.row_height, layout.row_gap, layout.list.height(),
        *target, max_scroll);
    if (std::abs(scroll - *target) > 0.01f) {
        *target = scroll;
        *peers_.geometry->ScrollValue(domains_.content.tab_) = scroll;
        domains_.content.scroll_velocity_ = 0.0f;
    }
    host_.Invalidate();
}

void IslandInput::ActivateKeyboardFocus() {
    if (domains_.presentation.state_ != IslandState::Expanded ||
        domains_.gesture.keyboard_index_ < 0) {
        return;
    }
    peers_.menu_controller->OpenKeyboardMenu();
}

}  // namespace gw
