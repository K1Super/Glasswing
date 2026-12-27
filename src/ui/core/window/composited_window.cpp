#include "ui/core/window/composited_window.h"

#include "base/log.h"
#include "base/messages.h"
#include "base/win_util.h"
#include "ui/core/composition/composition_surface.h"
#include "ui/core/motion/frame_clock.h"
#include "ui/core/render/graphics_device_rules.h"
#include "ui/core/motion/motion.h"
#include "ui/core/render/painter.h"
#include "ui/core/render/render_backend.h"
#include "ui/core/composition/surface_policy.h"
#include "ui/core/theme/theme.h"

#include <d2d1helper.h>
#include <dwmapi.h>
#include <dxgi.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 合成器条带层宿主：把中立条带帧翻译为合成器实现参数，失败归层自身退避。
class CompositorLayerHost final : public ILayerHost {
public:
    void Bind(CompositorSurface* surface) { surface_ = surface; }

    bool EnsureStrip(int width, int height) override {
        if (surface_ == nullptr) {
            return false;
        }
        bool created = false;
        return surface_->EnsureStripSurface(width, height, &created);
    }
    HRESULT BeginStripDraw(ID2D1DeviceContext** context, POINT* offset) override {
        return surface_ != nullptr ? surface_->BeginStripDraw(context, offset) : E_UNEXPECTED;
    }
    HRESULT EndStripDraw() override {
        return surface_ != nullptr ? surface_->EndStripDraw() : E_UNEXPECTED;
    }
    StripApply ApplyStrip(const StripFrame& frame) override {
        if (surface_ == nullptr) {
            return StripApply::Failed;
        }
        CompositorStrip::Frame mapped;
        mapped.viewport_left = frame.viewport_left;
        mapped.viewport_top = frame.viewport_top;
        mapped.viewport_width = frame.viewport_width;
        mapped.viewport_height = frame.viewport_height;
        mapped.corner_radius = frame.corner_radius;
        mapped.fade_dip = frame.fade_dip;
        mapped.cycle_dip = frame.cycle_dip;
        mapped.strip_width_dip = frame.strip_width_dip;
        mapped.strip_height_dip = frame.strip_height_dip;
        mapped.speed_dip_per_second = frame.speed_dip_per_second;
        mapped.start_phase_dip = frame.start_phase_dip;
        mapped.restart_animation = frame.restart_animation;
        switch (surface_->ApplyStrip(mapped)) {
            case CompositorStrip::ApplyResult::Applied:
                return StripApply::Applied;
            case CompositorStrip::ApplyResult::Skipped:
                return StripApply::Skipped;
            case CompositorStrip::ApplyResult::Failed:
                return StripApply::Failed;
        }
        return StripApply::Failed;
    }
    void HideStrip() override {
        if (surface_ != nullptr) {
            surface_->HideStrip();
        }
    }
    void FailStrip() override {
        if (surface_ != nullptr) {
            surface_->FailStrip();
        }
    }
    void RecoverStrip() override {
        if (surface_ != nullptr) {
            surface_->AdvanceStripRetry(true);
        }
    }
    unsigned StripRetryWaitMs() const override {
        return surface_ != nullptr ? static_cast<unsigned>(surface_->StripRetryWaitMs()) : 0;
    }

private:
    CompositorSurface* surface_{nullptr};
};

}  // namespace

// 默认渲染后端：把窗口既有的组合资源与呈现路径包装成 seam，行为与迁移前一致。
class CompositedWindow::WindowBackend final : public RenderBackend {
public:
    explicit WindowBackend(CompositedWindow& owner) : owner_(owner) {}

    bool EnsureTarget(HWND window) override {
        (void)window;
        return owner_.EnsureTarget();
    }
    bool EnsureSurface(int width, int height) override {
        const bool ok = owner_.EnsureSurface(width, height);
        if (!ok) {
            last_domain_ = DrawFailureDomain::Surface;
        }
        return ok;
    }
    HRESULT BeginDraw(ID2D1DeviceContext** context, POINT* offset) override {
        Microsoft::WRL::ComPtr<ID2D1DeviceContext> holder;
        const HRESULT hr = owner_.BeginSurfaceDraw(&holder, offset);
        if (SUCCEEDED(hr)) {
            *context = holder.Detach();
        } else {
            *context = nullptr;
            last_domain_ = DrawFailureDomain::Surface;
        }
        return hr;
    }
    HRESULT EndDraw() override {
        const HRESULT hr = owner_.EndSurfaceDraw();
        if (FAILED(hr)) {
            last_domain_ = DrawFailureDomain::Surface;
        }
        return hr;
    }
    HRESULT Present(float content_scale, unsigned dpi) override {
        if (owner_.compositor_surface_) {
            // 视觉树几何由表面容量与 DPI 推导，呈现缩放交给根容器；
            // 合成器在下一帧统一提交，不存在逐窗 dcomp Commit。
            owner_.compositor_surface_->SyncLayout(dpi);
            owner_.compositor_surface_->SetContentScale(content_scale);
            return S_OK;
        }
        if (!owner_.visual_ || owner_.graphics_.dcomp() == nullptr) {
            last_domain_ = DrawFailureDomain::Target;
            return E_UNEXPECTED;
        }
        owner_.visual_->SetTransform(
            D2D1::Matrix3x2F::Scale(content_scale, content_scale));
        const HRESULT hr = owner_.graphics_.dcomp()->Commit();
        if (FAILED(hr)) {
            last_domain_ = DrawFailureDomain::Target;
        }
        return hr;
    }
    bool SupportsCompositionLayers() const override {
        return owner_.compositor_surface_ != nullptr;
    }
    ILayerHost* layers() override {
        layer_host_.Bind(owner_.compositor_surface_.get());
        return owner_.compositor_surface_ ? &layer_host_ : nullptr;
    }
    DrawFailureDomain last_domain() const override { return last_domain_; }

