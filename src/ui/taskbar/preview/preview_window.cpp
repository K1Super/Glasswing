#include "ui/taskbar/preview/preview_window.h"
#include "base/window_classes.h"

#include "base/log.h"
#include "base/win_util.h"
#include "platform/desktop/window_state.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion_roles.h"
#include "ui/core/geometry/geometry.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 可注册实时缩略图的条件：窗口存在、可见且未被 DWM cloak；口径统一来自 window_state。
// 比例由 DWM 实际源尺寸决定，这里不再读取客户区，避免最小化缓存帧等场景的比例误判。
bool SourceEligible(HWND hwnd) {
    return IsWindowRenderable(hwnd);
}

}  // namespace

PreviewWindow::PreviewWindow(Graphics& graphics, ThemeKind kind, Tone system_tone)
    : CompositedWindow(graphics, kPreviewClass,
                       ResolveSystemTheme(kind, system_tone, SurfaceRole::Preview)) {
    palette_ = MakeWindowPalette(theme_tokens());
}

PreviewWindow::~PreviewWindow() {
    open_ = false;
    hosts_shown_ = false;
    thumbs_.ReleaseAll();
}

a11y::Node PreviewWindow::AccessibilityClose() const { return a11y::MakeCloseNode(); }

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

bool PreviewWindow::Present(const DockApp& app,
                            POINT anchor,
                            const ShellEnvironment& environment) {
    if (app.windows.empty()) {
        return false;
    }
    std::vector<PreviewWindowEntry> renderable;
    renderable.reserve(app.windows.size());
    for (const auto& window : app.windows) {
        if (SourceEligible(window.hwnd)) {
            renderable.push_back(PreviewWindowEntry{window.hwnd, window.title});
        }
    }
    if (renderable.empty()) {
        // 所有窗口都被 DWM cloak（如最小化 UWP）：没有可渲染画面，
        // 由调用方回退到提示，不生成空画面卡片。
        return false;
    }
    app_ = app;
    windows_ = std::move(renderable);
    scroll_offset_ = 0;
    closing_until_.clear();
    panel_hover_.Reset();
    hover_close_ = false;
    close_target_ = nullptr;
    close_hover_.Reset();
    marquee_window_ = -1;
    marquee_text_.clear();
    marquee_text_width_ = 0.0f;
    marquee_dpi_ = 0;
    marquee_active_ = false;
    marquee_probe_ = false;
    cursor_inside_ = false;
    ClearHover();
    anchor_ = anchor;
    work_ = environment.work;
    environment_dpi_ = environment.dpi > 0 ? environment.dpi : 96;
    SetMonitorDpi(environment_dpi_);
    source_sizes_.clear();
    // 先清理上一场会话的宿主，再测量：测量得到的宿主直接供展示复用，避免重复注册
    thumbs_.ReleaseAll();
    MeasureVisibleSources();
    // 首帧比例必须来自真实测量：任一可见源仍未测得时宁可回退提示，
    // 也不得以 16:9 兜底尺寸进入首次可视布局
    const int visible = std::min(static_cast<int>(windows_.size()),
                                 PreviewVisibleCards(std::max(0.0f, WorkWidthDip())));
    for (int i = 0; i < visible; ++i) {
        const HWND hwnd = windows_[static_cast<size_t>(i)].hwnd;
        SIZE known{};
        if (source_sizes_.find(hwnd) == source_sizes_.end() && !thumbs_.KnownSize(hwnd, &known)) {
            // 测量失败不展示：已挂载的隐藏宿主立即释放，避免预览未开却常驻缩略图关系
            thumbs_.ReleaseAll();
            return false;
        }
    }
    RebuildLayout();
    ApplyBounds();
    open_ = true;
    hosts_shown_ = false;
    // 首帧即内容：先把实时画面与宿主准备好，再显示窗口。
    // 窗口出现时卡片已被真实画面覆盖，不会先露出空白表面或近黑井底。
    ShowThumbnails();
    if (!hosts_shown_ || thumbs_.ActiveCount() == 0) {
        // 缩略图关系全部失败：不展示空预览，由调用方回退到提示
        open_ = false;
        hosts_shown_ = false;
        thumbs_.ReleaseAll();
        return false;
    }
    Show(SW_SHOWNOACTIVATE);
    return true;
}

