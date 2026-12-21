#include "ui/taskbar/dock_window.h"

#include "platform/drop_paths.h"
#include "platform/log.h"
#include "platform/shell_environment.h"
#include "platform/shortcut.h"
#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/core/motion.h"
#include "ui/core/painter.h"
#include "ui/taskbar/dock_preview.h"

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

constexpr float kWidthAnimationSeconds = 0.18f;
// 入场壳体行程：短行程让落位更稳，避免横条大跨度扫过桌面
constexpr float kDockEnterOffsetDip = 40.0f;
constexpr float kDockEnterShellSeconds = 0.40f;
// 退场壳体收回时长基准，关机压缩时按 time_scale 同步缩短
constexpr float kDockExitShellSeconds = 0.28f;
// 退场行程必须大于栏高加底部间距，窗口完全离开工作区
constexpr float kDockExitOffsetDip = 56.0f;

bool SameDockApp(const DockApp& left, const DockApp& right) {
    const uint64_t left_icon = left.icon ? left.icon->id : 0;
    const uint64_t right_icon = right.icon ? right.icon->id : 0;
    // active 是每帧按前台窗口重算的视图状态，不参与模型去重：
    // 否则每次快照都会因为激活标志不同而判定为变更，抵消内容级去重
    return left.key == right.key && left.name == right.name && left.target == right.target &&
           left.aumid == right.aumid && left.pinned == right.pinned &&
           left.running == right.running && left.pinned_index == right.pinned_index &&
           left_icon == right_icon && left.windows == right.windows;
}

bool SameModel(const DockModel& left, const DockModel& right) {
    if (left.pinned_count != right.pinned_count || left.running_count != right.running_count ||
        left.apps.size() != right.apps.size()) {
        return false;
    }
    for (size_t i = 0; i < left.apps.size(); ++i) {
        if (!SameDockApp(left.apps[i], right.apps[i])) {
            return false;
        }
    }
    return true;
}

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
                       ShellEnvironmentCache& environment)
    : CompositedWindow(graphics, kDockClass),
      host_(host),
      icons_(icons),
      environment_(environment) {
    palette_ = MakeWindowPalette(theme_tokens());
}