    void ReleaseSurface() override {
        owner_.ReleaseSurfaceResources();
        owner_.ScheduleDeviceRetry(500);
    }
    void ReleaseTarget() override {
        owner_.ReleaseSurfaceResources();
        owner_.visual_.Reset();
        owner_.target_.Reset();
        owner_.device_generation_ = 0;
        owner_.ScheduleDeviceRetry(500);
    }
    void ReleaseDeviceResources() override {
        owner_.ReleaseDeviceResources();
        owner_.ScheduleDeviceRetry(500);
    }
    void FallbackBackend() override {
        owner_.FallbackBackend();
    }

private:
    CompositedWindow& owner_;
    CompositorLayerHost layer_host_;
    DrawFailureDomain last_domain_{DrawFailureDomain::Surface};
};

CompositedWindow::CompositedWindow(Graphics& graphics, std::wstring class_name,
                                   const ThemeTokens& initial_tokens)
    : CompositedWindow(graphics, std::move(class_name), initial_tokens, nullptr) {}

CompositedWindow::CompositedWindow(Graphics& graphics,
                                   std::wstring class_name,
                                   const ThemeTokens& initial_tokens,
                                   std::unique_ptr<RenderBackend> backend)
    : graphics_(graphics), class_name_(std::move(class_name)), backend_(std::move(backend)) {
    // 窗口创建前先持有调用方按表面角色解析的完整令牌：
    // 任何提前绘制都不会出现透明、未初始化或与当前主题不一致的颜色。
    theme_tokens_ = initial_tokens;
    theme_transition_.Snap(theme_tokens_);
    if (!backend_) {
        backend_ = std::make_unique<WindowBackend>(*this);
    }
    RegisterCompositedWindow(this);
}

CompositedWindow::~CompositedWindow() {
    UnregisterCompositedWindow(this);
    Destroy();
}

bool CompositedWindow::Create(int x, int y, int width, int height, DWORD ex_style) {
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
    window_class.lpfnWndProc = &CompositedWindow::WndProc;
    window_class.hInstance = instance;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = class_name_.c_str();
    if (RegisterClassExW(&window_class) == 0 &&
        GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        Log::Error("窗口类注册失败: " + WideToUtf8(class_name_));
        return false;
    }

    hwnd_ = CreateWindowExW(ex_style,
                            class_name_.c_str(),
                            L"",
                            WS_POPUP,
                            x,
                            y,
                            width,
                            height,
                            nullptr,
                            nullptr,
                            instance,
                            this);
    if (hwnd_ == nullptr) {
        Log::Error("窗口创建失败: " + WideToUtf8(class_name_) +
                   " err=" + std::to_string(GetLastError()));
        return false;
    }
    // 保留重定向表面：窗口区域依赖它裁剪圆角形状，去掉后圆角区域会失效。
    // 滑入/原点呈现都以 final_rect_ 为基准；创建时未显式 SetBounds 的窗口
    // 必须在此记录完整尺寸，否则首帧会按 0×0 定位。
    final_rect_ = {x, y, x + width, y + height};
    dpi_ = GetDpiForWindow(hwnd_);
    if (dpi_ == 0) {
        dpi_ = GetSystemDpi();
    }
    effective_dpi_ = dpi_;
    // 构造期已持有磨砂令牌的窗口在创建后立即声明模糊意图，首次区域提交时挂载。
    if (theme_tokens_.surface.blur) {
        glass_blur_ = true;
    }
    if (!EnsureTarget()) {
        Destroy();
        return false;
    }
    return true;
}

void CompositedWindow::Show(int command) {
    if (hwnd_ == nullptr) {
        return;
    }
    // 直接展示：隐藏态先按完整不透明度画好一帧，再显示窗口。
    // 否则窗口会先以空白表面出现一帧，表现为闪黑，随后才出现内容。
    if (IsWindowVisible(hwnd_) == FALSE) {
        render_alpha_ = 1.0f;
        hidden_draw_allowed_ = true;
        DrawNow(DrawDirty::Content);
        hidden_draw_allowed_ = false;
    }
    // 直接展示：立即收敛到完整形态，并让 presence 与真实可见性同源。
    // 仅改可见性而不更新 presence 会让命中测试与输入守卫永久判定为不可交互。
    ApplyPresenceOutcome(presence_controller_.ShowNow(AnimationClockSeconds()));
    ShowWindow(hwnd_, command);
    RefreshGlassRegion();
    if (glass_blur_ && !blur_applied_) {
        ApplyRegionBlur();
    }
}

