#include "ui/taskbar/dock/dock_window.h"
#include "base/window_classes.h"

#include "platform/dragdrop/drop_paths.h"
#include "base/log.h"
#include "platform/desktop/shell_environment.h"
#include "platform/shell/shortcut.h"
#include "base/win_util.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/motion/motion.h"
#include "ui/core/motion/resume_policy.h"
#include "ui/core/render/painter.h"
#include "ui/taskbar/dock/dock_preview.h"

#include <oleidl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace gw {
namespace {

// 前台归属判定：顶层窗口一致，或前台窗口来自该应用已有的任一进程。
// 应用弹出模态对话框时，前台窗口不在任务栏候选列表里，仍应点亮所属应用。
bool AppOwnsForeground(const DockApp& app, HWND foreground, DWORD foreground_pid) {
    if (foreground == nullptr) {
        return false;
    }
    for (const auto& window : app.windows) {
        if (window.hwnd == foreground) {
            return true;
        }
        if (foreground_pid == 0) {
            continue;
        }
        DWORD pid = 0;
        GetWindowThreadProcessId(window.hwnd, &pid);
        if (pid != 0 && pid == foreground_pid) {
            return true;
        }
    }
    return false;
}

}  // namespace
namespace {

// 入场壳体行程：短行程让落位更稳，避免横条大跨度扫过桌面
constexpr float kDockEnterOffsetDip = 40.0f;
// 退场行程必须大于栏高加底部间距，窗口完全离开工作区
constexpr float kDockExitOffsetDip = 56.0f;

bool IsAcceptableDropPath(const std::wstring& path) {
    // 拖入过程中只做纯字符串判定：文件系统查询由落点后的工作线程完成，
    // UI 线程的 OLE 回调不能因网络路径或离线设备而阻塞
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) {
        // 无扩展名可能是目录，交给落点后的工作线程确认
        return true;
    }
    std::wstring extension = path.substr(dot);
    if (!extension.empty()) {
        CharLowerBuffW(extension.data(), static_cast<DWORD>(extension.size()));
    }
    return extension == L".lnk" || extension == L".exe" || extension == L".url";
}

std::vector<std::wstring> ExtractPaths(IDataObject* data) {
    return PathsFromDataObject(data);
}

}  // namespace

class DockDropTarget : public IDropTarget {
public:
    explicit DockDropTarget(DockWindow* owner) : owner_(owner) {}

