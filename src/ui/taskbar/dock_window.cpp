#include "ui/taskbar/dock_window.h"

#include "platform/drop_paths.h"
#include "platform/log.h"
#include "platform/shell_environment.h"
#include "platform/shortcut.h"
#include "platform/win_util.h"
#include "ui/core/frame_clock.h"
#include "ui/core/motion.h"
#include "ui/core/painter.h"

#include <oleidl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

namespace gw {
namespace {

constexpr float kWidthAnimationSeconds = 0.18f;

bool SameDockApp(const DockApp& left, const DockApp& right) {
    const uint64_t left_icon = left.icon ? left.icon->id : 0;
    const uint64_t right_icon = right.icon ? right.icon->id : 0;
    return left.key == right.key && left.name == right.name && left.target == right.target &&
           left.aumid == right.aumid && left.pinned == right.pinned &&
           left.running == right.running && left.active == right.active &&
           left.pinned_index == right.pinned_index && left_icon == right_icon &&
           left.windows == right.windows;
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

DockWindow::DockWindow(Graphics& graphics, DockHost& host, IconCache& icons, Theme theme,
                       ShellEnvironmentCache& environment)
    : CompositedWindow(graphics, kDockClass),
      host_(host),
      icons_(icons),
      environment_(environment),
      theme_(theme),
      palette_(MakePalette(theme)) {}

DockWindow::~DockWindow() {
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
    // 玻璃层本身不铺底色，只由发丝边与顶部受光定义形状。
    SetGlassFrameInset(metric::kWindowPad, metric::kDockRadius);
    SetModel(DockModel{});
    drop_target_ = new DockDropTarget(this);
    if (SUCCEEDED(RegisterDragDrop(hwnd(), drop_target_))) {
        drop_registered_ = true;
    } else {
        Log::Warn("任务栏拖放注册失败");
    }
    return true;
}

void DockWindow::SetTheme(Theme theme) {
    theme_ = theme;
    palette_ = MakePalette(theme);
    if (menu_ != nullptr) {
        menu_->SetPalette(palette_);
    }
    Refresh();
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
    const DockLayout next_layout = ComputeDockLayout(model, MaxWidthDip());
    const float previous_width = width_current_ > 0.0f ? width_current_ : next_layout.width_dip;
    model_ = std::move(model);
    layout_ = next_layout;
    // 新模型默认不带激活态，必须立即按当前前台窗口补齐，避免运行指示闪回短横线
    ApplyForegroundActive();
    indicator_.resize(model_.apps.size(), 0.0f);
    for (size_t i = 0; i < model_.apps.size() && i < indicator_.size(); ++i) {
        if (model_.apps[i].running) {
            indicator_[i] = std::max(indicator_[i], model_.apps[i].active ? 1.0f : 0.0f);
        }
    }

    shifts_.resize(model_.apps.size(), 0.0f);
    magnify_.resize(model_.apps.size(), 1.0f);
    magnify_velocity_.resize(model_.apps.size(), 0.0f);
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
    }
    if (launch_model_ >= 0 && launch_model_ < static_cast<int>(model_.apps.size()) &&
        model_.apps[static_cast<size_t>(launch_model_)].running) {
        launch_animating_ = false;
    }

    width_from_ = previous_width;
    width_target_ = layout_.width_dip;
    width_started_ = AnimationClockSeconds();
    width_animating_ = shown_ && AnimationsEnabled() &&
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
    RefreshHoverFromCursor();
    Refresh();
    StartFrames();
}

void DockWindow::Reposition() {
    // 布局与可用宽度相关：DPI/工作区变化后必须按新上限重算，而不是沿用旧宽度
    layout_ = ComputeDockLayout(model_, MaxWidthDip());
    width_animating_ = false;
    width_target_ = layout_.width_dip;
    width_current_ = width_target_;
    ApplyWindowBounds();
    Refresh();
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
    if (hover_model_ < 0) {
        return;
    }
    if (tooltip_ != nullptr && tooltip_->presented()) {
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
    for (auto& app : model_.apps) {
        bool active = false;
        if (foreground != nullptr) {
            for (const auto& window : app.windows) {
                if (window.hwnd == foreground) {
                    active = true;
                    break;
                }
            }
        }
        app.active = active;
    }
}

void DockWindow::RefreshActiveFromForeground() {
    const HWND foreground = GetForegroundWindow();
    bool changed = false;
    for (auto& app : model_.apps) {
        bool active = false;
        if (foreground != nullptr) {
            for (const auto& window : app.windows) {
                if (window.hwnd == foreground) {
                    active = true;
                    break;
                }
            }
        }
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

void DockWindow::ShowAnimated() {
    if (shown_) {
        return;
    }
    shown_ = true;
    if (layout_.width_dip <= 0.0f) {
        SetModel(DockModel{});
    }
    Reposition();
    if (AnimationsEnabled()) {
        const float scale = DpiScale();
        SlideIn(static_cast<int>(std::lround(72.0f * scale)));
    } else {
        Show(SW_SHOWNOACTIVATE);
    }
    // ShowWindow 可能把窗口提到普通栈顶部，显示后重新压回桌面层
    SendToDesktopLayer();
    RefreshActiveFromForeground();
    // 原生任务栏的前台归属需要持续跟随，250ms 轮询只做 HWND 比较，开销极低
    SetTimer(hwnd(), kActiveTimer, 250, nullptr);
}

void DockWindow::HideAnimated() {
    if (!shown_) {
        return;
    }
    shown_ = false;
    width_animating_ = false;
    width_current_ = width_target_;
    KillTimer(hwnd(), kActiveTimer);
    logo_motion_.Reset();
    CancelInteraction();
    HideTooltip();
    if (menu_ != nullptr && menu_->open()) {
        menu_->Close();
    }
    if (AnimationsEnabled()) {
        SlideOut();
    } else {
        Hide();
    }
}

void DockWindow::ExternalDragEnter(std::vector<std::wstring> paths) {
    external_paths_ = std::move(paths);
    external_drag_ = true;
    external_acceptable_ = false;
    external_insert_ = 0;
    HideTooltip();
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

void DockWindow::OpenMenuFor(int model_index, POINT screen_point) {
    const DockApp* app = AppAt(model_index);
    if (app == nullptr || menu_ == nullptr) {
        return;
    }
    HideTooltip();
    DockApp target = *app;
    std::vector<HWND> windows;
    std::vector<MenuItem> items;
    MenuItem header;
    header.kind = MenuItem::Kind::Header;
    header.label = target.name;
    items.push_back(header);

    if (target.running && target.windows.size() > 1) {
        const size_t count = std::min<size_t>(target.windows.size(), 4);
        for (size_t i = 0; i < count; ++i) {
            MenuItem entry;
            entry.label = L"切换到「" + target.windows[i].title + L"」";
            entry.command = 100 + static_cast<int>(i);
            items.push_back(entry);
            windows.push_back(target.windows[i].hwnd);
        }
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
    }

    MenuItem pin;
    pin.label = target.pinned ? L"从任务栏移除" : L"固定到任务栏";
    pin.command = 2;
    items.push_back(pin);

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
        } else if (command == 4) {
            host_.DockCloseWindows(target.windows);
        } else if (command >= 100 && command < 100 + static_cast<int>(windows.size())) {
            host_.DockActivateWindow(windows[static_cast<size_t>(command - 100)]);
        }
    });
}

void DockWindow::OnTimer(UINT timer_id) {
    if (timer_id == kActiveTimer) {
        RefreshActiveFromForeground();
        return;
    }
    if (timer_id == kHoverTimer) {
        KillTimer(hwnd(), kHoverTimer);
        tooltip_armed_ = false;
        ShowTooltipForHover();
    }
}

bool DockWindow::OnFrame(float delta_seconds) {
    bool busy = false;
    if (launch_animating_) {
        const double elapsed = AnimationClockSeconds() - launch_started_;
        if (elapsed >= 0.45) {
            launch_animating_ = false;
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
    const bool active = cursor_inside_ && !dragging_ && !external_drag_;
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
            const float dx = cursor_x_ - (cell.left + cell.right) * 0.5f;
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
    if (indicator_.size() != model_.apps.size()) {
        indicator_.assign(model_.apps.size(), 0.0f);
    }
    bool busy = false;
    for (size_t i = 0; i < indicator_.size(); ++i) {
        const DockApp& app = model_.apps[i];
        // 只运行未激活时保持短横线；前台激活或悬停时过渡到完整横线。
        float target = 0.0f;
        if (app.running) {
            const float hover = hover_.Alpha(static_cast<int>(i) + 1);
            target = std::max(app.active ? 1.0f : 0.0f, hover);
        }
        const float next = motion::Approach(indicator_[i], target, delta_seconds, 0.05f);
        if (std::abs(next - indicator_[i]) > 0.0005f) {
            busy = true;
        }
        indicator_[i] = std::abs(next - target) < 0.002f ? target : next;
    }
    return busy;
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

void DockWindow::OnDpiChanged(unsigned) {
    environment_.Invalidate();
    Reposition();
}

void DockWindow::OnDisplayChange() {
    environment_.Invalidate();
    Reposition();
}

void DockWindow::OnSettingChange() {
    environment_.Invalidate();
    Reposition();
}

}  // namespace gw
