#include "ui/taskbar/preview_window.h"

#include "platform/log.h"
#include "ui/core/frame_clock.h"
#include "ui/core/geometry.h"

#include <dwmapi.h>

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 可注册实时缩略图的条件：可见、未被 DWM cloak、客户区尺寸有效。
// 最小化窗口不做排除：DWM 会保留最后一帧画面，这正是原生任务栏预览的表现；
// 只有 cloaked（其他虚拟桌面、最小化的 UWP 等）不参与合成，改由图标占位。
bool SourceEligible(HWND hwnd, float* aspect) {
    if (hwnd == nullptr || !IsWindow(hwnd) || !IsWindowVisible(hwnd)) {
        return false;
    }
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) &&
        cloaked != 0) {
        return false;
    }
    RECT client{};
    if (!GetClientRect(hwnd, &client)) {
        return false;
    }
    const int width = static_cast<int>(client.right - client.left);
    const int height = static_cast<int>(client.bottom - client.top);
    if (width <= 0 || height <= 0) {
        return false;
    }
    if (aspect != nullptr) {
        *aspect = static_cast<float>(width) / static_cast<float>(height);
    }
    return true;
}

}  // namespace

PreviewWindow::PreviewWindow(Graphics& graphics)
    : CompositedWindow(graphics, kPreviewClass) {
    SetThemeTokens(ResolveTheme(ThemeKind::Glass, Tone::Dark, SurfaceRole::Preview,
                                SceneSample{}, Tone::Dark),
                   false);
    palette_ = MakeWindowPalette(theme_tokens());
}

PreviewWindow::~PreviewWindow() {
    open_ = false;
    hosts_shown_ = false;
    thumbs_.ReleaseAll();
}

bool PreviewWindow::CreateInstance() {
    // 悬浮任务栏位于桌面层，预览必须置顶且不激活，否则只会有缩略图悬空可见
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE)) {
        return false;
    }
    SetGlassFrameInset(metric::kWindowPad, metric::kPreviewRadius);
    thumbs_.SetBackground(theme_tokens().surface.well);
    return true;
}

void PreviewWindow::OnThemeApplied(const ThemeTokens& tokens) {
    palette_ = MakeWindowPalette(tokens);
    thumbs_.SetBackground(tokens.surface.well);
}

void PreviewWindow::Present(const DockApp& app,
                            POINT anchor,
                            const ShellEnvironment& environment) {
    if (app.windows.empty()) {
        return;
    }
    app_ = app;
    windows_.clear();
    windows_.reserve(app.windows.size());
    for (const auto& window : app.windows) {
        windows_.push_back(PreviewWindowEntry{window.hwnd, window.title});
    }
    scroll_offset_ = 0;
    closing_until_.clear();
    ClearHover();
    anchor_ = anchor;
    work_ = environment.work;
    environment_dpi_ = environment.dpi > 0 ? environment.dpi : 96;
    SetMonitorDpi(environment_dpi_);
    RebuildLayout();
    ApplyBounds();
    open_ = true;
    hosts_shown_ = false;
    thumbs_.ReleaseAll();
    RevealFadeIn(POINT{anchor_.x, final_rect().bottom}, 0.30f);
}

void PreviewWindow::SyncApp(const DockApp& app) {
    if (leaving()) {
        return;
    }
    const uint64_t previous_icon = app_.icon ? app_.icon->id : 0;
    const uint64_t next_icon = app.icon ? app.icon->id : 0;
    // 无关应用启动等模型变化也会触发同步：内容完全一致时不做任何重排与重绘
    if (!windows_.empty() && app.key == app_.key && app.name == app_.name &&
        app.windows == app_.windows && previous_icon == next_icon) {
        return;
    }
    app_ = app;
    std::vector<PreviewWindowEntry> incoming;
    incoming.reserve(app.windows.size());
    for (const auto& window : app.windows) {
        incoming.push_back(PreviewWindowEntry{window.hwnd, window.title});
    }
    const size_t previous_count = windows_.size();
    ReconcilePreviewWindows(windows_, incoming);
    PruneClosing();
    if (windows_.empty()) {
        if (on_exhausted) {
            on_exhausted();
        }
        return;
    }
    if (windows_.size() != previous_count) {
        // 窗口增删会让卡片下标整体位移，悬停渐变必须重置，否则旧高亮会
        // 在新下标对应的另一张卡片上淡出，形成一次错位闪烁。
        hover_.Reset();
        hover_window_ = -1;
        hover_close_ = false;
        pressed_window_ = -1;
        pressed_close_ = false;
    }
    RebuildLayout();
    ApplyBounds();
    if (pressed_window_ >= static_cast<int>(windows_.size())) {
        pressed_window_ = -1;
        pressed_close_ = false;
    }
    // 标题变化等非结构更新不应该打断正在悬停的卡片：只按新布局重算命中，
    // 由 HoverFade 自身决定是否需要淡入淡出。
    RefreshHoverFromCursor();
    if (open_ && hosts_shown_) {
        RefreshHosts();
    }
    Refresh();
}

