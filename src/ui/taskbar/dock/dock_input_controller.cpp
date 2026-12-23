#include "ui/taskbar/dock/dock_input_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/geometry/geometry.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <algorithm>
#include <cmath>

namespace gw {

bool DockInputController::HitTest(POINT client) const {
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width = static_cast<float>(view_.window_rect().right - view_.window_rect().left) * 96.0f / unit;
    const float height = static_cast<float>(view_.window_rect().bottom - view_.window_rect().top) * 96.0f / unit;
    const RectF content{metric::kWindowPad, metric::kWindowPad, width - metric::kWindowPad,
                        height - metric::kWindowPad};
    return RoundedRectContains(content, metric::kDockRadius, x, y);
}

bool DockInputController::IsInteractive(POINT client) const {
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    return HitDockBrand(domains_.layout.layout_, x, y) || HitDockCell(domains_.layout.layout_, x, y) >= 0;
}

void DockInputController::UpdateHoverFromPoint(float x, float y) {
    const int cell = HitDockCell(domains_.layout.layout_, x, y);
    const bool brand = cell < 0 && HitDockBrand(domains_.layout.layout_, x, y);
    const int next_hover = cell;
    const bool next_brand = brand;
    const DockApp* app = next_hover >= 0 ? view_.app_at(next_hover) : nullptr;
    const std::wstring next_key = app != nullptr ? app->key : std::wstring();
    if (domains_.session.preview_ != nullptr && domains_.session.preview_->holding(domains_.interaction.hover_key_) && next_hover < 0 && !next_brand) {
        // 指针仍在任务栏内部的过渡边距（图标上方的空白）：保留当前悬停目标，
        // 让指针可以平滑移动到预览面板；真正离开由预览驻留判定统一裁决。
        return;
    }
    if (next_hover == domains_.interaction.hover_model_ && next_brand == domains_.interaction.hover_brand_ &&
        next_key == domains_.interaction.hover_key_) {
        return;
    }
    domains_.interaction.hover_model_ = next_hover;
    domains_.interaction.hover_brand_ = next_brand;
    domains_.interaction.hover_key_ = next_key;
    const int id = domains_.interaction.hover_brand_ ? 0 : (domains_.interaction.hover_model_ >= 0 ? domains_.interaction.hover_model_ + 1 : -1);
    domains_.interaction.hover_.Set(id);
    // 悬停目标变化：先撤下旧提示与旧预览，再按新目标重新布防
    peers_.tooltip->HideTooltip();
    peers_.preview->NotifyPreviewHover(app);
    peers_.tooltip->ArmTooltipTimer();
    view_.RequestFrames();
    view_.Invalidate();
}

void DockInputController::OnMouseMove(POINT point) {
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    domains_.interaction.cursor_x_ = x;
    domains_.interaction.cursor_y_ = y;
    domains_.interaction.cursor_inside_ = true;
    // 光标每移动一次都推进帧循环，让弹簧倍率连续跟随而不是等悬停目标切换
    view_.RequestFrames();

    if (domains_.interaction.pressed_ && !domains_.interaction.dragging_ && domains_.interaction.pressed_model_ >= 0) {
        POINT cursor{};
        GetCursorPos(&cursor);
        const int dx = cursor.x - domains_.interaction.press_screen_.x;
        const int dy = cursor.y - domains_.interaction.press_screen_.y;
        if (dx * dx + dy * dy >= 25) {
            StartReorder();
        }
    }
    if (domains_.interaction.dragging_) {
        UpdateReorder(x);
        return;
    }
    UpdateHoverFromPoint(x, y);
    // 同一图标内移动不会改变悬停目标，必须在此补布防，否则提示被隐藏后不再出现
    peers_.tooltip->ArmTooltipTimer();
    view_.RequestFrames();
}

void DockInputController::OnMouseLeave() {
    domains_.interaction.cursor_inside_ = false;
    // 离开后仍要推进弹簧回落到静止倍率
    view_.RequestFrames();
    peers_.tooltip->DisarmTooltipTimer();
    if (domains_.interaction.pressed_ || domains_.interaction.dragging_) {
        return;
    }
    if (domains_.session.preview_ != nullptr && domains_.session.preview_->holding(domains_.interaction.hover_key_)) {
        // 指针进入预览面板期间保持任务栏选中态与放大；
        // 是否真正离开由预览的驻留判定统一裁决，避免跨窗口间隙误清状态。
        return;
    }
    if (domains_.interaction.hover_model_ >= 0 || domains_.interaction.hover_brand_) {
        domains_.interaction.hover_model_ = -1;
        domains_.interaction.hover_brand_ = false;
        domains_.interaction.hover_key_.clear();
        domains_.interaction.hover_.Set(-1);
        peers_.tooltip->HideTooltip();
        view_.RequestFrames();
        view_.Invalidate();
    }
}

void DockInputController::OnLeftButtonDown(POINT point) {
    if (!HitTest(point)) {
        return;
    }
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const int cell = HitDockCell(domains_.layout.layout_, x, y);
    const bool brand = cell < 0 && HitDockBrand(domains_.layout.layout_, x, y);
    if (cell < 0 && !brand) {
        return;
    }
    domains_.interaction.pressed_ = true;
    domains_.interaction.pressed_model_ = cell;
    domains_.interaction.pressed_brand_ = brand;
    if (brand) {
        // 徽记是展示元素：按下只触发一次振翅脉冲，不执行任何导航动作
        domains_.appearance.logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse);
    }
    const DockApp* pressed_app = cell >= 0 ? view_.app_at(cell) : nullptr;
    domains_.interaction.pressed_key_ = pressed_app != nullptr ? pressed_app->key : std::wstring();
    GetCursorPos(&domains_.interaction.press_screen_);
    SetCapture(view_.window_handle());
    peers_.tooltip->HideTooltip();
    peers_.preview->DismissPreview(true);
    view_.Invalidate();
}