void PreviewWindow::SyncApp(const DockApp& app) {
    // 先按真实可渲染性过滤：DWM cloak/恢复可见可能不改变句柄与标题，
    // 只有把过滤后的集合一起纳入比较，资格变化才会收敛到卡片集合
    std::vector<PreviewWindowEntry> incoming;
    incoming.reserve(app.windows.size());
    for (const auto& window : app.windows) {
        // 不可渲染的窗口（cloaked 最小化 UWP 等）不进入卡片，避免空画面
        if (SourceEligible(window.hwnd)) {
            incoming.push_back(PreviewWindowEntry{window.hwnd, window.title});
        }
    }
    const uint64_t previous_icon = app_.icon ? app_.icon->id : 0;
    const uint64_t next_icon = app.icon ? app.icon->id : 0;
    // 无关应用启动等模型变化也会触发同步：原始窗口列表、可渲染集合与图标都一致时才跳过
    if (!windows_.empty() && app.key == app_.key && app.name == app_.name &&
        app.windows == app_.windows && previous_icon == next_icon &&
        PreviewWindowSetEquals(windows_, incoming)) {
        return;
    }
    app_ = app;
    const bool set_changed = !PreviewWindowSetEquals(windows_, incoming);
    ReconcilePreviewWindows(windows_, incoming);
    PruneClosing();
    if (windows_.empty()) {
        if (on_exhausted) {
            on_exhausted();
        }
        return;
    }
    if (set_changed) {
        // 窗口增删或同数量下的句柄替换会让卡片下标整体位移，悬停渐变必须重置；
        // 同时重新测量新窗口的真实画面尺寸，避免沿用默认比例造成拉伸。
        // 轮播缓存同样失效：集合变化后必须重测标题并重置起点。
        hover_.Reset();
        hover_window_ = -1;
        hover_close_ = false;
        pressed_window_ = -1;
        pressed_close_ = false;
        marquee_window_ = -1;
        MeasureVisibleSources();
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
    // 宿主显示期间面板重新锚定后，实时画面必须跟到新的卡片位置
    if (hosts_shown_) {
        RefreshHosts();
    }
    RefreshHoverFromCursor();
    Refresh();
}

void PreviewWindow::Dismiss() {
    if (!open_ && !presented()) {
        return;
    }
    open_ = false;
    hosts_shown_ = false;
    // 预览作为一个完整单元即时收起：面板与实时画面同帧撤下，
    // 不经过“画面先退回井底、材质再淡出”的黑色阶段
    thumbs_.ReleaseAll();
    panel_hover_.Set(-1);
    hover_close_ = false;
    close_target_ = nullptr;
    close_hover_.Set(-1);
    marquee_window_ = -1;
    marquee_active_ = false;
    marquee_probe_ = false;
    ClearHover();
    Exit(MakeExitRequest(MotionKind::Reveal, 0.0f, 0, true));
}

bool PreviewWindow::holding(const std::wstring& key) const {
    return occupying() && !key.empty() && app_.key == key;
}

bool PreviewWindow::occupying() const {
    return open_ || presented();
}

void PreviewWindow::ProbeThumbnails() {
    if (!hosts_shown_) {
        return;
    }
    // 快照可能因内容相同不再发布；预览打开期间在巡检中重新核对可渲染集合，
    // 覆盖 cloak/恢复可见不进入应用模型的路径
    SyncApp(app_);
    if (!open_ || !hosts_shown_) {
        // 资格变化可能已触发窗口耗尽收起
        return;
    }
    // 源窗口在预览打开期间改变尺寸/恢复时，重新测量并重排，避免按旧比例拉伸
    if (MeasureVisibleSources()) {
        RebuildLayout();
        ApplyBounds();
        RefreshHosts();
        RefreshHoverFromCursor();
        Refresh();
    }
    if (thumbs_.Probe()) {
        Refresh();
    }
}

bool PreviewWindow::MeasureVisibleSources() {
    const int per_view = PreviewVisibleCards(std::max(0.0f, WorkWidthDip()));
    const int total = static_cast<int>(windows_.size());
    const int visible = std::min(total, per_view);
    // 与 ComputePreviewLayout 的滚动钳制保持一致：集合缩小时测量重排后真正展示的页
    const int first = std::clamp(scroll_offset_, 0, std::max(0, total - visible));
    const int last = std::min(total, first + visible);
    std::vector<HWND> sources;
    sources.reserve(static_cast<size_t>(std::max(0, last - first)));
    for (int i = first; i < last; ++i) {
        sources.push_back(windows_[static_cast<size_t>(i)].hwnd);
    }
    const std::vector<SIZE> sizes = thumbs_.Measure(sources);
    bool changed = false;
    for (size_t i = 0; i < sizes.size(); ++i) {
        const int index = first + static_cast<int>(i);
        if (index >= total) {
            break;
        }
        if (sizes[i].cx <= 0 || sizes[i].cy <= 0) {
            continue;
        }
        const HWND hwnd = windows_[static_cast<size_t>(index)].hwnd;
        const auto found = source_sizes_.find(hwnd);
        if (found == source_sizes_.end() || found->second.cx != sizes[i].cx ||
            found->second.cy != sizes[i].cy) {
            source_sizes_[hwnd] = sizes[i];
            changed = true;
        }
    }
    return changed;
}

float PreviewWindow::WorkWidthDip() const {
    const unsigned dpi = environment_dpi_ > 0 ? environment_dpi_ : 96;
    return static_cast<float>(work_.right - work_.left) * 96.0f /
           static_cast<float>(dpi);
}

void PreviewWindow::RebuildLayout() {
    std::vector<SIZE> sources;
    sources.reserve(windows_.size());
    for (const auto& entry : windows_) {
        const auto found = source_sizes_.find(entry.hwnd);
        if (found != source_sizes_.end()) {
            sources.push_back(found->second);
            continue;
        }
        // 未测得的可见源优先沿用该窗口上次可信尺寸；仍无证据时才使用默认比例，
        // 该兜底不会进入首帧（Present 已保证首帧全部测得）
        SIZE known{};
        sources.push_back(thumbs_.KnownSize(entry.hwnd, &known) ? known : SIZE{1920, 1080});
    }
    layout_ = ComputePreviewLayout(sources, scroll_offset_,
                                   std::max(0.0f, WorkWidthDip()));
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
    if (presence_axes_state() == PresenceState::Hidden || presence_axes_state() == PresenceState::Shown) {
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
        if (!SourceEligible(hwnd)) {
            continue;
        }
        // 宿主与卡片画面区完全一致：比例由布局按真实源尺寸生成，不能内缩，
        // 否则极端宽高比的窗口会被 DWM 再次拉伸。发丝边画在画面区外侧。
        requests.push_back(PreviewThumbnailLayer::Request{
            hwnd, PreviewRectToPixels(card.well, panel.left, panel.top, dpi())});
    }
    thumbs_.Sync(requests);
    // 每次同步后重新压一次层级：新建或移动的宿主必须紧贴面板之上，
    // 否则置顶带内的相对顺序可能把宿主留在面板下方，表现为“只有面板没有实时画面”。
    if (hosts_shown_) {
        thumbs_.RaiseHosts();
    }
}

void PreviewWindow::ShowThumbnails() {
    if (!open_ || hosts_shown_ || windows_.empty()) {
        return;
    }
    // 画面全亮就位：DWM 关系与目标矩形在宿主显示前提交，首帧就是实况
    RefreshHosts();
    thumbs_.RaiseHosts();
    hosts_shown_ = true;
    Log::Info("预览缩略图: 窗口=" + std::to_string(windows_.size()) + " 卡片=" +
              std::to_string(layout_.cards.size()) + " 实时=" +
              std::to_string(thumbs_.ActiveCount()));
}

void PreviewWindow::UpdateHover(POINT point) {
    const float x = DipX(point);
    const float y = DipY(point);
    bool changed = false;
    const bool close_hot = HitPreviewClose(layout_, x, y);
    if (close_hot) {
        if (!hover_close_) {
            // 进入关闭按钮前最后悬停的卡片就是关闭动作的目标；
            // 保持该卡片高亮，让用户清楚点击关闭的是哪一个窗口。
            close_target_ =
                (hover_window_ >= 0 &&
                 hover_window_ < static_cast<int>(windows_.size()))
                    ? windows_[static_cast<size_t>(hover_window_)].hwnd
                    : nullptr;
            hover_close_ = true;
            close_hover_.Set(1);
            changed = true;
        }
    } else {
        if (hover_close_) {
            hover_close_ = false;
            close_hover_.Set(-1);
            changed = true;
        }
        const int card = HitPreviewCard(layout_, x, y);
        if (card != hover_window_) {
            hover_window_ = card;
            hover_.Set(card >= 0 ? card + 1 : -1);
            // 切换到另一张卡片时从头开始轮播，并保证下一帧测量新标题宽度
            marquee_window_ = -1;
            marquee_probe_ = true;
            changed = true;
        }
    }
    if (changed) {
        StartFrames();
        Refresh();
    }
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
        panel_hover_.Set(-1);
        hover_close_ = false;
        ClearHover();
        Refresh();
        return;
    }
    panel_hover_.Set(1);
    StartFrames();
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

HWND PreviewWindow::CloseTarget() const {
    if (close_target_ != nullptr && IsWindow(close_target_)) {
        for (const auto& entry : windows_) {
            if (entry.hwnd == close_target_) {
                return close_target_;
            }
        }
    }
    int index = hover_window_;
    if (index < 0 && !layout_.cards.empty()) {
        index = layout_.cards.front().window_index;
    }
    if (index < 0 || index >= static_cast<int>(windows_.size())) {
        return nullptr;
    }
    return windows_[static_cast<size_t>(index)].hwnd;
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
    return HitPreviewCard(layout_, x, y) >= 0 || HitPreviewClose(layout_, x, y);
}

bool PreviewWindow::IsBlocked(POINT client) const {
    if (!HitPreviewClose(layout_, DipX(client), DipY(client))) {
        return false;
    }
    const HWND target = CloseTarget();
    return target != nullptr && Closing(target);
}

void PreviewWindow::OnLeftButtonDown(POINT point) {
    pressed_window_ = -1;
    pressed_close_ = false;
    if (HitPreviewClose(layout_, DipX(point), DipY(point))) {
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
    if (!pressed_close_ && pressed_window_ < 0) {
        return false;
    }
    const bool close = pressed_close_;
    const int index = pressed_window_;
    pressed_close_ = false;
    pressed_window_ = -1;
    if (close) {
        if (!HitPreviewClose(layout_, DipX(point), DipY(point))) {
            Refresh();
            return true;
        }
        const HWND hwnd = CloseTarget();
        if (hwnd != nullptr && !Closing(hwnd)) {
            closing_until_[hwnd] = AnimationClockSeconds() + motion::dwell::kPreviewDismissGraceSeconds;
            if (on_close) {
                on_close(hwnd);
            }
        }
        Refresh();
        return true;
    }
    if (index < 0 || index >= static_cast<int>(windows_.size())) {
        Refresh();
        return true;
    }
    if (HitPreviewCard(layout_, DipX(point), DipY(point)) != index) {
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
    closing_until_[hwnd] = AnimationClockSeconds() + motion::dwell::kPreviewDismissGraceSeconds;
    if (on_close) {
        on_close(hwnd);
    }
    Refresh();
}

void PreviewWindow::OnMouseMove(POINT point) {
    last_cursor_ = point;
    cursor_inside_ = true;
    panel_hover_.Set(1);
    UpdateHover(point);
    StartFrames();
}

void PreviewWindow::OnMouseLeave() {
    cursor_inside_ = false;
    panel_hover_.Set(-1);
    close_hover_.Set(-1);
    hover_close_ = false;
    close_target_ = nullptr;
    marquee_window_ = -1;
    marquee_probe_ = true;
    ClearHover();
    StartFrames();
    Refresh();
}

void PreviewWindow::OnMouseWheel(POINT point, int delta) {
    (void)point;
    if (!layout_.scrollable || delta == 0) {
        return;
    }
    scroll_offset_ = std::clamp(scroll_offset_ + (delta > 0 ? -1 : 1), 0,
                                layout_.scroll_max);
    MeasureVisibleSources();
    RebuildLayout();
    ApplyBounds();
    ClearHover();
    if (hosts_shown_) {
        RefreshHosts();
    }
    RefreshHoverFromCursor();
    Refresh();
}

bool PreviewWindow::OnFrame(float delta_seconds) {
    const bool hover_busy = hover_.Step(delta_seconds);
    const bool panel_busy = panel_hover_.Step(delta_seconds);
    const bool close_busy = close_hover_.Step(delta_seconds);
    const bool marquee_busy = marquee_active_ || marquee_probe_;
    marquee_probe_ = false;
    if (hover_busy || panel_busy || close_busy || marquee_busy) {
        Refresh();
    }
    return hover_busy || panel_busy || close_busy || marquee_busy;
}

void PreviewWindow::OnRevealEnded() {
    thumbs_.ReleaseAll();
    windows_.clear();
    app_ = DockApp{};
    layout_ = PreviewLayout{};
    scroll_offset_ = 0;
    open_ = false;
    hosts_shown_ = false;
    cursor_inside_ = false;
    last_cursor_ = POINT{};
    panel_hover_.Reset();
    hover_close_ = false;
    close_target_ = nullptr;
    close_hover_.Reset();
    marquee_window_ = -1;
    marquee_text_.clear();
    marquee_text_width_ = 0.0f;
    marquee_dpi_ = 0;
    marquee_active_ = false;
    marquee_probe_ = false;
    ClearHover();
    if (on_hidden) {
        on_hidden();
    }
}

}  // namespace gw
