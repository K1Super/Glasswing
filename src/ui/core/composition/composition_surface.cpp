#include "ui/core/composition/composition_surface.h"

#include "base/log.h"
#include "base/win_util.h"
#include "ui/core/composition/composition_strip_math.h"
#include "ui/core/render/graphics.h"

// 桌面合成目标的 ABI 接口定义（interop 头只做前向声明）
#include <windows.ui.composition.desktop.h>
#include <windows.ui.composition.interop.h>

#include <dispatcherqueue.h>

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <winrt/Windows.UI.Composition.h>

#include <string>

namespace gw {
namespace {

namespace abi = ABI::Windows::UI::Composition;
namespace abi_desktop = ABI::Windows::UI::Composition::Desktop;
namespace composition = winrt::Windows::UI::Composition;
namespace composition_desktop = winrt::Windows::UI::Composition::Desktop;

std::string HresultText(HRESULT result) {
    return WideToUtf8(FormatHResult(result));
}

// Compositor 激活要求调用线程存在 DispatcherQueue，缺失时激活返回 E_ACCESSDENIED。
// 队列绑定线程生命周期，只在界面线程首次需要合成能力时创建一次并保留到进程结束。
bool EnsureDispatcherQueue() {
    static bool ready = false;
    if (ready) {
        return true;
    }
    DispatcherQueueOptions options{};
    options.dwSize = sizeof(options);
    options.threadType = DQTYPE_THREAD_CURRENT;
    options.apartmentType = DQTAT_COM_STA;
    PDISPATCHERQUEUECONTROLLER controller = nullptr;
    const HRESULT result = CreateDispatcherQueueController(options, &controller);
    if (FAILED(result) || controller == nullptr) {
        Log::Warn("界面线程 DispatcherQueue 创建失败: " + HresultText(result));
        return false;
    }
    // 控制器常驻：提前释放会让已创建的合成对象失去事件派发
    ready = true;
    return true;
}

}  // namespace

struct CompositorSurface::Impl {
    composition::Compositor compositor{nullptr};
    composition_desktop::DesktopWindowTarget target{nullptr};
    composition::ContainerVisual root{nullptr};
    composition::SpriteVisual base{nullptr};
    composition::CompositionGraphicsDevice graphics_device{nullptr};
    composition::CompositionDrawingSurface surface{nullptr};
    winrt::com_ptr<abi::ICompositionDrawingSurfaceInterop> surface_interop;
    // 条带轮播层：与基面共用同一合成器会话与根容器
    std::unique_ptr<CompositorStrip> strip;
    // 条带失败后的退避重建：诊断开关禁用时永久跳过
    bool strip_disabled{false};
    StripRetryState strip_retry{};
    int surface_width{0};
    int surface_height{0};
    // 视觉尺寸与缩放缓存：只在真正变化时写入合成属性，避免逐帧无谓提交
    float layout_width{0.0f};
    float layout_height{0.0f};
    float dpi_scale{1.0f};
    float content_scale{1.0f};
    float applied_scale{0.0f};
    bool drawing{false};
};

CompositorSurface::CompositorSurface() = default;

CompositorSurface::~CompositorSurface() {
    Reset();
}

void CompositorSurface::Reset() {
    if (!impl_) {
        return;
    }
    try {
        impl_->surface_interop = nullptr;
        impl_->surface = nullptr;
        impl_->strip.reset();
        impl_->graphics_device = nullptr;
        // 先摘除根视觉再释放目标：窗口可能即将销毁，不能让目标持有视觉树
        impl_->base = nullptr;
        impl_->root = nullptr;
        impl_->target = nullptr;
        impl_->compositor = nullptr;
    } catch (...) {
    }
    impl_.reset();
}

bool CompositorSurface::valid() const {
    return impl_ != nullptr;
}

bool CompositorSurface::Create(Graphics& graphics, HWND hwnd, bool topmost) {
    Reset();
    if (hwnd == nullptr || graphics.d2d_device() == nullptr) {
        return false;
    }
    try {
        // 界面线程已由 OLE 初始化为 STA：同模式重复初始化返回 S_FALSE，WinRT 视为成功。
        // 线程被初始化为 MTA 时这里会抛出，按能力不可用整体回退。
        winrt::init_apartment(winrt::apartment_type::single_threaded);
    } catch (winrt::hresult_error const& error) {
        Log::Warn("合成器线程初始化失败: " + HresultText(error.code()));
        return false;
    }
    if (!EnsureDispatcherQueue()) {
        return false;
    }

    auto impl = std::make_unique<Impl>();
    const char* step = "Compositor";
    try {
        impl->compositor = composition::Compositor();
        step = "ICompositorDesktopInterop";
        auto desktop_interop = impl->compositor.as<abi_desktop::ICompositorDesktopInterop>();
        winrt::com_ptr<abi_desktop::IDesktopWindowTarget> target;
        step = "CreateDesktopWindowTarget";
        winrt::check_hresult(desktop_interop->CreateDesktopWindowTarget(
            hwnd, topmost ? TRUE : FALSE, target.put()));
        impl->target = composition_desktop::DesktopWindowTarget{
            target.detach(), winrt::take_ownership_from_abi};

        step = "ICompositorInterop";
        auto compositor_interop = impl->compositor.as<abi::ICompositorInterop>();
        winrt::com_ptr<abi::ICompositionGraphicsDevice> graphics_device;
        step = "CreateGraphicsDevice";
        winrt::check_hresult(compositor_interop->CreateGraphicsDevice(
            graphics.d2d_device(), graphics_device.put()));
        impl->graphics_device = composition::CompositionGraphicsDevice{
            graphics_device.detach(), winrt::take_ownership_from_abi};

        step = "CreateContainerVisual";
        impl->root = impl->compositor.CreateContainerVisual();
        step = "CreateSpriteVisual";
        impl->base = impl->compositor.CreateSpriteVisual();
        impl->base.Offset({0.0f, 0.0f, 0.0f});
        step = "InsertAtTop";
        impl->root.Children().InsertAtTop(impl->base);
        step = "SetRoot";
        impl->target.Root(impl->root);
        step = "AttachStrip";
        // 诊断开关由合成表面单点判定：禁用时不创建条带层，标题静态呈现且不参与退避重建。
        // 环境变量只读取一次，避免每个表面创建都查询进程环境。
        static const bool strip_disabled_by_env =
            GetEnvironmentVariableW(L"GW_STRIP_OFF", nullptr, 0) != 0;
        impl->strip_disabled = strip_disabled_by_env;
        if (impl->strip_disabled) {
            Log::Info("条带轮播已被诊断开关禁用，标题静态呈现");
        } else {
            // 条带层失败不影响基面：strip_load() 返回 Failed，标题改为静态省略号，
            // 后续由 AdvanceStripRetry 按退避重建
            impl->strip = std::make_unique<CompositorStrip>();
            impl->strip->Attach(impl->compositor, impl->graphics_device, impl->root);
        }
    } catch (winrt::hresult_error const& error) {
        // 局部实现对象在此释放：窗口不会残留半成品合成目标，回退路径可以直接接管
        Log::Warn(std::string("合成器表面创建失败 step=") + step + " hr=" +
                  HresultText(error.code()));
        return false;
    } catch (...) {
        Log::Warn(std::string("合成器表面创建失败 step=") + step + " 未知异常");
        return false;
    }
    impl_ = std::move(impl);
    return true;
}

bool CompositorSurface::EnsureSurface(int width_px, int height_px) {
    if (!impl_ || width_px <= 0 || height_px <= 0) {
        return false;
    }
    if (impl_->surface && impl_->surface_width >= width_px &&
        impl_->surface_height >= height_px) {
        return true;
    }
    try {
        // 该接口的尺寸以 Windows.Foundation.Size 传递，单位仍是像素
        const winrt::Windows::Foundation::Size extent{
            static_cast<float>(width_px), static_cast<float>(height_px)};
        auto surface = impl_->graphics_device.CreateDrawingSurface(
            extent,
            winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
            winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
        auto surface_interop = surface.as<abi::ICompositionDrawingSurfaceInterop>();
        auto brush = impl_->compositor.CreateSurfaceBrush(surface);
        brush.Stretch(composition::CompositionStretch::Fill);
        impl_->base.Brush(brush);
        impl_->surface = surface;
        impl_->surface_interop = surface_interop;
        impl_->surface_width = width_px;
        impl_->surface_height = height_px;
        // 新表面的像素容量变了：视觉尺寸必须跟随，否则内容会被拉伸
        impl_->layout_width = 0.0f;
        impl_->layout_height = 0.0f;
        return true;
    } catch (winrt::hresult_error const& error) {
        Log::Warn("合成器绘制表面创建失败: " + HresultText(error.code()));
        return false;
    } catch (...) {
        return false;
    }
}

int CompositorSurface::surface_width() const {
    return impl_ ? impl_->surface_width : 0;
}

int CompositorSurface::surface_height() const {
    return impl_ ? impl_->surface_height : 0;
}

HRESULT CompositorSurface::BeginDraw(ID2D1DeviceContext** context, POINT* update_offset) {
    if (!impl_ || !impl_->surface_interop || context == nullptr || update_offset == nullptr) {
        return E_UNEXPECTED;
    }
    *context = nullptr;
    update_offset->x = 0;
    update_offset->y = 0;
    try {
        ID2D1DeviceContext* drawing = nullptr;
        const HRESULT result = impl_->surface_interop->BeginDraw(
            nullptr,
            __uuidof(ID2D1DeviceContext),
            reinterpret_cast<void**>(&drawing),
            update_offset);
        if (FAILED(result)) {
            return result;
        }
        impl_->drawing = true;
        *context = drawing;
        return S_OK;
    } catch (winrt::hresult_error const& error) {
        return error.code();
    } catch (...) {
        return E_FAIL;
    }
}

HRESULT CompositorSurface::EndDraw() {
    if (!impl_ || !impl_->surface_interop || !impl_->drawing) {
        return S_OK;
    }
    impl_->drawing = false;
    try {
        return impl_->surface_interop->EndDraw();
    } catch (winrt::hresult_error const& error) {
        return error.code();
    } catch (...) {
        return E_FAIL;
    }
}

void CompositorSurface::SyncLayout(unsigned dpi) {
    if (!impl_ || !impl_->base || impl_->surface_width <= 0 || impl_->surface_height <= 0) {
        return;
    }
    const float dpi_value = dpi > 0 ? static_cast<float>(dpi) : 96.0f;
    // Composition 的视觉单位按 96 DPI 记：表面像素容量除以缩放得到视觉尺寸，
    // 根容器再按缩放放大，两步抵消后表面像素与物理像素一一对应。
    const float width = static_cast<float>(impl_->surface_width) * 96.0f / dpi_value;
    const float height = static_cast<float>(impl_->surface_height) * 96.0f / dpi_value;
    try {
        if (width != impl_->layout_width || height != impl_->layout_height) {
            impl_->base.Size({width, height});
            impl_->layout_width = width;
            impl_->layout_height = height;
        }
        impl_->dpi_scale = dpi_value / 96.0f;
    } catch (...) {
        return;
    }
    ApplyScale();
}

void CompositorSurface::SetContentScale(float scale) {
    if (!impl_) {
        return;
    }
    impl_->content_scale = scale > 0.0f ? scale : 1.0f;
    ApplyScale();
}

void CompositorSurface::ApplyScale() {
    if (!impl_ || !impl_->root) {
        return;
    }
    const float scale = impl_->dpi_scale * impl_->content_scale;
    if (scale == impl_->applied_scale) {
        return;
    }
    try {
        impl_->root.Scale({scale, scale, 1.0f});
        impl_->applied_scale = scale;
    } catch (...) {
    }
}

bool CompositorSurface::EnsureStripSurface(int width_px, int height_px, bool* created) {
    return impl_ && impl_->strip ? impl_->strip->EnsureSurface(width_px, height_px, created)
                                 : false;
}

HRESULT CompositorSurface::BeginStripDraw(ID2D1DeviceContext** context, POINT* offset) {
    return impl_ && impl_->strip ? impl_->strip->BeginDraw(context, offset) : E_UNEXPECTED;
}

HRESULT CompositorSurface::EndStripDraw() {
    return impl_ && impl_->strip ? impl_->strip->EndDraw() : E_UNEXPECTED;
}

int CompositorSurface::strip_surface_width() const {
    return impl_ && impl_->strip ? impl_->strip->surface_width() : 0;
}

int CompositorSurface::strip_surface_height() const {
    return impl_ && impl_->strip ? impl_->strip->surface_height() : 0;
}

CompositorStrip::ApplyResult CompositorSurface::ApplyStrip(const CompositorStrip::Frame& frame) {
    return impl_ && impl_->strip ? impl_->strip->Apply(frame)
                                 : CompositorStrip::ApplyResult::Skipped;
}

void CompositorSurface::HideStrip() {
    if (impl_ && impl_->strip) {
        impl_->strip->Hide();
    }
}

void CompositorSurface::FailStrip() {
    if (impl_ && impl_->strip) {
        impl_->strip->Fail();
    }
}

CompositorStrip::Load CompositorSurface::strip_load() {
    return impl_ && impl_->strip ? impl_->strip->load() : CompositorStrip::Load::Failed;
}

ULONGLONG CompositorSurface::StripRetryWaitMs() const {
    if (!impl_ || impl_->strip_disabled || impl_->strip_retry.due_ms == 0) {
        return 0;
    }
    const ULONGLONG now = GetTickCount64();
    const ULONGLONG due = static_cast<ULONGLONG>(impl_->strip_retry.due_ms);
    return due > now ? due - now : 1;
}

bool CompositorSurface::StripRetryAvailable() const {
    return impl_ && !impl_->strip_disabled && impl_->compositor && impl_->graphics_device &&
           impl_->root;
}

bool CompositorSurface::AdvanceStripRetry(bool allow_rebuild) {
    if (!StripRetryAvailable()) {
        return false;
    }
    const CompositorStrip::Load load = strip_load();
    const ULONGLONG now = GetTickCount64();
    const StripRetryDecision decision =
        StripRetryStep(impl_->strip_retry, load == CompositorStrip::Load::Ready,
                       load == CompositorStrip::Load::Failed, now);
    if (!decision.rebuild || !allow_rebuild) {
        return false;
    }
    StripRetryConsume(impl_->strip_retry, now);
    impl_->strip.reset();
    auto strip = std::make_unique<CompositorStrip>();
    if (!strip->Attach(impl_->compositor, impl_->graphics_device, impl_->root)) {
        return false;
    }
    impl_->strip = std::move(strip);
    Log::Info("条带层已按退避重建，等待遮罩工厂就绪");
    return true;
}

}  // namespace gw