bool DockInputController::OnLeftButtonUp(POINT point) {
    if (!domains_.interaction.pressed_ && !domains_.interaction.dragging_) {
        return false;
    }
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const std::wstring pressed_key = domains_.interaction.pressed_key_;
    const bool was_dragging = domains_.interaction.dragging_;

    domains_.interaction.pressed_ = false;
    domains_.interaction.pressed_model_ = -1;
    domains_.interaction.pressed_brand_ = false;
    domains_.interaction.pressed_key_.clear();

    if (was_dragging) {
        // 拖离任务栏后释放即取消固定；落在栏内则按新顺序落位
        FinishReorder(ReleasedOutside(point));
    } else {
        if (!pressed_key.empty()) {
            // 以稳定键判定点击目标：模型重建导致下标移动也不会激活错误应用
            const int cell = HitDockCell(domains_.layout.layout_, x, y);
            const DockApp* app = cell >= 0 ? view_.app_at(cell) : nullptr;
            if (app != nullptr && app->key == pressed_key) {
                DockHost* host = &services_.host;
                const DockApp target = *app;
                if (app->running) {
                    domains_.session.commands_.Post([host, target] { host->DockActivate(target); });
                } else {
                    domains_.interaction.launch_model_ = cell;
                    domains_.interaction.launch_key_ = app->key;
                    domains_.interaction.launch_started_ = AnimationClockSeconds();
                    domains_.interaction.launch_animating_ = true;
                    view_.RequestFrames();
                    domains_.session.commands_.Post([host, target] { host->DockLaunch(target); });
                }
            }
        }
    }

    domains_.interaction.releasing_capture_ = true;
    if (GetCapture() == view_.window_handle()) {
        ReleaseCapture();
    }
    domains_.interaction.releasing_capture_ = false;
    view_.RequestFrames();
    peers_.tooltip->ArmTooltipTimer();
    view_.Invalidate();
    return true;
}