void PreviewWindow::Reanchor(POINT anchor, const ShellEnvironment& environment) {
    anchor_ = anchor;
    work_ = environment.work;
    environment_dpi_ = environment.dpi > 0 ? environment.dpi : 96;
    SetMonitorDpi(environment_dpi_);
    RebuildLayout();
    ApplyBounds();
    if (open_ && hosts_shown_) {
        RefreshHosts();
    }
    RefreshHoverFromCursor();
    Refresh();
}

void PreviewWindow::Dismiss(bool immediate) {
    if (!open_ && !presented() && !leaving()) {
        return;
    }
    open_ = false;
    hosts_shown_ = false;
    // 缩略图宿主无法随面板一起淡出，必须在退场开始前整体撤下
    thumbs_.ReleaseAll();
    ClearHover();
    if (immediate) {
        RevealOutNow();
    } else {
        RevealOut();
    }
}

bool PreviewWindow::holding(const std::wstring& key) const {
    return occupying() && !key.empty() && app_.key == key;
}

bool PreviewWindow::occupying() const {
    return open_ || presented() || leaving();
}

void PreviewWindow::ProbeThumbnails() {
    if (!hosts_shown_) {
        return;
    }
    if (thumbs_.Probe()) {
        // 探活失败会隐藏对应宿主，面板需要立即补上占位图标
        Refresh();
    }
}

void PreviewWindow::RebuildLayout() {
    const unsigned dpi = environment_dpi_ > 0 ? environment_dpi_ : 96;
    const float work_width_dip =
        static_cast<float>(work_.right - work_.left) * 96.0f / static_cast<float>(dpi);
    layout_ = ComputePreviewLayout(static_cast<int>(windows_.size()), scroll_offset_,
                                   std::max(0.0f, work_width_dip));
    scroll_offset_ = layout_.scroll_offset;
}

void PreviewWindow::ApplyBounds() {
    const unsigned dpi = environment_dpi_ > 0 ? environment_dpi_ : 96;
    SetMonitorDpi(dpi);
    const float scale = static_cast<float>(dpi) / 96.0f;
    // 布局宽度已包含窗口四周的抗锯齿边，窗口尺寸直接按布局换算
    const int width =
        std::max(1, static_cast<int>(std::lround(layout_.width_dip * scale)));
    const int height =
        std::max(1, static_cast<int>(std::lround(layout_.height_dip * scale)));
    const int margin = static_cast<int>(std::lround(metric::kPreviewScreenMargin * scale));
    int x = anchor_.x - width / 2;
    x = ClampAxis(x, static_cast<int>(work_.left) + margin,
                  static_cast<int>(work_.right) - margin - width);
    // 间距按玻璃边到玻璃边计算：窗口自身还有 kWindowPad 的抗锯齿边
    const int bottom =
        anchor_.y - static_cast<int>(std::lround(
                        (metric::kPreviewDockGap - metric::kWindowPad) * scale));
    int top = bottom - height;
    const int work_top = static_cast<int>(work_.top) +
                         static_cast<int>(std::lround(4.0f * scale));
    if (top < work_top) {
        top = work_top;
    }
    // 纯标题刷新不应该反复提交同一几何：只有位置尺寸真的变化才重设窗口
    if (presence() == Presence::Hidden || presence() == Presence::Shown) {
        const RECT current = final_rect();
        const RECT next{x, top, x + width, top + height};
        if (EqualRect(&current, &next) != FALSE) {
            return;
        }
    }
    SetGlassFrameInset(metric::kWindowPad, metric::kPreviewRadius, x, top, width, height);
}

void PreviewWindow::RefreshHosts() {
    std::vector<PreviewThumbnailLayer::Request> requests;
    requests.reserve(layout_.cards.size());
    const RECT panel = final_rect();
    for (const auto& card : layout_.cards) {
        if (card.window_index < 0 ||
            card.window_index >= static_cast<int>(windows_.size())) {
            continue;
        }
        const HWND hwnd = windows_[static_cast<size_t>(card.window_index)].hwnd;
        float aspect = 0.0f;
        if (!SourceEligible(hwnd, &aspect)) {
            continue;
        }
        const RectF thumb = FitPreviewThumb(card.well, aspect);
        requests.push_back(PreviewThumbnailLayer::Request{
            hwnd, PreviewRectToPixels(thumb, panel.left, panel.top, dpi())});
    }
    thumbs_.Sync(requests);
    // 每次同步后重新压一次层级：新建或移动的宿主必须紧贴面板之上，
    // 否则置顶带内的相对顺序可能把宿主留在面板下方，表现为“只有面板没有实时画面”。
    if (hosts_shown_) {
        thumbs_.ShowAbove(hwnd());
    }
}