    void Detach() { owner_ = nullptr; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (object == nullptr) {
            return E_INVALIDARG;
        }
        if (riid == IID_IUnknown || riid == IID_IDropTarget) {
            *object = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(++references_);
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG count = static_cast<ULONG>(--references_);
        if (count == 0) {
            delete this;
        }
        return count;
    }

    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* data,
                                        DWORD,
                                        POINTL point,
                                        DWORD* effect) override {
        paths_ = ExtractPaths(data);
        acceptable_ = false;
        for (const auto& path : paths_) {
            if (IsAcceptableDropPath(path)) {
                acceptable_ = true;
                break;
            }
        }
        if (owner_ != nullptr) {
            owner_->ExternalDragEnter(paths_);
            owner_->ExternalDragOver(POINT{point.x, point.y}, acceptable_);
        }
        if (effect != nullptr) {
            *effect = acceptable_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL point, DWORD* effect) override {
        if (owner_ != nullptr) {
            owner_->ExternalDragOver(POINT{point.x, point.y}, acceptable_);
        }
        if (effect != nullptr) {
            *effect = acceptable_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (owner_ != nullptr) {
            owner_->ExternalDragLeave();
        }
        paths_.clear();
        acceptable_ = false;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE Drop(IDataObject*, DWORD, POINTL point, DWORD* effect) override {
        if (owner_ != nullptr) {
            owner_->ExternalDrop(POINT{point.x, point.y}, acceptable_);
        }
        if (effect != nullptr) {
            *effect = acceptable_ ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        }
        paths_.clear();
        acceptable_ = false;
        return S_OK;
    }

private:
    ~DockDropTarget() = default;

    std::atomic<ULONG> references_{1};
    DockWindow* owner_{nullptr};
    std::vector<std::wstring> paths_;
    bool acceptable_{false};
};

DockWindow::DockWindow(Graphics& graphics, DockHost& host, IconCache& icons,
                       ShellEnvironmentCache& environment, ThemeKind kind, Tone system_tone)
    : CompositedWindow(graphics, kDockClass,
                       ResolveSystemTheme(kind, system_tone, SurfaceRole::Dock)),
      services_{host, icons, environment},
      renderer_(domains_, *this, services_, peers_),
      animator_(domains_, *this, services_, peers_),
      input_(domains_, *this, services_, peers_),
      preview_coordinator_(domains_, *this, services_, peers_),
      menu_controller_(domains_, *this, services_, peers_),
      tooltip_controller_(domains_, *this, services_, peers_),
      drop_controller_(domains_, *this, services_, peers_) {
    // 协作者窄接口在全部对象构造完成后一次性接线，构造期不产生跨域调用
    peers_.renderer = &renderer_;
    peers_.animator = &animator_;
    peers_.input = &input_;
    peers_.preview = &preview_coordinator_;
    peers_.menu = &menu_controller_;
    peers_.tooltip = &tooltip_controller_;
    peers_.drop_controller = &drop_controller_;
    // 首帧令牌与当前主题一致：外观域直接持有注入的主题与系统色调，
    // 运行期 SetAppearance 沿用同一条解析路径。
    domains_.appearance.kind_ = kind;
    domains_.appearance.system_tone_ = system_tone;
    domains_.appearance.palette_ = MakeWindowPalette(theme_tokens());
}

DockWindow::~DockWindow() {
    // 预览的驻留定时器挂在任务栏窗口上，必须在窗口销毁前先释放
    domains_.session.preview_.reset();
    if (domains_.session.drop_registered_ && hwnd() != nullptr) {
        RevokeDragDrop(hwnd());
    }
    if (domains_.session.drop_target_ != nullptr) {
        domains_.session.drop_target_->Detach();
        domains_.session.drop_target_->Release();
        domains_.session.drop_target_ = nullptr;
    }
}

bool DockWindow::CreateInstance() {
    // 任务栏只属于桌面层：不带 TOPMOST，避免压住普通应用窗口。
    if (!Create(0, 0, 1, 1, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) {
        return false;
    }
    SendToDesktopLayer();
    // 任务栏不挂载背板模糊：桌面与动态壁纸由合成器逐像素实时透出，
    // 玻璃层本身不铺底色，只由发丝边定义形状。
    SetGlassFrameInset(metric::kWindowPad, metric::kDockRadius);
    // 预览窗口与缩略图宿主就绪后再建立模型：SetModel 需要把内容同步给预览编排器
    domains_.session.preview_ = std::make_unique<DockPreview>(
        graphics_, hwnd(), services_.environment, domains_.appearance.kind_,
        domains_.appearance.system_tone_);
    if (!domains_.session.preview_->CreateInstance()) {
        Log::Warn("窗口预览初始化失败，本次以无预览模式运行");
        domains_.session.preview_.reset();
    } else {
        domains_.session.preview_->SetActivateHandler([this](HWND window) { preview_coordinator_.OnPreviewActivate(window); });
        domains_.session.preview_->SetCloseHandler([this](HWND window) { preview_coordinator_.OnPreviewClose(window); });
        domains_.session.preview_->SetContextHandler(
            [this](const DockApp& app, POINT point) { preview_coordinator_.OnPreviewContext(app, point); });
        domains_.session.preview_->SetHiddenHandler([this]() { preview_coordinator_.OnPreviewHidden(); });
    }
    SetModel(DockModel{});
    domains_.session.drop_target_ = new DockDropTarget(this);
    if (SUCCEEDED(RegisterDragDrop(hwnd(), domains_.session.drop_target_))) {
        domains_.session.drop_registered_ = true;
    } else {
        Log::Warn("任务栏拖放注册失败");
    }
    return true;
}

void DockWindow::AttachMenu(MenuWindow* menu) {
    menu_controller_.Attach(menu);
}

void DockWindow::AttachTooltip(TooltipWindow* tooltip) {
    tooltip_controller_.Attach(tooltip);
}

// DockViewPort：协作者通过端口读取指针状态并驱动帧与几何。
DockPointerState DockWindow::pointer_state() const {
    return DockPointerState{domains_.interaction.cursor_x_, domains_.interaction.cursor_y_, domains_.interaction.cursor_inside_};
}

bool DockWindow::hovered_brand() const { return domains_.interaction.hover_brand_; }

const std::wstring& DockWindow::pressed_key() const { return domains_.interaction.pressed_key_; }

bool DockWindow::dragging() const { return domains_.interaction.dragging_; }

const std::wstring& DockWindow::drag_key() const { return domains_.interaction.drag_key_; }

void DockWindow::RequestFrames() {
    if (session_frozen_) {
        return;
    }
    StartFrames();
}

void DockWindow::StopFrames() { CompositedWindow::StopFrames(); }

void DockWindow::Invalidate() {
    if (session_frozen_) {
        return;
    }
    Refresh();
}

void DockWindow::ApplyGeometry() { ApplyWindowBounds(); }

void DockWindow::ShowFromHost(const ShowRequest& request) {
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

void DockWindow::HideFromHost(const ExitSpec& exit) {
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

void DockWindow::OpenPathAsync(const std::wstring& path) {
    if (!gw::OpenPathAsync(path)) {
        Log::Warn("打开任务投递失败: " + WideToUtf8(path));
    }
}

RECT DockWindow::window_rect() const { return final_rect(); }

HWND DockWindow::window_handle() const { return hwnd(); }

float DockWindow::effective_dpi() const { return static_cast<float>(CompositedWindow::dpi()); }

float DockWindow::dpi_scale() const { return DpiScale(); }

float DockWindow::max_width_dip() const { return MaxWidthDip(); }

const DockApp* DockWindow::app_at(int model_index) const { return AppAt(model_index); }

int DockWindow::find_model_index_by_key(const std::wstring& key) const {
    return FindModelIndexByKey(key);
}

int DockWindow::pinned_index_of(int model_index) const { return PinnedIndexOf(model_index); }

RECT DockWindow::icon_screen_rect(const DockCell& cell) const { return IconScreenRect(cell); }

void DockWindow::apply_foreground_active() { ApplyForegroundActive(); }

void DockWindow::refresh_hover_from_cursor() { RefreshHoverFromCursor(); }

void DockWindow::send_to_desktop_layer() { SendToDesktopLayer(); }

void DockWindow::SetAppearance(ThemeKind kind, Tone system_tone, bool animate) {
    domains_.appearance.kind_ = kind;
    domains_.appearance.system_tone_ = system_tone;
    const ThemeTokens dock =
        ResolveSystemTheme(domains_.appearance.kind_, domains_.appearance.system_tone_,
                           SurfaceRole::Dock);
    SetThemeTokens(dock, animate);
    // 菜单、提示与预览都是同一任务栏的浮层：各自按角色解析，绘制层不做主题判断。
    // 系统高对比开启时全部退化为同一套系统色材质。
    if (domains_.session.menu_ != nullptr) {
        domains_.session.menu_->SetThemeTokens(
            ResolveSystemTheme(kind, system_tone, SurfaceRole::Menu), animate);
    }
    if (domains_.session.tooltip_ != nullptr) {
        domains_.session.tooltip_->SetThemeTokens(
            ResolveSystemTheme(kind, system_tone, SurfaceRole::Tooltip), animate);
    }
    if (domains_.session.preview_ != nullptr) {
        domains_.session.preview_->SetThemeTokens(
            ResolveSystemTheme(kind, system_tone, SurfaceRole::Preview), animate);
    }
}

void DockWindow::OnThemeApplied(const ThemeTokens& tokens) {
    domains_.appearance.palette_ = MakeWindowPalette(tokens);
}

float DockWindow::DpiScale() const {
    return static_cast<float>(dpi()) / 96.0f;
}

float DockWindow::MaxWidthDip() const {
    const ShellEnvironment& env = services_.environment.Get();
    const float scale = static_cast<float>(env.dpi) / 96.0f;
    const float work_width_dip =
        static_cast<float>(env.work.right - env.work.left) / (scale > 0.0f ? scale : 1.0f);
    return std::max(metric::kDockHeight,
                    work_width_dip - metric::kDockSideMargin * 2.0f);
}

int DockWindow::FindModelIndexByKey(const std::wstring& key) const {
    if (key.empty()) {
        return -1;
    }
    for (size_t i = 0; i < domains_.model.model_.apps.size(); ++i) {
        if (domains_.model.model_.apps[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DockWindow::SetModel(DockModel model) {
    // 分层 diff：身份与顺序不变时只同步内容，不重建布局、不重算落位位移
    const DockModelChange change = ClassifyDockModelChange(domains_.model.model_, model);
    if (change == DockModelChange::None && domains_.layout.width_current_ > 0.0f) {
        // 逐项等价时仍以新模型收敛：模型内容只允许在视口里被替换，不允许被分类结果丢弃，
        // 否则任何一次漏判都会把旧内容（例如缺图标的兜底字母）永久冻结在界面上。
        domains_.model.model_ = std::move(model);
        return;
    }
    if (change == DockModelChange::ContentOnly) {
        domains_.model.model_ = std::move(model);
        ApplyForegroundActive();
        preview_coordinator_.NotifyPreviewModel();
        RefreshHoverFromCursor();
        Refresh();
        StartFrames();
        return;
    }
    const DockLayout next_layout = ComputeDockLayout(model, MaxWidthDip(), domains_.layout.scroll_offset_);
    // 模型变化可能同时改变滚动上限：采用布局回写的实际位移
    domains_.layout.scroll_offset_ = next_layout.scroll_offset;
    const float previous_width = domains_.layout.width_current_ > 0.0f ? domains_.layout.width_current_ : next_layout.width_dip;
    // 视图状态按稳定键迁移：重排或后台快照重建后，
    // 运行指示、放大倍率与位移动画不会错位到相邻图标
    std::vector<std::wstring> old_keys;
    old_keys.reserve(domains_.model.model_.apps.size());
    for (const auto& app : domains_.model.model_.apps) {
        old_keys.push_back(app.key);
    }
    const std::vector<float> old_magnify = domains_.layout.magnify_;
    const std::vector<float> old_magnify_velocity = domains_.layout.magnify_velocity_;
    const std::vector<float> old_shifts = domains_.layout.shifts_;
    domains_.model.model_ = std::move(model);
    domains_.layout.layout_ = next_layout;
    const auto remap = [&](std::vector<float>& values, const std::vector<float>& previous,
                           float fallback) {
        values.assign(domains_.model.model_.apps.size(), fallback);
        for (size_t i = 0; i < domains_.model.model_.apps.size(); ++i) {
            for (size_t j = 0; j < old_keys.size(); ++j) {
                if (old_keys[j] == domains_.model.model_.apps[i].key) {
                    values[i] = previous[j];
                    break;
                }
            }
        }
    };
    remap(domains_.layout.magnify_, old_magnify, 1.0f);
    remap(domains_.layout.magnify_velocity_, old_magnify_velocity, 0.0f);
    remap(domains_.layout.shifts_, old_shifts, 0.0f);
    std::vector<std::wstring> new_keys;
    new_keys.reserve(domains_.model.model_.apps.size());
    for (const auto& app : domains_.model.model_.apps) {
        new_keys.push_back(app.key);
    }
    domains_.layout.indicators_.Remap(old_keys, new_keys);
    // 拖拽释放引发的模型更新：把释放瞬间的视觉位置换算成新格位上的位移，
    // 随后由 UpdateReorderShifts 的松手分支缓动归零，完成落位动画
    input_.ApplySettleOffsets();
    // 新模型默认不带激活态，必须立即按当前前台窗口补齐；
    // 指示线的生长与淡入由帧循环推进，不在模型更新时直接落位
    ApplyForegroundActive();

    if (domains_.interaction.pressed_model_ >= static_cast<int>(domains_.model.model_.apps.size())) {
        domains_.interaction.pressed_model_ = -1;
        domains_.interaction.pressed_ = false;
        domains_.interaction.pressed_key_.clear();
    }
    // 按下与拖拽以稳定键为身份重新解析：后台快照重建不得让用户手势静默失效
    if (!domains_.interaction.pressed_key_.empty()) {
        const int index = FindModelIndexByKey(domains_.interaction.pressed_key_);
        if (index < 0) {
            domains_.interaction.pressed_ = false;
            domains_.interaction.pressed_model_ = -1;
            domains_.interaction.pressed_key_.clear();
        } else {
            domains_.interaction.pressed_model_ = index;
        }
    }
    if (domains_.interaction.dragging_) {
        const int index = FindModelIndexByKey(domains_.interaction.drag_key_);
        const DockApp* app = index >= 0 ? AppAt(index) : nullptr;
        if (app == nullptr || !app->pinned || app->pinned_index < 0) {
            input_.CancelInteraction();
        } else {
            domains_.interaction.drag_model_ = index;
            domains_.interaction.drag_from_pinned_ = app->pinned_index;
            domains_.interaction.drag_insert_ = PinnedInsertionIndex(domains_.layout.layout_, domains_.interaction.drag_x_);
        }
    }
    if (domains_.interaction.hover_model_ >= static_cast<int>(domains_.model.model_.apps.size())) {
        domains_.interaction.hover_model_ = -1;
        domains_.interaction.hover_key_.clear();
        domains_.interaction.hover_.Set(-1);
        tooltip_controller_.HideTooltip();
        if (domains_.session.preview_ != nullptr) {
            domains_.session.preview_->OnHoverChanged(nullptr);
        }
    }
    if (domains_.interaction.launch_model_ >= 0) {
        // 启动跳动按稳定键重新解析：模型重建后动画继续跟随被点击的应用
        const int index = FindModelIndexByKey(domains_.interaction.launch_key_);
        const DockApp* launched = index >= 0 ? AppAt(index) : nullptr;
        if (launched == nullptr || launched->running) {
            domains_.interaction.launch_animating_ = false;
            domains_.interaction.launch_model_ = -1;
            domains_.interaction.launch_key_.clear();
        } else {
            domains_.interaction.launch_model_ = index;
        }
    }

    domains_.layout.width_from_ = previous_width;
    domains_.layout.width_target_ = domains_.layout.layout_.width_dip;
    domains_.layout.width_started_ = AnimationClockSeconds();
    // 入场期间窗口正在滑入：宽度直接落位，避免宽度动画与壳体位移叠加抖动
    domains_.layout.width_animating_ = domains_.interaction.shown_ && !domains_.layout.entrance_.active() && AnimationsEnabled() &&
                       std::abs(domains_.layout.width_target_ - previous_width) > 0.5f;
    if (!domains_.layout.width_animating_) {
        domains_.layout.width_current_ = domains_.layout.width_target_;
    }
    if (domains_.layout.width_current_ <= 0.0f) {
        domains_.layout.width_current_ = domains_.layout.width_target_;
    }
    if (domains_.interaction.shown_ && (domains_.layout.width_animating_ || std::abs(domains_.layout.width_target_ - previous_width) > 0.5f)) {
        ApplyWindowBounds();
    }
    // 预览的卡片身份以窗口句柄为准：模型刷新只做增量同步，不重播入场
    preview_coordinator_.NotifyPreviewModel();
    RefreshHoverFromCursor();
    Refresh();
    StartFrames();
}

bool DockWindow::HitTest(POINT client) const {
    return input_.HitTest(client);
}

bool DockWindow::IsInteractive(POINT client) const {
    return input_.IsInteractive(client);
}

void DockWindow::Draw(Painter& painter, float width_dip, float height_dip) {
    // 冻结期间任何同步 Refresh 都不得提交画面
    if (session_frozen_) {
        return;
    }
    renderer_.Draw(painter, width_dip, height_dip);
}

void DockWindow::OnLeftButtonDown(POINT point) {
    input_.OnLeftButtonDown(point);
    DrainCommands();
}

bool DockWindow::OnLeftButtonUp(POINT point) {
    const bool handled = input_.OnLeftButtonUp(point);
    DrainCommands();
    return handled;
}

void DockWindow::OnRightClick(POINT point) {
    input_.OnRightClick(point);
    DrainCommands();
}

void DockWindow::OnMouseMove(POINT point) {
    input_.OnMouseMove(point);
    DrainCommands();
}

void DockWindow::OnMouseLeave() {
    input_.OnMouseLeave();
    DrainCommands();
}

void DockWindow::OnMouseWheel(POINT point, int delta) {
    input_.OnMouseWheel(point, delta);
    DrainCommands();
}

void DockWindow::OnCaptureChanged() {
    input_.OnCaptureChanged();
    DrainCommands();
}

void DockWindow::DrainCommands() { domains_.session.commands_.Drain(); }

void DockWindow::Reposition() {
    // 布局与可用宽度相关：DPI/工作区变化后必须按新上限重算，而不是沿用旧宽度
    domains_.layout.layout_ = ComputeDockLayout(domains_.model.model_, MaxWidthDip(), domains_.layout.scroll_offset_);
    domains_.layout.scroll_offset_ = domains_.layout.layout_.scroll_offset;
    domains_.layout.width_animating_ = false;
    domains_.layout.width_target_ = domains_.layout.layout_.width_dip;
    domains_.layout.width_current_ = domains_.layout.width_target_;
    ApplyWindowBounds();
    Refresh();
}

void DockWindow::DesiredSurfaceCapacity(int required_width,
                                        int required_height,
                                        int* capacity_width,
                                        int* capacity_height) const {
    // 表面容量按当前模型与宽度动画的实际包络分配，不再按整个工作区宽度常驻大表面。
    // 宽度动画只在 from/target 之间插值，取二者较大值即可覆盖全程。
    const ShellEnvironment& env = services_.environment.Get();
    const unsigned monitor_dpi = env.dpi > 0 ? env.dpi : 96;
    const float scale = static_cast<float>(monitor_dpi) / 96.0f;
    const float layout_width = std::max(domains_.layout.width_from_, domains_.layout.width_target_);
    const int budget_width =
        layout_width > 0.0f
            ? std::max(1, static_cast<int>(std::lround(
                              (layout_width + metric::kWindowPad * 2.0f) * scale)))
            : required_width;
    const int height_dip = static_cast<int>(std::lround(
        (metric::kDockHeight + metric::kWindowPad * 2.0f) * scale));
    *capacity_width = std::max(required_width, budget_width);
    *capacity_height = std::max(required_height, std::max(1, height_dip));
}

void DockWindow::ApplyEnvironmentGeometry() {
    Reposition();
    preview_coordinator_.ReanchorPreview();
}

void DockWindow::ApplyWindowBounds() {
    // 只读外壳环境快照：宽度动画逐帧调用也不会发起跨进程查询
    const ShellEnvironment& env = services_.environment.Get();
    const RECT work = env.work;
    const unsigned monitor_dpi = env.dpi;
    SetMonitorDpi(monitor_dpi);
    const float scale = static_cast<float>(monitor_dpi) / 96.0f;
    const int width_px = std::max(1, static_cast<int>(std::lround(domains_.layout.width_current_ * scale)));
    const int height_px = std::max(1, static_cast<int>(std::lround(domains_.layout.layout_.height_dip * scale)));
    const int work_left = static_cast<int>(work.left);
    const int work_right = static_cast<int>(work.right);
    const int work_top = static_cast<int>(work.top);
    const int work_bottom = static_cast<int>(work.bottom);
    int x = work_left + (work_right - work_left - width_px) / 2;
    const int max_x = work_right - width_px;
    x = max_x > work_left ? std::clamp(x, work_left, max_x) : work_left;
    int y = work_bottom -
            static_cast<int>(std::lround(metric::kDockBottomGap * scale)) - height_px;
    y = std::max(work_top, y);
    SetGlassFrameInset(metric::kWindowPad, metric::kDockRadius, x, y, width_px, height_px);
}

void DockWindow::RefreshHoverFromCursor() {
    if (!domains_.interaction.cursor_inside_ || domains_.interaction.pressed_ || domains_.interaction.dragging_ || domains_.interaction.external_drag_) {
        return;
    }
    const int cell = HitDockCell(domains_.layout.layout_, domains_.interaction.cursor_x_, domains_.interaction.cursor_y_);
    const bool brand = cell < 0 && HitDockBrand(domains_.layout.layout_, domains_.interaction.cursor_x_, domains_.interaction.cursor_y_);
    const DockApp* app = cell >= 0 ? AppAt(cell) : nullptr;
    const std::wstring key = app != nullptr ? app->key : std::wstring();
    if (cell == domains_.interaction.hover_model_ && brand == domains_.interaction.hover_brand_ &&
        (cell < 0 || key == domains_.interaction.hover_key_)) {
        return;
    }
    // 强制按当前位置重新解析，避免旧下标指向另一个应用
    domains_.interaction.hover_model_ = -1;
    domains_.interaction.hover_brand_ = false;
    domains_.interaction.hover_key_.clear();
    input_.UpdateHoverFromPoint(domains_.interaction.cursor_x_, domains_.interaction.cursor_y_);
}

void DockWindow::SendToDesktopLayer() {
    if (hwnd() == nullptr) {
        return;
    }
    // 普通窗口栈的最底层：位于桌面之上、所有应用窗口之下。
    SetWindowPos(hwnd(), HWND_BOTTOM, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

void DockWindow::ApplyForegroundActive() {
    const HWND foreground = GetForegroundWindow();
    const DWORD foreground_pid =
        foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    for (auto& app : domains_.model.model_.apps) {
        app.active = AppOwnsForeground(app, foreground, foreground_pid);
    }
}

void DockWindow::RefreshActiveFromForeground() {
    const HWND foreground = GetForegroundWindow();
    const DWORD foreground_pid =
        foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    bool changed = false;
    for (auto& app : domains_.model.model_.apps) {
        const bool active = AppOwnsForeground(app, foreground, foreground_pid);
        if (active != app.active) {
            app.active = active;
            changed = true;
        }
    }
    if (changed) {
        StartFrames();
        Refresh();
    }
}

void DockWindow::OnForegroundChanged() {
    // 前台变化由系统事件直接送达：不再依赖 250ms 轮询，
    // 模态对话框等子窗口也能通过进程归属维持整组的激活指示
    RefreshActiveFromForeground();
    if (domains_.session.preview_ != nullptr) {
        domains_.session.preview_->OnForegroundChanged();
    }
}

EntranceSpec DockEntranceSpec() {
    EntranceSpec spec;
    spec.shell_ms = dock_timers::kEnterShellSeconds * 1000.0f;
    spec.content_delay_ms = 120.0f;
    spec.content_ms = 240.0f;
    spec.content_exit_ms = 130.0f;
    spec.item_stagger_ms = 20.0f;
    spec.item_stagger_max = 10;
    spec.shell_delay_ms = 40.0f;
    return spec;
}

bool DockWindow::PreviewOpen() const {
    return domains_.session.preview_ != nullptr && domains_.session.preview_->occupying();
}

void DockWindow::ClosePreview() {
    // Esc 关闭后必须抑制同一图标的重开：指针仍停在图标上，否则下一次巡检又弹出
    if (domains_.session.preview_ != nullptr) {
        domains_.session.preview_->SuppressCurrent();
    }
    preview_coordinator_.DismissPreview();
}

void DockWindow::SetSessionFrozen(bool frozen) {
    if (session_frozen_ == frozen) {
        return;
    }
    session_frozen_ = frozen;
    if (frozen) {
        preview_coordinator_.DismissPreview();
        tooltip_controller_.HideTooltip();
        StopFrames();
        return;
    }
    RequestFrames();
    Refresh();
}

void DockWindow::OnSystemResume() {
    // 唤醒不做时间补帧：瞬态动画直接落位、速度归零，悬停按真实光标重算，
    // 避免按睡眠时长瞬间完成入场/宽度动画或残留放大速度。
    // 只有进行中的瞬态才写入，闲置状态不产生无意义的指示赋值。
    float max_velocity = 0.0f;
    for (const float velocity : domains_.layout.magnify_velocity_) {
        max_velocity = std::max(max_velocity, std::abs(velocity));
    }
    const ResumeSettlement plan = ResolveResumeSettlement(
        domains_.layout.width_animating_, domains_.layout.entrance_.active(),
        domains_.interaction.launch_animating_, max_velocity > 0.0001f);
    if (plan.snap_width) {
        domains_.layout.width_animating_ = false;
        domains_.layout.width_current_ = domains_.layout.width_target_;
    }
    if (plan.stop_entrance) {
        domains_.layout.entrance_.Stop();
    }
    if (plan.clear_launch) {
        domains_.interaction.launch_animating_ = false;
        domains_.interaction.launch_model_ = -1;
        domains_.interaction.launch_key_.clear();
    }
    if (plan.zero_velocity) {
        domains_.layout.magnify_velocity_.assign(domains_.model.model_.apps.size(), 0.0f);
    }
    domains_.appearance.logo_motion_.Reset();
    if (plan.refresh_hover) {
        RefreshHoverFromCursor();
    }
    if (plan.refresh_model) {
        Refresh();
    }
}

void DockWindow::ShowAnimated() {
    if (domains_.interaction.shown_) {
        return;
    }
    domains_.interaction.shown_ = true;
    if (domains_.layout.layout_.width_dip <= 0.0f) {
        SetModel(DockModel{});
    }
    Reposition();
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 退场途中重新显示：从当前进度反向接续，不回跳起点
    if (domains_.layout.entrance_.active() && domains_.layout.entrance_.direction() == EntranceDirection::Exit) {
        domains_.layout.entrance_.Reverse(now, static_cast<int>(domains_.model.model_.apps.size()));
    } else {
        domains_.layout.entrance_.Start(EntranceDirection::Enter, now, animate);
    }
    domains_.layout.exit_slide_pending_ = false;
    domains_.layout.entrance_pulse_done_ = false;
    if (animate) {
        const float scale = DpiScale();
        Show(MakeSlideRequest(static_cast<int>(std::lround(kDockEnterOffsetDip * scale)),
                              dock_timers::kEnterShellSeconds));
    } else {
        // 禁用动画时直接收敛，不留下反向接续的中间透明度
        domains_.layout.entrance_.Stop();
        Show(SW_SHOWNOACTIVATE);
    }
    // ShowWindow 可能把窗口提到普通栈顶部，显示后重新压回桌面层
    SendToDesktopLayer();
    // 前台归属由系统事件驱动更新，这里只需补齐当前状态
    RefreshActiveFromForeground();
}

void DockWindow::HideAnimated(float time_scale) {
    if (!domains_.interaction.shown_) {
        return;
    }
    domains_.interaction.shown_ = false;
    domains_.layout.width_animating_ = false;
    domains_.layout.width_current_ = domains_.layout.width_target_;
    domains_.appearance.logo_motion_.Reset();
    preview_coordinator_.DismissPreview();
    input_.CancelInteraction();
    tooltip_controller_.HideTooltip();
    if (domains_.session.menu_ != nullptr && domains_.session.menu_->open()) {
        domains_.session.menu_->Close();
    }
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 入场途中退场：从当前壳体进度与内容亮度反向接续，不回到完整形态重播
    if (domains_.layout.entrance_.active() && domains_.layout.entrance_.direction() == EntranceDirection::Enter) {
        domains_.layout.entrance_.Reverse(now, static_cast<int>(domains_.model.model_.apps.size()));
    } else {
        domains_.layout.entrance_.Start(EntranceDirection::Exit, now, animate, time_scale);
    }
    domains_.layout.entrance_pulse_done_ = true;
    domains_.layout.exit_slide_scale_ = time_scale > 0.05f ? time_scale : 1.0f;
    domains_.layout.exit_slide_pending_ = animate;
    domains_.layout.exit_frame_count_ = 0;
    domains_.layout.exit_max_delta_ms_ = 0.0f;
    domains_.layout.exit_last_frame_ = 0.0;
    if (!animate) {
        Hide();
        return;
    }
    // 壳体收回由时间线在内容先隐之后触发，帧循环先行启动
    StartFrames();
}

void DockWindow::ExternalDragEnter(std::vector<std::wstring> paths) {
    drop_controller_.ExternalDragEnter(std::move(paths));
    DrainCommands();
}

void DockWindow::ExternalDragOver(POINT screen_point, bool acceptable) {
    drop_controller_.ExternalDragOver(screen_point, acceptable);
    DrainCommands();
}

void DockWindow::ExternalDragLeave() {
    drop_controller_.ExternalDragLeave();
    DrainCommands();
}

void DockWindow::ExternalDrop(POINT screen_point, bool acceptable) {
    drop_controller_.ExternalDrop(screen_point, acceptable);
    DrainCommands();
}

const DockApp* DockWindow::AppAt(int model_index) const {
    if (model_index < 0 || model_index >= static_cast<int>(domains_.model.model_.apps.size())) {
        return nullptr;
    }
    return &domains_.model.model_.apps[static_cast<size_t>(model_index)];
}

int DockWindow::PinnedIndexOf(int model_index) const {
    const DockApp* app = AppAt(model_index);
    return app != nullptr ? app->pinned_index : -1;
}

RECT DockWindow::IconScreenRect(const DockCell& cell) const {
    RECT window{};
    GetWindowRect(hwnd(), &window);
    const float scale = DpiScale();
    const float size = metric::kAppIcon;
    const float center_x = (cell.icon.left + cell.icon.right) * 0.5f;
    const float bottom = cell.icon.bottom;
    RECT rect{};
    rect.left = window.left + static_cast<LONG>(std::lround((center_x - size * 0.5f) * scale));
    rect.right = window.left + static_cast<LONG>(std::lround((center_x + size * 0.5f) * scale));
    rect.bottom = window.top + static_cast<LONG>(std::lround(bottom * scale));
    rect.top = window.top + static_cast<LONG>(std::lround((bottom - size) * scale));
    return rect;
}

void DockWindow::OnTimer(UINT timer_id) {
    if (timer_id == dock_timers::kHover) {
        tooltip_controller_.OnHoverTimer();
        return;
    }
    if (domains_.session.preview_ != nullptr && domains_.session.preview_->OnTimer(timer_id)) {
        return;
    }
}

bool DockWindow::OnFrame(float delta_seconds) {
    // 预览面板内的关闭/激活动作只投递到会话队列，不会经过任务栏输入消息；
    // 每帧开始先结算队列，避免浮层停留在原地时命令迟迟不执行。
    DrainCommands();
    bool busy = false;
    // 入场/退场时间线与壳体滑动共用同一时钟：内容先隐后才触发壳体收回
    if (domains_.layout.exit_slide_pending_) {
        const EntrancePhases phases = domains_.layout.entrance_.Sample(AnimationClockSeconds());
        if (phases.shell < 0.999f) {
            const float scale = DpiScale();
            Exit(MakeExitRequest(
                MotionKind::Slide,
                dock_timers::kExitShellSeconds * domains_.layout.exit_slide_scale_,
                static_cast<int>(std::lround(kDockExitOffsetDip * scale))));
            domains_.layout.exit_slide_pending_ = false;
        }
    }
    if (domains_.layout.entrance_.active()) {
        const EntrancePhases phases = domains_.layout.entrance_.Sample(AnimationClockSeconds());
        // 退场帧统计：帧间隔是判断「掉帧」与「节奏」的唯一可靠依据
        if (domains_.layout.entrance_.direction() == EntranceDirection::Exit) {
            const double now = AnimationClockSeconds();
            if (domains_.layout.exit_last_frame_ > 0.0) {
                const float delta_ms = static_cast<float>((now - domains_.layout.exit_last_frame_) * 1000.0);
                domains_.layout.exit_max_delta_ms_ = std::max(domains_.layout.exit_max_delta_ms_, delta_ms);
                ++domains_.layout.exit_frame_count_;
            }
            domains_.layout.exit_last_frame_ = now;
        }
        if (!domains_.layout.entrance_pulse_done_ && domains_.layout.entrance_.direction() == EntranceDirection::Enter &&
            phases.elapsed_seconds >= 0.24f) {
            // 徽记随内容落位轻振一次：与点击脉冲同源，振幅收敛
            domains_.layout.entrance_pulse_done_ = true;
            domains_.appearance.logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse * 0.7f);
        }
        if (phases.finished) {
            if (domains_.layout.entrance_.direction() == EntranceDirection::Exit && domains_.layout.exit_frame_count_ > 0) {
                Log::Info("任务栏退场帧统计 frames=" + std::to_string(domains_.layout.exit_frame_count_) +
                          " max_delta_ms=" +
                          std::to_string(static_cast<int>(std::lround(domains_.layout.exit_max_delta_ms_))));
            }
            domains_.layout.entrance_.Stop();
            domains_.layout.exit_frame_count_ = 0;
            domains_.layout.exit_max_delta_ms_ = 0.0f;
            domains_.layout.exit_last_frame_ = 0.0;
        }
        busy = true;
    }
    if (domains_.interaction.launch_animating_) {
        const double elapsed = AnimationClockSeconds() - domains_.interaction.launch_started_;
        if (elapsed >= 0.45) {
            domains_.interaction.launch_animating_ = false;
            domains_.interaction.launch_model_ = -1;
            domains_.interaction.launch_key_.clear();
        } else {
            busy = true;
        }
    }
    if (domains_.interaction.hover_.Step(delta_seconds)) {
        busy = true;
    }
    if (animator_.UpdateMagnify(delta_seconds)) {
        busy = true;
    }
    if (animator_.UpdateIndicators(delta_seconds)) {
        busy = true;
    }
    // 徽记形态由独立状态机推进，悬浮振翅、按压收翅与点击起飞互不叠加
    const float logo_before = domains_.appearance.logo_motion_.energy();
    const bool logo_moving = domains_.appearance.logo_motion_.Step(AnimationClockSeconds(),
                                               domains_.interaction.cursor_inside_ && domains_.interaction.hover_brand_ && !domains_.interaction.dragging_,
                                               domains_.interaction.pressed_brand_, false);
    if (logo_moving || domains_.appearance.logo_motion_.energy() != logo_before) {
        busy = true;
    }
    if (animator_.UpdateReorderShifts(delta_seconds)) {
        busy = true;
    }
    if (domains_.layout.width_animating_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - domains_.layout.width_started_), dock_timers::kGrowSeconds);
        domains_.layout.width_current_ = domains_.layout.width_from_ + (domains_.layout.width_target_ - domains_.layout.width_from_) * motion::EaseOutCubic(unit);
        ApplyWindowBounds();
        busy = true;
        if (unit >= 1.0f) {
            domains_.layout.width_current_ = domains_.layout.width_target_;
            domains_.layout.width_animating_ = false;
            ApplyWindowBounds();
        }
    }
    if (busy) {
        Refresh();
    }
    return busy;
}

void DockWindow::OnDpiChanged(unsigned dpi) {
    services_.environment.SetDpiHint(dpi);
    services_.environment.Invalidate();
    Reposition();
    preview_coordinator_.ReanchorPreview();
}

void DockWindow::OnDisplayChange() {
    // 显示器拓扑/分辨率变化等待采集线程发布新快照后由宿主统一收敛，
    // 避免用旧快照重排任务栏与预览造成错误位置。
    services_.environment.Invalidate();
}

void DockWindow::OnSettingChange() {
    services_.environment.Invalidate();
}

}  // namespace gw