void DockInputController::OnRightClick(POINT point) {
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(point.x) * 96.0f / unit;
    const float y = static_cast<float>(point.y) * 96.0f / unit;
    const int cell = HitDockCell(domains_.layout.layout_, x, y);
    if (cell < 0) {
        return;
    }
    const DockApp* app = view_.app_at(cell);
    if (app == nullptr) {
        return;
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(view_.window_handle(), &window);
    // 菜单以图标为锚：水平居中于该图标，竖直从图标上沿展开
    POINT anchor{cursor.x, window.top};
    for (const auto& candidate : domains_.layout.layout_.cells) {
        if (candidate.model_index == cell) {
            const RECT icon = view_.icon_screen_rect(candidate);
            anchor = POINT{(icon.left + icon.right) / 2, icon.top};
            break;
        }
    }
    peers_.menu->OpenMenuForApp(*app, anchor);
}

void DockInputController::OnCaptureChanged() {
    if (domains_.interaction.releasing_capture_) {
        return;
    }
    if (domains_.interaction.pressed_ || domains_.interaction.dragging_) {
        CancelInteraction();
    }
}

void DockInputController::StartReorder() {
    const int index = view_.find_model_index_by_key(domains_.interaction.pressed_key_);
    const DockApp* app = index >= 0 ? view_.app_at(index) : nullptr;
    if (app == nullptr || !app->pinned || app->pinned_index < 0) {
        return;
    }
    domains_.interaction.dragging_ = true;
    domains_.interaction.drag_key_ = app->key;
    domains_.interaction.drag_from_pinned_ = app->pinned_index;
    domains_.interaction.drag_model_ = index;
    domains_.interaction.drag_insert_ = domains_.interaction.drag_from_pinned_;
    domains_.interaction.drag_x_ = domains_.interaction.cursor_x_;
    domains_.interaction.hover_model_ = -1;
    domains_.interaction.hover_brand_ = false;
    domains_.interaction.hover_key_.clear();
    domains_.interaction.hover_.Set(-1);
    peers_.tooltip->HideTooltip();
    peers_.preview->DismissPreview(true);
    view_.RequestFrames();
    view_.Invalidate();
}

void DockInputController::UpdateReorder(float x) {
    // 溢出滚动时拖动范围收敛到可视区：靠近边缘先自动滚动，再解析插入位置
    if (domains_.layout.layout_.scroll_max > 0.0f && domains_.layout.layout_.viewport.width() > 0.0f) {
        constexpr float kEdge = 26.0f;
        const float left_edge = domains_.layout.layout_.viewport.left + kEdge;
        const float right_edge = domains_.layout.layout_.viewport.right - kEdge;
        if (x < left_edge) {
            ScrollDockBy((x - left_edge) * 0.9f);
        } else if (x > right_edge) {
            ScrollDockBy((x - right_edge) * 0.9f);
        }
    }
    float left = metric::kWindowPad + metric::kDockPadX;
    float right = metric::kWindowPad + std::max(metric::kDockPadX,
                                                domains_.layout.width_current_ - metric::kWindowPad -
                                                    metric::kDockPadX);
    if (domains_.layout.layout_.scroll_max > 0.0f && domains_.layout.layout_.viewport.width() > 0.0f) {
        left = domains_.layout.layout_.viewport.left;
        right = domains_.layout.layout_.viewport.right;
    }
    domains_.interaction.drag_x_ = std::clamp(x, left, right);
    domains_.interaction.drag_insert_ = PinnedInsertionIndex(domains_.layout.layout_, domains_.interaction.drag_x_);
    view_.RequestFrames();
    view_.Invalidate();
}

void DockInputController::ScrollDockBy(float delta_dip) {
    if (domains_.layout.layout_.scroll_max <= 0.0f) {
        return;
    }
    const float next = std::clamp(domains_.layout.scroll_offset_ + delta_dip, 0.0f, domains_.layout.layout_.scroll_max);
    if (std::abs(next - domains_.layout.scroll_offset_) < 0.5f) {
        return;
    }
    domains_.layout.scroll_offset_ = next;
    domains_.layout.layout_ = ComputeDockLayout(domains_.model.model_, view_.max_width_dip(), domains_.layout.scroll_offset_);
    domains_.layout.scroll_offset_ = domains_.layout.layout_.scroll_offset;
    // 溢出滚动后图标格位整体位移，旧预览的锚点与卡片已不对应，直接收起
    peers_.preview->DismissPreview(false);
    view_.Invalidate();
}

void DockInputController::OnMouseWheel(POINT point, int delta) {
    (void)point;
    if (domains_.layout.layout_.scroll_max <= 0.0f || delta == 0) {
        return;
    }
    // 滚轮向上查看前面的图标，向下查看后面的图标
    ScrollDockBy(delta > 0 ? -48.0f : 48.0f);
}

void DockInputController::FinishReorder(bool leave_dock) {
    if (!domains_.interaction.dragging_) {
        return;
    }
    const int from = domains_.interaction.drag_from_pinned_;
    const int insert = domains_.interaction.drag_insert_;
    const std::wstring key = domains_.interaction.drag_key_;
    int to = insert > from ? insert - 1 : insert;
    to = std::clamp(to, 0, std::max(0, domains_.model.model_.pinned_count - 1));

    // 记录释放瞬间每个图标的视觉中心：模型更新后按稳定键换算位移，落位才是连续动画
    domains_.layout.settle_from_.clear();
    domains_.layout.settle_from_.reserve(domains_.model.model_.apps.size());
    for (size_t i = 0; i < domains_.model.model_.apps.size() && i < domains_.layout.layout_.cells.size(); ++i) {
        const float shift = i < domains_.layout.shifts_.size() ? domains_.layout.shifts_[i] : 0.0f;
        const float center =
            (domains_.layout.layout_.cells[i].cell.left + domains_.layout.layout_.cells[i].cell.right) * 0.5f + shift;
        domains_.layout.settle_from_.emplace_back(domains_.model.model_.apps[i].key, center);
    }
    for (auto& entry : domains_.layout.settle_from_) {
        if (entry.first == key) {
            // 被拖图标拖动期间跟随光标浮动，落位从释放位置开始而不是原格位
            entry.second = domains_.interaction.drag_x_;
        }
    }

    domains_.interaction.dragging_ = false;
    domains_.interaction.drag_key_.clear();
    domains_.interaction.drag_from_pinned_ = -1;
    domains_.interaction.drag_model_ = -1;
    domains_.interaction.drag_insert_ = -1;
    if (from < 0 || leave_dock) {
        // 取消固定：图标直接从栏内消失，不做落位位移；排序不变
        domains_.layout.settle_from_.clear();
        for (float& shift : domains_.layout.shifts_) {
            shift = 0.0f;
        }
        view_.Invalidate();
        if (leave_dock && from >= 0) {
            DockHost* host = &services_.host;
            domains_.session.commands_.Post([host, key] { host->DockUnpin(key); });
        }
        return;
    }
    if (to != from) {
        // 宿主动作入队：SetModel 在事件返回后结算，消费 settle_from_ 并生成落位位移
        DockHost* host = &services_.host;
        domains_.session.commands_.Post([host, from, to] { host->DockMovePinned(from, to); });
    }
    if (!domains_.layout.settle_from_.empty()) {
        // 原地释放（或宿主拒绝移动）：同样从释放位置缓动回格位
        ApplySettleOffsets();
    }
    view_.RequestFrames();
    view_.Invalidate();
}

void DockInputController::ApplySettleOffsets() {
    if (domains_.layout.settle_from_.empty()) {
        return;
    }
    if (domains_.layout.shifts_.size() != domains_.model.model_.apps.size()) {
        domains_.layout.shifts_.assign(domains_.model.model_.apps.size(), 0.0f);
    }
    for (size_t i = 0; i < domains_.model.model_.apps.size() && i < domains_.layout.layout_.cells.size(); ++i) {
        const float center = (domains_.layout.layout_.cells[i].cell.left + domains_.layout.layout_.cells[i].cell.right) * 0.5f;
        float released = center;
        for (const auto& entry : domains_.layout.settle_from_) {
            if (entry.first == domains_.model.model_.apps[i].key) {
                released = entry.second;
                break;
            }
        }
        domains_.layout.shifts_[i] = released - center;
    }
    domains_.layout.settle_from_.clear();
}

bool DockInputController::ReleasedOutside(POINT client) const {
    const float unit = static_cast<float>(view_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const float width =
        static_cast<float>(view_.window_rect().right - view_.window_rect().left) * 96.0f / unit;
    const float height =
        static_cast<float>(view_.window_rect().bottom - view_.window_rect().top) * 96.0f / unit;
    // 容差避免排序时的轻微越界被误判为拖出，只有明显离开玻璃表面才取消固定
    constexpr float kTolerance = 18.0f;
    return x < -kTolerance || y < -kTolerance || x > width + kTolerance ||
           y > height + kTolerance;
}

void DockInputController::CancelInteraction() {
    domains_.interaction.pressed_ = false;
    domains_.interaction.pressed_model_ = -1;
    domains_.interaction.pressed_key_.clear();
    domains_.interaction.pressed_brand_ = false;
    domains_.interaction.dragging_ = false;
    domains_.interaction.drag_key_.clear();
    domains_.interaction.drag_from_pinned_ = -1;
    domains_.interaction.drag_model_ = -1;
    domains_.interaction.drag_insert_ = -1;
    for (float& shift : domains_.layout.shifts_) {
        shift = 0.0f;
    }
    domains_.interaction.releasing_capture_ = true;
    if (GetCapture() == view_.window_handle()) {
        ReleaseCapture();
    }
    domains_.interaction.releasing_capture_ = false;
    peers_.tooltip->HideTooltip();
    peers_.preview->DismissPreview(true);
    view_.Invalidate();
}

}  // namespace gw