void PreviewWindow::ShowThumbnails() {
    if (!open_ || hosts_shown_ || windows_.empty()) {
        return;
    }
    RefreshHosts();
    thumbs_.ShowAbove(hwnd());
    hosts_shown_ = true;
    Log::Info("预览缩略图: 窗口=" + std::to_string(windows_.size()) + " 卡片=" +
              std::to_string(layout_.cards.size()) + " 实时=" +
              std::to_string(thumbs_.ActiveCount()));
}

void PreviewWindow::UpdateHover(POINT point) {
    const float x = DipX(point);
    const float y = DipY(point);
    const int close = HitPreviewClose(layout_, x, y);
    const int card = close >= 0 ? close : HitPreviewCard(layout_, x, y);
    const bool close_hover = close >= 0;
    if (card == hover_window_ && close_hover == hover_close_) {
        return;
    }
    hover_window_ = card;
    hover_close_ = close_hover;
    hover_.Set(card >= 0 ? card + 1 : -1);
    StartFrames();
    Refresh();
}

void PreviewWindow::RefreshHoverFromCursor() {
    if (!cursor_inside_) {
        return;
    }
    POINT point{};
    GetCursorPos(&point);
    ScreenToClient(hwnd(), &point);
    last_cursor_ = point;
    RECT client{};
    GetClientRect(hwnd(), &client);
    if (PtInRect(&client, point) == FALSE) {
        ClearHover();
        Refresh();
        return;
    }
    UpdateHover(point);
}

void PreviewWindow::ClearHover() {
    const bool had = hover_.current() != -1 || hover_.moving();
    hover_window_ = -1;
    hover_close_ = false;
    pressed_window_ = -1;
    pressed_close_ = false;
    if (had) {
        hover_.Set(-1);
        StartFrames();
    }
}

void PreviewWindow::PruneClosing() {
    const double now = AnimationClockSeconds();
    for (auto it = closing_until_.begin(); it != closing_until_.end();) {
        if (!IsWindow(it->first) || now >= it->second) {
            it = closing_until_.erase(it);
        } else {
            ++it;
        }
    }
}

bool PreviewWindow::Closing(HWND hwnd) const {
    const auto found = closing_until_.find(hwnd);
    return found != closing_until_.end() && AnimationClockSeconds() < found->second;
}

int PreviewWindow::CloseAt(POINT point) const {
    const int index = HitPreviewClose(layout_, DipX(point), DipY(point));
    if (index < 0 || hover_window_ != index) {
        return -1;
    }
    return index;
}

float PreviewWindow::DipX(POINT point) const {
    const unsigned unit = dpi();
    return static_cast<float>(point.x) * 96.0f / static_cast<float>(unit > 0 ? unit : 96);
}

float PreviewWindow::DipY(POINT point) const {
    const unsigned unit = dpi();
    return static_cast<float>(point.y) * 96.0f / static_cast<float>(unit > 0 ? unit : 96);
}

bool PreviewWindow::HitTest(POINT client) const {
    const float x = DipX(client);
    const float y = DipY(client);
    const unsigned unit = dpi() > 0 ? dpi() : 96;
    const float width =
        static_cast<float>(final_rect().right - final_rect().left) * 96.0f /
        static_cast<float>(unit);
    const float height =
        static_cast<float>(final_rect().bottom - final_rect().top) * 96.0f /
        static_cast<float>(unit);
    const RectF content{metric::kWindowPad, metric::kWindowPad,
                        std::max(metric::kWindowPad, width - metric::kWindowPad),
                        std::max(metric::kWindowPad, height - metric::kWindowPad)};
    return RoundedRectContains(content, metric::kPreviewRadius, x, y);
}

bool PreviewWindow::IsInteractive(POINT client) const {
    const float x = DipX(client);
    const float y = DipY(client);
    return HitPreviewCard(layout_, x, y) >= 0 || HitPreviewClose(layout_, x, y) >= 0;
}

bool PreviewWindow::IsBlocked(POINT client) const {
    const int index = HitPreviewClose(layout_, DipX(client), DipY(client));
    if (index < 0 || index >= static_cast<int>(windows_.size())) {
        return false;
    }
    return Closing(windows_[static_cast<size_t>(index)].hwnd);
}