void CompositedWindow::Hide() {
    ApplyPresenceOutcome(presence_controller_.HideSilent(AnimationClockSeconds()));
    // 隐藏会取消系统的鼠标离开通知，必须同步复位跟踪状态；
    // 否则再次显示后不会重新注册 TrackMouseEvent，悬停永远无法退出。
    tracking_mouse_ = false;
    if (hwnd_ != nullptr) {
        // 隐藏窗口必须摘除背板模糊：保留模糊区域会让下一次显示以旧形状闪现。
        DisableRegionBlur();
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void CompositedWindow::Destroy() {
    StopFrames();
    // 销毁只复位状态机，不结算宿主资源：析构路径由各窗口自行释放
    presence_controller_.Destroy();
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, window_timers::kDeviceRetry);
        DisableRegionBlur();
        // 合成目标持有该窗口句柄的视觉树，必须先于窗口销毁释放
        compositor_surface_.reset();
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    // 只释放设备相关资源；呈现/滑动/区域/背板状态由下方显式复位
    ReleaseDeviceResources();
    render_alpha_ = 1.0f;
    tracking_mouse_ = false;
    region_applied_ = false;
    bounds_pending_ = false;
}

void CompositedWindow::SetBounds(int x, int y, int width, int height) {
    if (hwnd_ == nullptr) {
        return;
    }
    final_rect_ = {x, y, x + width, y + height};
    if (presence_controller_.reveal_animating()) {
        // 呈现过程中只更新完整尺寸，窗口实际矩形由呈现帧围绕锚点计算
        ApplyRevealBounds();
        return;
    }
    // 帧循环运行期间的尺寸变化推迟到 Render 绘制完新尺寸内容后统一写入窗口：
    // 先扩窗口会让新区域短暂承载上一帧较小或空白的表面。
    if (frames_running_ && presence_controller_.state() == PresenceState::Shown) {
        RECT current{};
        GetWindowRect(hwnd_, &current);
        const bool size_changed =
            (current.right - current.left) != width || (current.bottom - current.top) != height;
        if (size_changed) {
            pending_rect_ = final_rect_;
            bounds_pending_ = true;
            if (presence_controller_.slide_animating()) {
                // 滑动与形变重叠：待提交矩形同步当前滑动位移，避免位置跳回终点
                ApplySlide();
            }
            return;
        }
    }
    if (presence_controller_.slide_animating()) {
        // 滑动过程中只更新完整尺寸，窗口实际位置由滑动帧计算
        ApplySlide();
        return;
    }
    bounds_pending_ = false;
    // 只调整位置尺寸，不改变窗口层级：置顶窗口保持置顶，普通窗口保持普通。
    SetWindowPos(hwnd_, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
    RefreshGlassRegion();
}

void CompositedWindow::SetGlassFrameInset(float inset_dip, float radius_dip) {
    glass_frame_.valid = true;
    glass_frame_.inset = true;
    glass_frame_.inset_dip = inset_dip;
    glass_frame_.radius_dip = radius_dip;
    RefreshGlassRegion();
}

void CompositedWindow::RefreshGlassRegion() {
    if (hwnd_ == nullptr || !glass_frame_.valid) {
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    const float dpi_value = static_cast<float>(dpi());
    const float scale = dpi_value > 0.0f ? dpi_value / 96.0f : 1.0f;
    RectF rect = glass_frame_.rect;
    if (glass_frame_.inset) {
        rect.left = glass_frame_.inset_dip;
        rect.top = glass_frame_.inset_dip;
        rect.right = static_cast<float>(client.right) / scale -
                     glass_frame_.inset_dip;
        rect.bottom = static_cast<float>(client.bottom) / scale -
                      glass_frame_.inset_dip;
    }
    // 外扩 1px：让内容边缘的抗锯齿落在圆角区域内部，避免被窗口区域硬裁切。
    rect.left -= 1.0f;
    rect.top -= 1.0f;
    rect.right += 1.0f;
    rect.bottom += 1.0f;

    const float max_x = static_cast<float>(client.right) / scale;
    const float max_y = static_cast<float>(client.bottom) / scale;
    rect.left = std::clamp(rect.left, 0.0f, max_x);
    rect.top = std::clamp(rect.top, 0.0f, max_y);
    rect.right = std::clamp(rect.right, 0.0f, max_x);
    rect.bottom = std::clamp(rect.bottom, 0.0f, max_y);

    const int left = static_cast<int>(std::lround(rect.left * scale));
    const int top = static_cast<int>(std::lround(rect.top * scale));
    const int right = static_cast<int>(std::lround(rect.right * scale));
    const int bottom = static_cast<int>(std::lround(rect.bottom * scale));
    if (right - left < 4 || bottom - top < 4) {
        return;
    }
    const int diameter = std::max(
        4, static_cast<int>(std::lround((glass_frame_.radius_dip + 1.0f) * 2.0f * scale)));
    if (region_applied_ && left == region_left_ && top == region_top_ &&
        right == region_right_ && bottom == region_bottom_ &&
        diameter == region_diameter_) {
        // 区域未变但模糊尚未挂上（例如刚开启磨砂）：只补一次挂载，不重建区域。
        if (glass_blur_ && !blur_applied_) {
            ApplyRegionBlur();
        }
        return;
    }
    HRGN region = CreateRoundRectRgn(left,
                                     top,
                                     right + 1,
                                     bottom + 1,
                                     diameter,
                                     diameter);
    if (region == nullptr) {
        return;
    }
    if (SetWindowRgn(hwnd_, region, FALSE) == 0) {
        DeleteObject(region);
        return;
    }
    region_applied_ = true;
    region_left_ = left;
    region_top_ = top;
    region_right_ = right;
    region_bottom_ = bottom;
    region_diameter_ = diameter;
    // 窗口区域变化后模糊必须按新圆角重挂，否则模糊范围会与可见形状错位。
    if (glass_blur_) {
        ApplyRegionBlur();
    }
}

bool CompositedWindow::SetBackdropBlur(bool enabled) {
    if (hwnd_ == nullptr) {
        return false;
    }
    if (!enabled) {
        glass_blur_ = false;
        DisableRegionBlur();
        return true;
    }
    if (blur_applied_) {
        return true;
    }
    if (!SystemTransparencyEnabled()) {
        // 系统透明效果关闭时 DWM 不会提供模糊，直接让调用方走哑光材质。
        glass_blur_ = false;
        return false;
    }
    glass_blur_ = true;
    if (!region_applied_) {
        // 首次区域尚未提交：交给 RefreshGlassRegion 在区域建立后挂载。
        return true;
    }
    if (ApplyRegionBlur()) {
        return true;
    }
    glass_blur_ = false;
    return false;
}

bool CompositedWindow::ApplyRegionBlur() {
    if (hwnd_ == nullptr || !region_applied_ || !SystemTransparencyEnabled()) {
        return false;
    }
    // DWM 只借用调用期间的区域句柄，返回后由本端释放；窗口区域仍由系统持有。
    HRGN region = CreateRoundRectRgn(region_left_,
                                     region_top_,
                                     region_right_ + 1,
                                     region_bottom_ + 1,
                                     region_diameter_,
                                     region_diameter_);
    if (region == nullptr) {
        return false;
    }
    DWM_BLURBEHIND blur{};
    blur.dwFlags = DWM_BB_ENABLE | DWM_BB_BLURREGION;
    blur.fEnable = TRUE;
    blur.hRgnBlur = region;
    const HRESULT hr = DwmEnableBlurBehindWindow(hwnd_, &blur);
    DeleteObject(region);
    if (FAILED(hr)) {
        blur_applied_ = false;
        if (!blur_warned_) {
            blur_warned_ = true;
            Log::Warn("圆角区域模糊不可用，磨砂将使用哑光材质");
        }
        return false;
    }
    blur_applied_ = true;
    return true;
}

void CompositedWindow::DisableRegionBlur() {
    if (!blur_applied_ || hwnd_ == nullptr) {
        blur_applied_ = false;
        return;
    }
    DWM_BLURBEHIND blur{};
    blur.dwFlags = DWM_BB_ENABLE;
    blur.fEnable = FALSE;
    DwmEnableBlurBehindWindow(hwnd_, &blur);
    blur_applied_ = false;
}

void CompositedWindow::SetThemeTokens(const ThemeTokens& tokens, bool animate) {
    const double now = AnimationClockSeconds();
    // 不可见窗口没有帧循环，直接落到目标令牌；否则会在显示时闪出旧材质。
    const bool visible = hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE;
    theme_transition_.Start(tokens, now, animate && visible && AnimationsEnabled());
    ApplyThemeSample(now);
    if (theme_transition_.active(now)) {
        StartFrames();
    }
}

void CompositedWindow::ApplyThemeSample(double now) {
    ThemeTokens sample = theme_transition_.Sample(now);
    if (hwnd_ != nullptr) {
        if (sample.surface.blur) {
            // 系统透明效果关闭或 DWM 拒绝时，同一令牌立即退到哑光材质。
            if (!SetBackdropBlur(true)) {
                sample = MatteFallback(sample);
            }
        } else {
            SetBackdropBlur(false);
        }
    } else if (sample.surface.blur) {
        // 窗口尚未创建：保留模糊意图，创建后由首次区域提交挂载。
        sample.surface.blur = true;
    }
    if (!theme_notified_ || !SameTokens(sample, theme_tokens_)) {
        theme_tokens_ = sample;
        theme_notified_ = true;
        OnThemeApplied(theme_tokens_);
        if (hwnd_ != nullptr && IsWindowVisible(hwnd_) != FALSE) {
            Refresh();
        }
    }
}

bool CompositedWindow::StepThemeTransition(double now) {
    ApplyThemeSample(now);
    return theme_transition_.active(now);
}

void CompositedWindow::Refresh() {
    // 停帧期间到达的语言切换只登记待办：恢复后的首次刷新统一重测重排
    if (language_change_pending_) {
        language_change_pending_ = false;
        OnLanguageChanged();
    }
    // 帧循环运行期间只登记脏标记，由本帧末尾统一渲染一次：
    // 宽度动画逐帧 SetBounds 触发的 WM_SIZE 重绘与多次状态刷新不会重复整面绘制。
    // 帧循环未运行时仍立即渲染，保证交互反馈零延迟。
    if (frames_running_) {
        frame_driver_.RequestDraw(DrawDirty::Content);
        return;
    }
    DrawNow(DrawDirty::Content);
}

bool CompositedWindow::EnsureTarget() {
    if (UsesCompositorSurface() && !compositor_failed_) {
        if (EnsureCompositorSurface()) {
            return true;
        }
    }
    if (target_ && visual_ && device_generation_ == graphics_.generation()) {
        return true;
    }
    if (target_ || visual_) {
        ReleaseDeviceResources();
    }
    if (graphics_.dcomp() == nullptr) {
        // 设备尚未重建：走统一的设备恢复入口，由其退避重试而非静默失败
        NotifyDeviceLost(graphics_, this);
        return false;
    }
    HRESULT hr = graphics_.dcomp()->CreateTargetForHwnd(hwnd_, TRUE, &target_);
    if (FAILED(hr)) {
        if (IsDeviceLostResult(hr)) {
            NotifyDeviceLost(graphics_, this);
            return false;
        }
        Log::Error("CreateTargetForHwnd 失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    hr = graphics_.dcomp()->CreateVisual(&visual_);
    if (FAILED(hr)) {
        Log::Error("CreateVisual 失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    hr = target_->SetRoot(visual_.Get());
    if (FAILED(hr)) {
        Log::Error("SetRoot 失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    hr = graphics_.dcomp()->Commit();
    if (FAILED(hr)) {
        if (IsDeviceLostResult(hr)) {
            NotifyDeviceLost(graphics_, this);
            return false;
        }
        Log::Error("Composition Commit 失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    device_generation_ = graphics_.generation();
    return true;
}

bool CompositedWindow::EnsureCompositorSurface() {
    // 诊断开关：GW_COMPOSITOR_OFF=1 强制走 IDComposition 路径，
    // 用于回退路径（A6）与两套后端视觉 A/B 对照的实机验证。
    // 环境变量在进程内只读取一次：能力判定不应随每次设备重建重复查询环境。
    static const bool disabled_by_env =
        GetEnvironmentVariableW(L"GW_COMPOSITOR_OFF", nullptr, 0) != 0;
    if (disabled_by_env) {
        compositor_failed_ = true;
        Log::Info("合成器路径已被诊断开关禁用: " + WideToUtf8(class_name_));
        return false;
    }
    const bool existing_valid = compositor_surface_ && compositor_surface_->valid() &&
                                surface_generation_ == graphics_.generation();
    switch (DecideCompositorProbe(existing_valid, graphics_.d2d_device() != nullptr)) {
        case CompositorProbeDecision::ReuseExisting:
            return true;
        case CompositorProbeDecision::DeferForDevice:
            // 图形设备尚未就绪（设备丢失或重建退避窗口）：属于暂时不可用，
            // 不标记能力失败，交由设备恢复流程在重建后继续尝试合成器后端
            if (compositor_surface_) {
                compositor_surface_.reset();
                surface_width_ = 0;
                surface_height_ = 0;
                surface_generation_ = 0;
            }
            return false;
        case CompositorProbeDecision::CreateSurface:
            break;
    }
    compositor_surface_.reset();
    surface_width_ = 0;
    surface_height_ = 0;
    surface_generation_ = 0;
    auto next = std::make_unique<CompositorSurface>();
    const bool topmost = (GetWindowLongPtrW(hwnd_, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    if (!next->Create(graphics_, hwnd_, topmost)) {
        // 能力探测失败只发生一次：释放半成品并让该窗口整体回退 IDComposition，
        // 不做逐帧重试，也不在回退后再次探测。
        compositor_failed_ = true;
        Log::Warn("合成器表面不可用，窗口回退 IDComposition: " + WideToUtf8(class_name_));
        return false;
    }
    compositor_surface_ = std::move(next);
    surface_generation_ = graphics_.generation();
    // 合成器路径同样记录设备代际：EnsureTarget 复用判定与失败代际匹配都依赖它
    device_generation_ = graphics_.generation();
    return true;
}

HRESULT CompositedWindow::BeginSurfaceDraw(Microsoft::WRL::ComPtr<ID2D1DeviceContext>* context,
                                          POINT* offset) {
    if (compositor_surface_) {
        ID2D1DeviceContext* drawing = nullptr;
        const HRESULT result = compositor_surface_->BeginDraw(&drawing, offset);
        context->Attach(drawing);
        return result;
    }
    if (!surface_) {
        return E_UNEXPECTED;
    }
    return surface_->BeginDraw(nullptr,
                               __uuidof(ID2D1DeviceContext),
                               reinterpret_cast<void**>(context->GetAddressOf()),
                               offset);
}

HRESULT CompositedWindow::EndSurfaceDraw() {
    if (compositor_surface_) {
        return compositor_surface_->EndDraw();
    }
    return surface_ ? surface_->EndDraw() : E_UNEXPECTED;
}

bool CompositedWindow::EnsureSurface(int required_width, int required_height) {
    if (required_width <= 0 || required_height <= 0) {
        return false;
    }
    int budget_width = required_width;
    int budget_height = required_height;
    DesiredSurfaceCapacity(required_width, required_height, &budget_width, &budget_height);
    const SurfaceBroker broker;
    const uint64_t generation = graphics_.generation();
    const SurfaceBroker::Decision decision = broker.Resolve(
        required_width, required_height, budget_width, budget_height, surface_width_,
        surface_height_, surface_generation_, generation);
    if (decision.kind == SurfaceBroker::Kind::Reject) {
        return false;
    }
    if (compositor_surface_) {
        if (decision.kind == SurfaceBroker::Kind::Reuse) {
            return true;
        }
        if (!compositor_surface_->EnsureSurface(decision.width, decision.height)) {
            HandleDrawFailure(E_FAIL, DrawFailureDomain::Surface, "CompositorSurface");
            return false;
        }
        surface_width_ = compositor_surface_->surface_width();
        surface_height_ = compositor_surface_->surface_height();
        surface_generation_ = generation;
        return true;
    }
    // 表面按容量复用：动画目标窗口一次分配到包络尺寸，逐帧形变不再重建合成表面
    if (decision.kind == SurfaceBroker::Kind::Reuse) {
        return true;
    }
    Microsoft::WRL::ComPtr<IDCompositionSurface> next_surface;
    HRESULT hr = graphics_.dcomp()->CreateSurface(static_cast<UINT>(decision.width),
                                                  static_cast<UINT>(decision.height),
                                                  DXGI_FORMAT_B8G8R8A8_UNORM,
                                                  DXGI_ALPHA_MODE_PREMULTIPLIED,
                                                  &next_surface);
    if (FAILED(hr)) {
        if (IsDeviceLostResult(hr)) {
            NotifyDeviceLost(graphics_, this);
            return false;
        }
        HandleDrawFailure(hr, DrawFailureDomain::Surface, "CreateSurface");
        return false;
    }
    // 新表面不在这里提交：绘制前 Commit 会把尚未绘制的空白表面先发布给合成器。
    // 由 Render 在同一帧完成绘制后唯一一次 Commit 上屏。
    hr = visual_->SetContent(next_surface.Get());
    if (FAILED(hr)) {
        HandleDrawFailure(hr, DrawFailureDomain::Surface, "SetContent");
        return false;
    }
    surface_ = next_surface;
    surface_width_ = decision.width;
    surface_height_ = decision.height;
    surface_generation_ = generation;
    return true;
}

void CompositedWindow::ComputeRenderExtent(int* width, int* height) const {
    if (bounds_pending_ && presence_controller_.state() == PresenceState::Shown) {
        *width = pending_rect_.right - pending_rect_.left;
        *height = pending_rect_.bottom - pending_rect_.top;
        return;
    }
    RECT client{};
    GetClientRect(hwnd_, &client);
    *width = client.right - client.left;
    *height = client.bottom - client.top;
}

void CompositedWindow::ApplyPendingBounds() {
    if (!bounds_pending_) {
        return;
    }
    bounds_pending_ = false;
    if (hwnd_ == nullptr) {
        return;
    }
    const int x = pending_rect_.left;
    const int y = pending_rect_.top;
    const int width = pending_rect_.right - pending_rect_.left;
    const int height = pending_rect_.bottom - pending_rect_.top;
    applying_bounds_ = true;
    SetWindowPos(hwnd_, nullptr, x, y, width, height, SWP_NOACTIVATE | SWP_NOZORDER);
    applying_bounds_ = false;
    RefreshGlassRegion();
}

void CompositedWindow::Render() {
    if (hwnd_ == nullptr) {
        return;
    }
    // 隐藏窗口没有可见输出：任何尺寸、DPI、显示或设备路径都不得触发整面绘制。
    // 唯一例外是缩放呈现的首帧：窗口尚未显示时先完成起始形态绘制，避免满尺寸闪现。
    const bool entering_reveal = presence_controller_.state() == PresenceState::Entering &&
                                 presence_controller_.motion() == MotionKind::Reveal;
    if (IsWindowVisible(hwnd_) == FALSE && !entering_reveal && !hidden_draw_allowed_) {
        return;
    }
    if (DefersRender()) {
        // 模态手势期间禁止重入同步绘制：保留脏标记，手势结束后由 Refresh 统一补绘
        frame_driver_.RequestDraw(DrawDirty::Content);
        return;
    }
    // 本帧开始绘制即兑现此前登记的脏标记；绘制过程中再产生的刷新请求继续保留到下一帧
    if (!backend_->EnsureTarget(hwnd_)) {
        return;
    }
    int width = 0;
    int height = 0;
    ComputeRenderExtent(&width, &height);
    // 呈现期间按窗口完整尺寸预留表面容量，窗口逐帧变化时无需重建表面
    int capacity_width = width;
    int capacity_height = height;
    if (presence_controller_.reveal_animating()) {
        capacity_width = final_rect_.right - final_rect_.left;
        capacity_height = final_rect_.bottom - final_rect_.top;
    }
    if (!backend_->EnsureSurface(capacity_width, capacity_height)) {
        return;
    }

    POINT offset{};
    Microsoft::WRL::ComPtr<ID2D1DeviceContext> context;
    ID2D1DeviceContext* drawing = nullptr;
    HRESULT hr = backend_->BeginDraw(&drawing, &offset);
    context.Attach(drawing);
    if (FAILED(hr) || !context) {
        if (IsDeviceLostResult(hr)) {
            NotifyDeviceLost(graphics_, this);
            return;
        }
        HandleDrawFailure(hr, DrawFailureDomain::Surface, "BeginDraw");
        return;
    }

    // 缩放呈现期间内容始终按真实 DPI 与完整尺寸绘制，由合成视觉统一缩放：
    // 逐帧改变绘制 DPI 会让文字与图标在每个量化档位上重新栅格化，表现为抖动。
    const bool scaling_content = presence_controller_.reveal_animating() &&
                                 presence_controller_.reveal_scale_content();
    const float dpi_value = static_cast<float>(dpi_ > 0 ? dpi_ : 96);
    context->SetDpi(dpi_value, dpi_value);
    // IDCompositionSurface 对较小的表面会返回图集内的像素偏移 updateOffset，
    // 必须按当前 DPI 折算成 DIP 后平移，否则高 DPI 下每帧内容都会偏离图块并被裁切。
    context->SetTransform(D2D1::Matrix3x2F::Translation(SurfaceOffsetToDip(offset.x, dpi_),
                                                         SurfaceOffsetToDip(offset.y, dpi_)));
    context->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
    context->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    context->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

    const float width_dip =
        static_cast<float>(scaling_content ? final_rect_.right - final_rect_.left : width) *
        96.0f / dpi_value;
    const float height_dip =
        static_cast<float>(scaling_content ? final_rect_.bottom - final_rect_.top : height) *
        96.0f / dpi_value;

    if (!painter_) {
        painter_ = std::make_unique<Painter>(graphics_);
    }
    if (!painter_->BeginFrame(context.Get(), graphics_.generation())) {
        backend_->EndDraw();
        return;
    }

    bool faded = false;
    if (render_alpha_ < 0.999f) {
        // 渐变层按窗口完整尺寸一次性分配，呈现全程只复用不重建
        const int full_width = final_rect_.right - final_rect_.left;
        const int full_height = final_rect_.bottom - final_rect_.top;
        const float full_dpi = static_cast<float>(dpi_ > 0 ? dpi_ : 96);
        const float full_width_dip = static_cast<float>(full_width) * 96.0f / full_dpi;
        const float full_height_dip = static_cast<float>(full_height) * 96.0f / full_dpi;
        if (ID2D1Layer* layer = painter_->EnsureFadeLayer(full_width_dip, full_height_dip)) {
            D2D1_LAYER_PARAMETERS1 parameters{};
            parameters.contentBounds = D2D1::RectF(0.0f, 0.0f, width_dip, height_dip);
            parameters.opacity = render_alpha_;
            context->PushLayer(&parameters, layer);
            faded = true;
        } else {
            // 淡入层创建失败时跳过本帧：以全不透明内容闪现会破坏呈现效果
            backend_->EndDraw();
            painter_->EndFrame();
            return;
        }
    }

    Draw(*painter_, width_dip, height_dip);
    if (faded) {
        context->PopLayer();
    }

    hr = backend_->EndDraw();
    if (FAILED(hr)) {
        // 先解绑绘制器并释放本帧上下文，再进入设备恢复（释放 surface 的顺序要求）
        painter_->EndFrame();
        context.Reset();
        if (IsDeviceLostResult(hr)) {
            NotifyDeviceLost(graphics_, this);
            return;
        }
        HandleDrawFailure(hr, DrawFailureDomain::Surface, "EndDraw");
        return;
    }
    // 基面绘制已提交：先释放本帧上下文，子层可在独立表面上开始绘制
    painter_->EndFrame();
    context.Reset();
    // 新尺寸内容已经绘制完成，此时再写入推迟的窗口矩形与圆角区域，
    // 窗口扩张不会短暂显示上一帧较小或空白的内容。
    if (bounds_pending_) {
        ApplyPendingBounds();
    }
    // 合成视觉承担呈现缩放：内容按完整分辨率绘制后整体缩放。
    // 缩放比例与窗口几何取自同一连续进度，两者仅差像素取整误差，
    // 内容边缘不会在放大过程中相对窗口边界来回错位。
    if (backend_->SupportsCompositionLayers()) {
        const HRESULT layer_hr = DrawCompositorLayers(*painter_);
        if (FAILED(layer_hr)) {
            if (IsDeviceLostResult(layer_hr)) {
                NotifyDeviceLost(graphics_, this);
                return;
            }
            // 条带/子层失败不计入表面失败：走层自身的退避，不触发整设备重建
            HandleDrawFailure(layer_hr, DrawFailureDomain::Content, "CompositorLayers");
            return;
        }
    }
    const float content_scale =
        scaling_content ? presence_controller_.reveal_progress() : 1.0f;
    hr = backend_->Present(content_scale, dpi_);
    if (FAILED(hr)) {
        if (IsDeviceLostResult(hr)) {
            NotifyDeviceLost(graphics_, this);
            return;
        }
        HandleDrawFailure(hr, DrawFailureDomain::Target, "Present");
        return;
    }
    failure_tracker_.Succeeded();
}

void CompositedWindow::HandleDrawFailure(HRESULT hr, DrawFailureDomain domain, const char* stage) {
    static const char* const kDomainNames[] = {"surface", "target", "device", "content"};
    const int index = static_cast<int>(domain);
    Log::Warn(std::string("合成绘制失败 stage=") + (stage != nullptr ? stage : "?") +
              " domain=" + (index >= 0 && index < 4 ? kDomainNames[index] : "?") +
              " hr=" + WideToUtf8(FormatHResult(hr)));
    // 旧设备代际的失败只忽略本次；当前代际内按域执行最小重建
    const bool generation_match = device_generation_ == graphics_.generation();
    ApplyDrawFailure(failure_tracker_, *backend_, domain, generation_match);
}

void CompositedWindow::ReleaseSurfaceResources() {
    compositor_surface_.reset();
    surface_.Reset();
    surface_width_ = 0;
    surface_height_ = 0;
    surface_generation_ = 0;
}

void CompositedWindow::FallbackBackend() {
    if (UsesCompositorSurface()) {
        // 合成器路径整体回退一次：关闭能力探测，后续绘制走 IDComposition
        compositor_failed_ = true;
        ReleaseSurfaceResources();
        Log::Warn("绘制失败域升级：整窗回退 IDComposition " + WideToUtf8(class_name_));
        ScheduleDeviceRetry(1);
        return;
    }
    // IDComposition 路径没有更低层级可退：按设备失败重建并退避
    ReleaseDeviceResources();
    ScheduleDeviceRetry(500);
}

LRESULT CALLBACK CompositedWindow::WndProc(HWND hwnd,
                                           UINT message,
                                           WPARAM wparam,
                                           LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        auto* created = reinterpret_cast<CompositedWindow*>(create->lpCreateParams);
        if (created != nullptr) {
            created->hwnd_ = hwnd;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(create->lpCreateParams));
    }
    auto* self = reinterpret_cast<CompositedWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self == nullptr) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    return self->HandleMessage(message, wparam, lparam);
}

LRESULT CompositedWindow::HandleMessage(UINT message, WPARAM wparam, LPARAM lparam) {
    switch (message) {
        case msg::kLanguageChanged:
            // 语言切换广播：停帧（模态）期间只登记待办，不在模态循环内触碰绘制
            if (DefersRender()) {
                language_change_pending_ = true;
                return 0;
            }
            OnLanguageChanged();
            return 0;
        case msg::kFrameTick:
            // 界面线程停顿后积压的节拍合并为一次推进
            {
                MSG stale{};
                while (PeekMessageW(&stale, hwnd_, msg::kFrameTick, msg::kFrameTick, PM_REMOVE)) {
                }
            }
            if (frames_running_) {
                AdvanceFrame();
            }
            return 0;
        case WM_NCHITTEST: {
            // 退场期间的点击不再属于该浮层，直接穿透到下方窗口
            if (presence_controller_.leaving()) {
                return HTTRANSPARENT;
            }
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ScreenToClient(hwnd_, &point);
            return HitTest(point) ? HTCLIENT : HTTRANSPARENT;
        }
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_SETCURSOR:
            if (LOWORD(lparam) == HTCLIENT) {
                POINT point{};
                GetCursorPos(&point);
                ScreenToClient(hwnd_, &point);
                LPCWSTR cursor = IDC_ARROW;
                if (!OverrideCursor(point, cursor)) {
                    if (HitTest(point)) {
                        if (IsBlocked(point)) {
                            cursor = IDC_NO;
                        } else if (IsInteractive(point)) {
                            cursor = IDC_HAND;
                        }
                    }
                }
                SetCursor(LoadCursorW(nullptr, cursor));
                return TRUE;
            }
            break;
        case WM_LBUTTONDOWN: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            OnLeftButtonDown(point);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            OnLeftButtonDoubleClick(point);
            return 0;
        }
        case WM_LBUTTONUP: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (OnLeftButtonUp(point)) {
                return 0;
            }
            if (HitTest(point)) {
                OnClick(point);
            }
            return 0;
        }
        case WM_MOUSEMOVE: {
            if (!tracking_mouse_) {
                TRACKMOUSEEVENT track{};
                track.cbSize = sizeof(track);
                track.dwFlags = TME_LEAVE;
                track.hwndTrack = hwnd_;
                if (TrackMouseEvent(&track)) {
                    tracking_mouse_ = true;
                }
            }
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            OnMouseMove(point);
            return 0;
        }
        case WM_MOUSELEAVE:
            tracking_mouse_ = false;
            OnMouseLeave();
            return 0;
        case WM_MOUSEWHEEL: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            ScreenToClient(hwnd_, &point);
            OnMouseWheel(point, GET_WHEEL_DELTA_WPARAM(wparam));
            return 0;
        }
        case WM_CAPTURECHANGED:
            OnCaptureChanged();
            return 0;
        case WM_RBUTTONDOWN: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            OnRightButtonDown(point);
            return 0;
        }
        case WM_RBUTTONUP: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (OnRightButtonUp(point)) {
                return 0;
            }
            if (HitTest(point)) {
                OnRightClick(point);
            }
            return 0;
        }
        case WM_MBUTTONUP: {
            POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
            if (HitTest(point)) {
                OnMiddleClick(point);
            }
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT:
            ValidateRect(hwnd_, nullptr);
            return 0;
        case WM_SIZE:
            RefreshGlassRegion();
            // 帧循环内尺寸变化只登记脏标记，随本帧统一重绘，避免每帧两次整面绘制；
            // 提交帧自身写入推迟窗口矩形时不得再制造下一帧脏标记。
            if (frames_running_) {
                if (!applying_bounds_) {
                    frame_driver_.RequestDraw(DrawDirty::Geometry);
                }
            } else if (!reveal_stepping_ && !applying_bounds_) {
                DrawNow(DrawDirty::Geometry);
            }
            return 0;
        case WM_DPICHANGED:
            dpi_ = HIWORD(wparam);
            if (dpi_ == 0) {
                dpi_ = GetSystemDpi();
            }
            // 呈现期间有效 DPI 由呈现帧按缩放进度换算，此处不得直接改写，
            // 否则窗口区域与命中测试会按满 DPI 计算，与缩小的窗口矩形错位
            if (!presence_controller_.reveal_animating()) {
                effective_dpi_ = dpi_;
            }
            RefreshGlassRegion();
            OnDpiChanged(dpi_);
            DrawNow(DrawDirty::Geometry | DrawDirty::Theme);
            return 0;
        case WM_DISPLAYCHANGE:
            OnDisplayChange();
            DrawNow(DrawDirty::Geometry);
            return 0;
        case WM_TIMER:
            if (static_cast<UINT>(wparam) == window_timers::kFrame) {
                AdvanceFrame();
                return 0;
            }
            if (static_cast<UINT>(wparam) == window_timers::kDeviceRetry) {
                KillTimer(hwnd_, window_timers::kDeviceRetry);
                DrawNow(DrawDirty::Content);
                return 0;
            }
            OnTimer(static_cast<UINT>(wparam));
            return 0;
        case WM_SETTINGCHANGE:
            // 系统透明效果开关会改变模糊可用性：已挂载的磨砂必须重新复核。
            OnSettingChange();
            if (glass_blur_) {
                blur_applied_ = false;
                ApplyRegionBlur();
            }
            return 0;
        case WM_DWMCOMPOSITIONCHANGED:
            // DWM 重建后区域模糊会失效，重新挂载并把失败交回材质层。
            blur_applied_ = false;
            if (glass_blur_) {
                ApplyRegionBlur();
            }
            DrawNow(DrawDirty::Theme);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            break;
        default:
            break;
    }

    LRESULT result = 0;
    if (OnMessage(message, wparam, lparam, result)) {
        return result;
    }
    return DefWindowProcW(hwnd_, message, wparam, lparam);
}

}  // namespace gw