DockWindow::~DockWindow() {
    // 预览的驻留定时器挂在任务栏窗口上，必须在窗口销毁前先释放
    preview_.reset();
    if (drop_registered_ && hwnd() != nullptr) {
        RevokeDragDrop(hwnd());
    }
    if (drop_target_ != nullptr) {
        drop_target_->Detach();
        drop_target_->Release();
        drop_target_ = nullptr;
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
    preview_ = std::make_unique<DockPreview>(graphics_, hwnd(), environment_);
    if (!preview_->CreateInstance()) {
        Log::Warn("窗口预览初始化失败，本次以无预览模式运行");
        preview_.reset();
    } else {
        preview_->SetThemeTokens(
            ResolveTheme(ThemeKind::Glass, Tone::Dark, SurfaceRole::Preview,
                         SceneSample{}, Tone::Dark),
            false);
        preview_->SetActivateHandler([this](HWND window) { OnPreviewActivate(window); });
        preview_->SetCloseHandler([this](HWND window) { OnPreviewClose(window); });
        preview_->SetContextHandler(
            [this](const DockApp& app, POINT point) { OnPreviewContext(app, point); });
        preview_->SetHiddenHandler([this]() { OnPreviewHidden(); });
    }
    SetModel(DockModel{});
    drop_target_ = new DockDropTarget(this);
    if (SUCCEEDED(RegisterDragDrop(hwnd(), drop_target_))) {
        drop_registered_ = true;
    } else {
        Log::Warn("任务栏拖放注册失败");
    }
    return true;
}

void DockWindow::SetAppearance(ThemeKind kind, Tone system_tone, const SceneSample& sample,
                               bool animate) {
    kind_ = kind;
    system_tone_ = system_tone;
    scene_ = sample;
    const ThemeTokens dock =
        ResolveTheme(kind_, system_tone_, SurfaceRole::Dock, scene_, preferred_tone_);
    preferred_tone_ = dock.tone;
    SetThemeTokens(dock, animate);
    // 菜单、提示与预览都是同一任务栏的浮层：色调继承已解析的任务栏结果。
    if (menu_ != nullptr) {
        menu_->SetThemeTokens(ResolveTheme(kind_, system_tone_, SurfaceRole::Menu, scene_,
                                           dock.tone),
                              animate);
    }
    if (tooltip_ != nullptr) {
        tooltip_->SetThemeTokens(ResolveTheme(kind_, system_tone_, SurfaceRole::Tooltip,
                                              scene_, dock.tone),
                                 animate);
    }
    if (preview_ != nullptr) {
        preview_->SetThemeTokens(ResolveTheme(kind_, system_tone_, SurfaceRole::Preview,
                                              scene_, dock.tone),
                                 animate);
    }
}

void DockWindow::SetSceneSample(const SceneSample& sample, bool animate) {
    SetAppearance(kind_, system_tone_, sample, animate);
}

bool DockWindow::ProbePaused() const {
    // 预览、菜单或提示打开时会覆盖任务栏外沿环带，暂停采样以保留上一次真实环境。
    if (preview_ != nullptr && preview_->occupying()) {
        return true;
    }
    if (menu_ != nullptr && menu_->open()) {
        return true;
    }
    return tooltip_ != nullptr && tooltip_->presented();
}

void DockWindow::OnThemeApplied(const ThemeTokens& tokens) {
    palette_ = MakeWindowPalette(tokens);
}

float DockWindow::DpiScale() const {
    return static_cast<float>(dpi()) / 96.0f;
}

float DockWindow::MaxWidthDip() const {
    const ShellEnvironment& env = environment_.Get();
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
    for (size_t i = 0; i < model_.apps.size(); ++i) {
        if (model_.apps[i].key == key) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void DockWindow::SetModel(DockModel model) {
    if (SameModel(model_, model) && width_current_ > 0.0f) {
        return;
    }
    const DockLayout next_layout = ComputeDockLayout(model, MaxWidthDip(), scroll_offset_);
    // 模型变化可能同时改变滚动上限：采用布局回写的实际位移
    scroll_offset_ = next_layout.scroll_offset;
    const float previous_width = width_current_ > 0.0f ? width_current_ : next_layout.width_dip;
    // 视图状态按稳定键迁移：重排或后台快照重建后，
    // 运行指示、放大倍率与位移动画不会错位到相邻图标
    std::vector<std::wstring> old_keys;
    old_keys.reserve(model_.apps.size());
    for (const auto& app : model_.apps) {
        old_keys.push_back(app.key);
    }
    const std::vector<float> old_magnify = magnify_;
    const std::vector<float> old_magnify_velocity = magnify_velocity_;
    const std::vector<float> old_shifts = shifts_;
    model_ = std::move(model);
    layout_ = next_layout;
    const auto remap = [&](std::vector<float>& values, const std::vector<float>& previous,
                           float fallback) {
        values.assign(model_.apps.size(), fallback);
        for (size_t i = 0; i < model_.apps.size(); ++i) {
            for (size_t j = 0; j < old_keys.size(); ++j) {
                if (old_keys[j] == model_.apps[i].key) {
                    values[i] = previous[j];
                    break;
                }
            }
        }
    };
    remap(magnify_, old_magnify, 1.0f);
    remap(magnify_velocity_, old_magnify_velocity, 0.0f);
    remap(shifts_, old_shifts, 0.0f);
    std::vector<std::wstring> new_keys;
    new_keys.reserve(model_.apps.size());
    for (const auto& app : model_.apps) {
        new_keys.push_back(app.key);
    }
    indicators_.Remap(old_keys, new_keys);
    // 拖拽释放引发的模型更新：把释放瞬间的视觉位置换算成新格位上的位移，
    // 随后由 UpdateReorderShifts 的松手分支缓动归零，完成落位动画
    ApplySettleOffsets();
    // 新模型默认不带激活态，必须立即按当前前台窗口补齐；
    // 指示线的生长与淡入由帧循环推进，不在模型更新时直接落位
    ApplyForegroundActive();

    if (pressed_model_ >= static_cast<int>(model_.apps.size())) {
        pressed_model_ = -1;
        pressed_ = false;
        pressed_key_.clear();
    }
    // 按下与拖拽以稳定键为身份重新解析：后台快照重建不得让用户手势静默失效
    if (!pressed_key_.empty()) {
        const int index = FindModelIndexByKey(pressed_key_);
        if (index < 0) {
            pressed_ = false;
            pressed_model_ = -1;
            pressed_key_.clear();
        } else {
            pressed_model_ = index;
        }
    }
    if (dragging_) {
        const int index = FindModelIndexByKey(drag_key_);
        const DockApp* app = index >= 0 ? AppAt(index) : nullptr;
        if (app == nullptr || !app->pinned || app->pinned_index < 0) {
            CancelInteraction();
        } else {
            drag_model_ = index;
            drag_from_pinned_ = app->pinned_index;
            drag_insert_ = PinnedInsertionIndex(layout_, drag_x_);
        }
    }
    if (hover_model_ >= static_cast<int>(model_.apps.size())) {
        hover_model_ = -1;
        hover_key_.clear();
        hover_.Set(-1);
        HideTooltip();
        if (preview_ != nullptr) {
            preview_->OnHoverChanged(nullptr);
        }
    }
    if (launch_model_ >= 0) {
        // 启动跳动按稳定键重新解析：模型重建后动画继续跟随被点击的应用
        const int index = FindModelIndexByKey(launch_key_);
        const DockApp* launched = index >= 0 ? AppAt(index) : nullptr;
        if (launched == nullptr || launched->running) {
            launch_animating_ = false;
            launch_model_ = -1;
            launch_key_.clear();
        } else {
            launch_model_ = index;
        }
    }

    width_from_ = previous_width;
    width_target_ = layout_.width_dip;
    width_started_ = AnimationClockSeconds();
    // 入场期间窗口正在滑入：宽度直接落位，避免宽度动画与壳体位移叠加抖动
    width_animating_ = shown_ && !entrance_.active() && AnimationsEnabled() &&
                       std::abs(width_target_ - previous_width) > 0.5f;
    if (!width_animating_) {
        width_current_ = width_target_;
    }
    if (width_current_ <= 0.0f) {
        width_current_ = width_target_;
    }
    if (shown_ && (width_animating_ || std::abs(width_target_ - previous_width) > 0.5f)) {
        ApplyWindowBounds();
    }
    // 预览的卡片身份以窗口句柄为准：模型刷新只做增量同步，不重播入场
    NotifyPreviewModel();
    RefreshHoverFromCursor();
    Refresh();
    StartFrames();
}

void DockWindow::Reposition() {
    // 布局与可用宽度相关：DPI/工作区变化后必须按新上限重算，而不是沿用旧宽度
    layout_ = ComputeDockLayout(model_, MaxWidthDip(), scroll_offset_);
    scroll_offset_ = layout_.scroll_offset;
    width_animating_ = false;
    width_target_ = layout_.width_dip;
    width_current_ = width_target_;
    ApplyWindowBounds();
    Refresh();
}

void DockWindow::DesiredSurfaceCapacity(int required_width,
                                        int required_height,
                                        int* capacity_width,
                                        int* capacity_height) const {
    // 宽度动画会逐帧增大窗口：按当前工作区最大宽度一次分配容量，动画全程不重建表面
    const ShellEnvironment& env = environment_.Get();
    const unsigned monitor_dpi = env.dpi > 0 ? env.dpi : 96;
    const float scale = static_cast<float>(monitor_dpi) / 96.0f;
    const int work_width = std::max(1, static_cast<int>(env.work.right - env.work.left));
    const int height_dip = static_cast<int>(std::lround(
        (metric::kDockHeight + metric::kWindowPad * 2.0f) * scale));
    *capacity_width = std::max(required_width, work_width);
    *capacity_height = std::max(required_height, std::max(1, height_dip));
}

void DockWindow::ApplyEnvironmentGeometry() {
    Reposition();
    ReanchorPreview();
}

void DockWindow::ApplyWindowBounds() {
    // 只读外壳环境快照：宽度动画逐帧调用也不会发起跨进程查询
    const ShellEnvironment& env = environment_.Get();
    const RECT work = env.work;
    const unsigned monitor_dpi = env.dpi;
    SetMonitorDpi(monitor_dpi);
    const float scale = static_cast<float>(monitor_dpi) / 96.0f;
    const int width_px = std::max(1, static_cast<int>(std::lround(width_current_ * scale)));
    const int height_px = std::max(1, static_cast<int>(std::lround(layout_.height_dip * scale)));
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
    if (!cursor_inside_ || pressed_ || dragging_ || external_drag_) {
        return;
    }
    const int cell = HitDockCell(layout_, cursor_x_, cursor_y_);
    const bool brand = cell < 0 && HitDockBrand(layout_, cursor_x_, cursor_y_);
    const DockApp* app = cell >= 0 ? AppAt(cell) : nullptr;
    const std::wstring key = app != nullptr ? app->key : std::wstring();
    if (cell == hover_model_ && brand == hover_brand_ &&
        (cell < 0 || key == hover_key_)) {
        return;
    }
    // 强制按当前位置重新解析，避免旧下标指向另一个应用
    hover_model_ = -1;
    hover_brand_ = false;
    hover_key_.clear();
    UpdateHoverFromPoint(cursor_x_, cursor_y_);
}

void DockWindow::ArmTooltipTimer() {
    if (tooltip_armed_ || !cursor_inside_ || pressed_ || dragging_ || external_drag_) {
        return;
    }
    if (menu_ != nullptr && menu_->open()) {
        return;
    }
    if (preview_ != nullptr && preview_->occupying()) {
        return;
    }
    if (hover_model_ < 0) {
        return;
    }
    if (tooltip_ != nullptr && tooltip_->presented()) {
        return;
    }
    // 触摸抬起后光标可能已不在任务栏上，布防前以真实光标位置复核，
    // 避免松手 420ms 后在指针所在处凭空弹出提示或预览。
    POINT cursor{};
    GetCursorPos(&cursor);
    RECT window{};
    GetWindowRect(hwnd(), &window);
    if (PtInRect(&window, cursor) == FALSE) {
        return;
    }
    SetTimer(hwnd(), kHoverTimer, 420, nullptr);
    tooltip_armed_ = true;
}

void DockWindow::DisarmTooltipTimer() {
    if (!tooltip_armed_) {
        return;
    }
    KillTimer(hwnd(), kHoverTimer);
    tooltip_armed_ = false;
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
    for (auto& app : model_.apps) {
        app.active = AppOwnsForeground(app, foreground, foreground_pid);
    }
}

void DockWindow::RefreshActiveFromForeground() {
    const HWND foreground = GetForegroundWindow();
    const DWORD foreground_pid =
        foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    bool changed = false;
    for (auto& app : model_.apps) {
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
    if (preview_ != nullptr) {
        preview_->OnForegroundChanged();
    }
}

EntranceSpec DockWindow::DockEntranceSpec() {
    EntranceSpec spec;
    spec.shell_ms = kDockEnterShellSeconds * 1000.0f;
    spec.content_delay_ms = 120.0f;
    spec.content_ms = 240.0f;
    spec.content_exit_ms = 130.0f;
    spec.item_stagger_ms = 20.0f;
    spec.item_stagger_max = 10;
    spec.shell_delay_ms = 40.0f;
    return spec;
}

void DockWindow::ShowAnimated() {
    if (shown_) {
        return;
    }
    shown_ = true;
    if (layout_.width_dip <= 0.0f) {
        SetModel(DockModel{});
    }
    Reposition();
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 退场途中重新显示：从当前进度反向接续，不回跳起点
    if (entrance_.active() && entrance_.direction() == EntranceDirection::Exit) {
        entrance_.Reverse(now, static_cast<int>(model_.apps.size()));
    } else {
        entrance_.Start(EntranceDirection::Enter, now, animate);
    }
    exit_slide_pending_ = false;
    entrance_pulse_done_ = false;
    if (animate) {
        const float scale = DpiScale();
        SlideIn(static_cast<int>(std::lround(kDockEnterOffsetDip * scale)),
                kDockEnterShellSeconds);
        MarkShown();
    } else {
        // 禁用动画时直接收敛，不留下反向接续的中间透明度
        entrance_.Stop();
        Show(SW_SHOWNOACTIVATE);
    }
    // ShowWindow 可能把窗口提到普通栈顶部，显示后重新压回桌面层
    SendToDesktopLayer();
    // 前台归属由系统事件驱动更新，这里只需补齐当前状态
    RefreshActiveFromForeground();
}

void DockWindow::HideAnimated(float time_scale) {
    if (!shown_) {
        return;
    }
    shown_ = false;
    width_animating_ = false;
    width_current_ = width_target_;
    logo_motion_.Reset();
    DismissPreview(true);
    CancelInteraction();
    HideTooltip();
    if (menu_ != nullptr && menu_->open()) {
        menu_->Close();
    }
    const bool animate = AnimationsEnabled();
    const double now = AnimationClockSeconds();
    // 入场途中退场：从当前壳体进度与内容亮度反向接续，不回到完整形态重播
    if (entrance_.active() && entrance_.direction() == EntranceDirection::Enter) {
        entrance_.Reverse(now, static_cast<int>(model_.apps.size()));
    } else {
        entrance_.Start(EntranceDirection::Exit, now, animate, time_scale);
    }
    entrance_pulse_done_ = true;
    exit_slide_scale_ = time_scale > 0.05f ? time_scale : 1.0f;
    exit_slide_pending_ = animate;
    exit_frame_count_ = 0;
    exit_max_delta_ms_ = 0.0f;
    exit_last_frame_ = 0.0;
    if (!animate) {
        Hide();
        return;
    }
    // 壳体收回由时间线在内容先隐之后触发，帧循环先行启动
    StartFrames();
}

void DockWindow::ExternalDragEnter(std::vector<std::wstring> paths) {
    external_paths_ = std::move(paths);
    external_drag_ = true;
    external_acceptable_ = false;
    external_insert_ = 0;
    HideTooltip();
    DismissPreview(true);
    if (menu_ != nullptr && menu_->open()) {
        menu_->Close();
    }
    Refresh();
}

void DockWindow::ExternalDragOver(POINT screen_point, bool acceptable) {
    if (!external_drag_) {
        return;
    }
    external_acceptable_ = acceptable;
    RECT window{};
    GetWindowRect(hwnd(), &window);
    const float scale = DpiScale();
    const float x = static_cast<float>(screen_point.x - window.left) / (scale > 0 ? scale : 1.0f);
    external_insert_ = PinnedInsertionIndex(layout_, x);
    Refresh();
}

void DockWindow::ExternalDragLeave() {
    external_drag_ = false;
    external_acceptable_ = false;
    external_paths_.clear();
    external_insert_ = -1;
    Refresh();
}

void DockWindow::ExternalDrop(POINT, bool acceptable) {
    const std::vector<std::wstring> paths = external_paths_;
    const int insert = external_insert_;
    external_drag_ = false;
    external_acceptable_ = false;
    external_paths_.clear();
    external_insert_ = -1;
    Refresh();
    if (acceptable && !paths.empty()) {
        host_.DockAddDroppedPaths(paths, std::max(0, insert));
    }
}

void DockWindow::HideTooltip() {
    tooltip_model_ = -1;
    DisarmTooltipTimer();
    if (tooltip_ != nullptr) {
        tooltip_->HideTip();
    }
}

void DockWindow::ShowTooltipForHover() {
    if (!cursor_inside_ || dragging_ || external_drag_ ||
        (menu_ != nullptr && menu_->open()) || tooltip_ == nullptr) {
        return;
    }
    if (preview_ != nullptr && preview_->occupying()) {
        return;
    }
    if (hover_model_ < 0) {
        return;
    }
    const DockApp* app = AppAt(hover_model_);
    if (app == nullptr) {
        return;
    }
    const DockCell* cell = nullptr;
    for (const auto& candidate : layout_.cells) {
        if (candidate.model_index == hover_model_) {
            cell = &candidate;
            break;
        }
    }
    if (cell == nullptr) {
        return;
    }
    tooltip_model_ = hover_model_;
    const RECT anchor = IconScreenRect(*cell);
    HMONITOR monitor = MonitorFromPoint(POINT{(anchor.left + anchor.right) / 2, anchor.top},
                                        MONITOR_DEFAULTTONEAREST);
    tooltip_->ShowTip(app->name, anchor, monitor);
}

const DockApp* DockWindow::AppAt(int model_index) const {
    if (model_index < 0 || model_index >= static_cast<int>(model_.apps.size())) {
        return nullptr;
    }
    return &model_.apps[static_cast<size_t>(model_index)];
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

void DockWindow::OpenMenuForApp(const DockApp& app, POINT screen_point) {
    if (menu_ == nullptr) {
        return;
    }
    // 菜单与预览同为置顶浮层：先撤下预览，避免菜单展开时仍有一层缩略图悬在下方
    DismissPreview(true);
    HideTooltip();
    DockApp target = app;
    std::vector<HWND> windows;
    std::vector<MenuItem> items;
    MenuItem header;
    header.kind = MenuItem::Kind::Header;
    header.label = target.name;
    items.push_back(header);

    if (target.running && target.windows.size() > 1) {
        // 完整窗口列表：窗口过多时显式标注被省略的数量，不再静默截断为 4 个
        constexpr size_t kMaxMenuWindows = 20;
        const size_t count = std::min(target.windows.size(), kMaxMenuWindows);
        for (size_t i = 0; i < count; ++i) {
            MenuItem entry;
            entry.label = L"切换到「" + target.windows[i].title + L"」";
            entry.command = 100 + static_cast<int>(i);
            items.push_back(entry);
            windows.push_back(target.windows[i].hwnd);
        }
        if (target.windows.size() > count) {
            MenuItem more;
            more.kind = MenuItem::Kind::Header;
            more.label = L"还有 " + std::to_wstring(target.windows.size() - count) + L" 个窗口";
            items.push_back(more);
        }
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
    }

    MenuItem pin;
    pin.label = target.pinned ? L"从任务栏移除" : L"固定到任务栏";
    pin.command = 2;
    items.push_back(pin);

    if (!target.target.empty() || !target.aumid.empty()) {
        MenuItem create;
        create.label = L"新建窗口";
        create.command = 5;
        items.push_back(create);
    }

    if (!target.target.empty()) {
        MenuItem reveal;
        reveal.label = L"在资源管理器中显示";
        reveal.command = 3;
        items.push_back(reveal);
    }

    if (target.running) {
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
        MenuItem close;
        close.label = L"关闭窗口";
        close.command = 4;
        close.destructive = true;
        items.push_back(close);
    }

    menu_->Open(screen_point, std::move(items), [this, target, windows](int command) {
        if (command == 2) {
            if (target.pinned) {
                host_.DockUnpin(target.key);
            } else {
                host_.DockPin(target);
            }
        } else if (command == 3) {
            host_.DockReveal(target.target);
        } else if (command == 5) {
            // 新建窗口即再次启动该应用：单实例应用会自己开新窗口
            host_.DockLaunch(target);
        } else if (command == 4) {
            host_.DockCloseWindows(target.windows);
        } else if (command >= 100 && command < 100 + static_cast<int>(windows.size())) {
            host_.DockActivateWindow(windows[static_cast<size_t>(command - 100)]);
        }
    });
}

void DockWindow::OnTimer(UINT timer_id) {
    if (timer_id == kHoverTimer) {
        KillTimer(hwnd(), kHoverTimer);
        tooltip_armed_ = false;
        ShowHoverContent();
        return;
    }
    if (preview_ != nullptr && preview_->OnTimer(timer_id)) {
        return;
    }
}

bool DockWindow::OnFrame(float delta_seconds) {
    bool busy = false;
    // 入场/退场时间线与壳体滑动共用同一时钟：内容先隐后才触发壳体收回
    if (exit_slide_pending_) {
        const EntrancePhases phases = entrance_.Sample(AnimationClockSeconds());
        if (phases.shell < 0.999f) {
            const float scale = DpiScale();
            SlideOut(kDockExitShellSeconds * exit_slide_scale_,
                     static_cast<int>(std::lround(kDockExitOffsetDip * scale)));
            exit_slide_pending_ = false;
        }
    }
    if (entrance_.active()) {
        const EntrancePhases phases = entrance_.Sample(AnimationClockSeconds());
        // 退场帧统计：帧间隔是判断「掉帧」与「节奏」的唯一可靠依据
        if (entrance_.direction() == EntranceDirection::Exit) {
            const double now = AnimationClockSeconds();
            if (exit_last_frame_ > 0.0) {
                const float delta_ms = static_cast<float>((now - exit_last_frame_) * 1000.0);
                exit_max_delta_ms_ = std::max(exit_max_delta_ms_, delta_ms);
                ++exit_frame_count_;
            }
            exit_last_frame_ = now;
        }
        if (!entrance_pulse_done_ && entrance_.direction() == EntranceDirection::Enter &&
            phases.elapsed_seconds >= 0.24f) {
            // 徽记随内容落位轻振一次：与点击脉冲同源，振幅收敛
            entrance_pulse_done_ = true;
            logo_motion_.Pulse(AnimationClockSeconds(), kLogoClickPulse * 0.7f);
        }
        if (phases.finished) {
            if (entrance_.direction() == EntranceDirection::Exit && exit_frame_count_ > 0) {
                Log::Info("任务栏退场帧统计 frames=" + std::to_string(exit_frame_count_) +
                          " max_delta_ms=" +
                          std::to_string(static_cast<int>(std::lround(exit_max_delta_ms_))));
            }
            entrance_.Stop();
            exit_frame_count_ = 0;
            exit_max_delta_ms_ = 0.0f;
            exit_last_frame_ = 0.0;
        }
        busy = true;
    }
    if (launch_animating_) {
        const double elapsed = AnimationClockSeconds() - launch_started_;
        if (elapsed >= 0.45) {
            launch_animating_ = false;
            launch_model_ = -1;
            launch_key_.clear();
        } else {
            busy = true;
        }
    }
    if (hover_.Step(delta_seconds)) {
        busy = true;
    }
    if (UpdateMagnify(delta_seconds)) {
        busy = true;
    }
    if (UpdateIndicators(delta_seconds)) {
        busy = true;
    }
    // 徽记形态由独立状态机推进，悬浮振翅、按压收翅与点击起飞互不叠加
    const float logo_before = logo_motion_.energy();
    const bool logo_moving = logo_motion_.Step(AnimationClockSeconds(),
                                               cursor_inside_ && hover_brand_ && !dragging_,
                                               pressed_brand_, false);
    if (logo_moving || logo_motion_.energy() != logo_before) {
        busy = true;
    }
    if (UpdateReorderShifts(delta_seconds)) {
        busy = true;
    }
    if (width_animating_) {
        const float unit = motion::ElapsedUnit(
            static_cast<float>(AnimationClockSeconds() - width_started_), kWidthAnimationSeconds);
        width_current_ = width_from_ + (width_target_ - width_from_) * motion::EaseOutCubic(unit);
        ApplyWindowBounds();
        busy = true;
        if (unit >= 1.0f) {
            width_current_ = width_target_;
            width_animating_ = false;
            ApplyWindowBounds();
        }
    }
    if (busy) {
        Refresh();
    }
    return busy;
}

bool DockWindow::UpdateMagnify(float delta_seconds) {
    if (magnify_.size() != model_.apps.size()) {
        magnify_.assign(model_.apps.size(), 1.0f);
        magnify_velocity_.assign(model_.apps.size(), 0.0f);
    }
    if (!AnimationsEnabled()) {
        for (size_t i = 0; i < magnify_.size(); ++i) {
            magnify_[i] = 1.0f;
            magnify_velocity_[i] = 0.0f;
        }
        return false;
    }
    const float dt = std::clamp(delta_seconds, 0.0f, 1.0f / 30.0f);
    // 指针进入预览面板后，锚定图标保持抬起：以该格中心作为虚拟指针位置，
    // 其余图标按距离正常回落，任务栏与预览之间的归属关系不会断开。
    const bool holding = preview_ != nullptr && preview_->holding(hover_key_);
    const bool active = (cursor_inside_ || holding) && !dragging_ && !external_drag_;
    float pointer_x = cursor_x_;
    if (!cursor_inside_) {
        const DockCell* anchor_cell = CellForModel(hover_model_);
        if (anchor_cell != nullptr) {
            pointer_x = (anchor_cell->cell.left + anchor_cell->cell.right) * 0.5f;
        }
    }
    // 邻域高斯衰减：只让光标下的图标明显放大，紧邻图标仅有约 4% 的跟随，
    // 再远一格几乎不受影响，避免整排被一起撑起来。
    constexpr float kAmplitude = 0.26f;
    constexpr float kSigma = 22.0f;
    // 低阻尼弹簧：轻微过冲后回落，动效有弹性但不拖泥带水。
    const float omega = 6.2831853f * 2.6f;
    constexpr float kDamping = 0.70f;
    bool busy = false;
    for (size_t i = 0; i < magnify_.size() && i < layout_.cells.size(); ++i) {
        float target = 1.0f;
        if (active) {
            const RectF& cell = layout_.cells[i].cell;
            const float dx = pointer_x - (cell.left + cell.right) * 0.5f;
            target = 1.0f + kAmplitude * std::exp(-(dx * dx) / (2.0f * kSigma * kSigma));
        }
        float& value = magnify_[i];
        float& velocity = magnify_velocity_[i];
        const float acceleration =
            omega * omega * (target - value) - 2.0f * kDamping * omega * velocity;
        velocity += acceleration * dt;
        value = std::clamp(value + velocity * dt, 0.9f, 1.4f);
        if (std::abs(target - value) < 0.0008f && std::abs(velocity) < 0.004f) {
            value = target;
            velocity = 0.0f;
        } else {
            busy = true;
        }
    }
    return busy;
}

bool DockWindow::UpdateIndicators(float delta_seconds) {
    indicator_targets_.clear();
    indicator_targets_.reserve(model_.apps.size());
    for (size_t i = 0; i < model_.apps.size(); ++i) {
        DockIndicator::Target target;
        target.running = model_.apps[i].running;
        target.active = model_.apps[i].active;
        target.hover = hover_.Alpha(static_cast<int>(i) + 1);
        indicator_targets_.push_back(target);
    }
    return indicators_.Step(indicator_targets_, delta_seconds, AnimationsEnabled());
}

bool DockWindow::UpdateReorderShifts(float delta_seconds) {
    if (shifts_.size() != model_.apps.size()) {
        shifts_.assign(model_.apps.size(), 0.0f);
    }
    if (!dragging_) {
        bool busy = false;
        for (float& shift : shifts_) {
            if (std::abs(shift) > 0.02f) {
                shift = motion::Approach(shift, 0.0f, delta_seconds, 0.03f);
                busy = true;
            } else {
                shift = 0.0f;
            }
        }
        return busy;
    }
    // 位移距离取实际布局节拍：固定项过多时格位被压缩，动画必须跟随真实间距
    float step = metric::kAppCell + metric::kCellGap;
    if (layout_.cells.size() > 1) {
        const float measured = layout_.cells[1].cell.left - layout_.cells[0].cell.left;
        if (measured > 0.5f) {
            step = measured;
        }
    }
    bool busy = false;
    for (size_t i = 0; i < shifts_.size(); ++i) {
        const int pinned = model_.apps[i].pinned_index;
        float target = 0.0f;
        if (pinned >= 0 && model_.apps[i].pinned && pinned != drag_from_pinned_ &&
            drag_insert_ >= 0) {
            if (drag_from_pinned_ < drag_insert_ && pinned > drag_from_pinned_ &&
                pinned < drag_insert_) {
                target = -step;
            } else if (drag_insert_ < drag_from_pinned_ && pinned >= drag_insert_ &&
                       pinned < drag_from_pinned_) {
                target = step;
            }
        }
        const float next = motion::Approach(shifts_[i], target, delta_seconds, 0.026f);
        if (std::abs(next - shifts_[i]) > 0.0005f) {
            busy = true;
        }
        shifts_[i] = std::abs(next - target) < 0.002f ? target : next;
    }
    return busy;
}

void DockWindow::OnDpiChanged(unsigned dpi) {
    environment_.SetDpiHint(dpi);
    environment_.Invalidate();
    Reposition();
    ReanchorPreview();
}

void DockWindow::OnDisplayChange() {
    // 显示器拓扑/分辨率变化等待采集线程发布新快照后由宿主统一收敛，
    // 避免用旧快照重排任务栏与预览造成错误位置。
    environment_.Invalidate();
}

void DockWindow::OnSettingChange() {
    environment_.Invalidate();
}

}  // namespace gw