void PreviewWindow::OnLeftButtonDown(POINT point) {
    pressed_window_ = -1;
    pressed_close_ = false;
    const int close = CloseAt(point);
    if (close >= 0) {
        pressed_window_ = close;
        pressed_close_ = true;
        Refresh();
        return;
    }
    const int card = HitPreviewCard(layout_, DipX(point), DipY(point));
    if (card >= 0) {
        pressed_window_ = card;
        Refresh();
    }
}

bool PreviewWindow::OnLeftButtonUp(POINT point) {
    if (pressed_window_ < 0) {
        return false;
    }
    const int index = pressed_window_;
    const bool close = pressed_close_;
    pressed_window_ = -1;
    pressed_close_ = false;
    if (index < 0 || index >= static_cast<int>(windows_.size())) {
        Refresh();
        return true;
    }
    const float x = DipX(point);
    const float y = DipY(point);
    if (close) {
        if (CloseAt(point) != index) {
            Refresh();
            return true;
        }
        const HWND hwnd = windows_[static_cast<size_t>(index)].hwnd;
        if (!Closing(hwnd)) {
            closing_until_[hwnd] = AnimationClockSeconds() + 0.9;
            if (on_close) {
                on_close(hwnd);
            }
        }
        Refresh();
        return true;
    }
    if (HitPreviewCard(layout_, x, y) != index) {
        Refresh();
        return true;
    }
    const HWND hwnd = windows_[static_cast<size_t>(index)].hwnd;
    if (on_activate) {
        // 回调内会立即收起面板并清空成员，之后不得再访问任何状态
        on_activate(hwnd);
    }
    return true;
}

void PreviewWindow::OnRightClick(POINT point) {
    const int index = HitPreviewCard(layout_, DipX(point), DipY(point));
    if (index < 0 || index >= static_cast<int>(windows_.size())) {
        return;
    }
    const PreviewCardLayout* target = nullptr;
    for (const auto& card : layout_.cards) {
        if (card.window_index == index) {
            target = &card;
            break;
        }
    }
    if (target == nullptr) {
        return;
    }
    const float scale = static_cast<float>(dpi()) / 96.0f;
    const POINT screen{
        final_rect().left + static_cast<LONG>(std::lround(target->card.left * scale)),
        final_rect().top + static_cast<LONG>(std::lround(target->card.top * scale))};
    const DockApp app = app_;
    if (on_context) {
        on_context(app, screen);
    }
}

void PreviewWindow::OnMiddleClick(POINT point) {
    const int index = HitPreviewCard(layout_, DipX(point), DipY(point));
    if (index < 0 || index >= static_cast<int>(windows_.size())) {
        return;
    }
    const HWND hwnd = windows_[static_cast<size_t>(index)].hwnd;
    if (Closing(hwnd)) {
        return;
    }
    closing_until_[hwnd] = AnimationClockSeconds() + 0.9;
    if (on_close) {
        on_close(hwnd);
    }
    Refresh();
}

void PreviewWindow::OnMouseMove(POINT point) {
    last_cursor_ = point;
    cursor_inside_ = true;
    UpdateHover(point);
}

void PreviewWindow::OnMouseLeave() {
    cursor_inside_ = false;
    ClearHover();
    Refresh();
}

void PreviewWindow::OnMouseWheel(POINT point, int delta) {
    (void)point;
    if (!layout_.scrollable || delta == 0) {
        return;
    }
    scroll_offset_ = std::clamp(scroll_offset_ + (delta > 0 ? -1 : 1), 0,
                                layout_.scroll_max);
    RebuildLayout();
    ClearHover();
    if (hosts_shown_) {
        RefreshHosts();
    }
    RefreshHoverFromCursor();
    Refresh();
}

bool PreviewWindow::OnFrame(float delta_seconds) {
    const bool busy = hover_.Step(delta_seconds);
    if (busy) {
        Refresh();
    }
    return busy;
}

void PreviewWindow::OnRevealFrame(float scale, float alpha) {
    (void)scale;
    if (open_ && !hosts_shown_ && alpha >= 0.999f) {
        ShowThumbnails();
    }
}

void PreviewWindow::OnRevealEnded() {
    thumbs_.ReleaseAll();
    windows_.clear();
    app_ = DockApp{};
    layout_ = PreviewLayout{};
    scroll_offset_ = 0;
    open_ = false;
    hosts_shown_ = false;
    ClearHover();
    if (on_hidden) {
        on_hidden();
    }
}

}  // namespace gw
