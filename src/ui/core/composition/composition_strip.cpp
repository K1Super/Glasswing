#include "ui/core/composition/composition_strip.h"

#include "base/log.h"
#include "base/win_util.h"
#include "ui/core/composition/composition_strip_math.h"

// 桌面合成目标的 ABI 接口与效果图互操作定义（C++/WinRT 投影只提供接口类型）
#include <windows.graphics.effects.h>
#include <windows.graphics.effects.interop.h>
#include <windows.ui.composition.interop.h>

#include <wrl.h>
#include <wrl/implements.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Effects.h>
#include <winrt/Windows.Graphics.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>

namespace gw {
namespace {

namespace abi = ABI::Windows::UI::Composition;
namespace composition = winrt::Windows::UI::Composition;
using ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING;
using ABI::Windows::Graphics::Effects::IGraphicsEffect;
using ABI::Windows::Graphics::Effects::IGraphicsEffectD2D1Interop;
using ABI::Windows::Graphics::Effects::IGraphicsEffectSource;
using Microsoft::WRL::ComPtr;
using winrt::Windows::Foundation::Numerics::float2;

// D2D1Composite 的 CLSID：避免依赖 GUID 定义在哪个库中导出
constexpr GUID kCompositeEffectId = {0x48fc9f51, 0xf6ac, 0x48f1,
                                     {0x8b, 0x58, 0x3b, 0x28, 0xac, 0x46, 0xf7, 0x6d}};
// 效果工厂异步编译的等待上限：超时按失败处理，标题静态呈现并等待退避重建
constexpr ULONGLONG kFactoryPendingTimeoutMs = 3000;

std::string HresultText(HRESULT result) {
    return WideToUtf8(FormatHResult(result));
}

winrt::Windows::UI::Color WhiteWithAlpha(uint8_t alpha) {
    winrt::Windows::UI::Color color{};
    color.A = alpha;
    color.R = 255;
    color.G = 255;
    color.B = 255;
    return color;
}

// D2D Composite(DESTINATION_IN) 的自定义 IGraphicsEffect 实现：
// WinRT 投影不提供内置 CompositeEffect 运行时类，由本类给出 D2D effect CLSID、
// 属性与输入源，Composition 据此构建 CompositionEffectBrush。
class CompositeDestinationInEffect final
    : public Microsoft::WRL::RuntimeClass<
          Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::WinRtClassicComMix>,
          IGraphicsEffect,
          IGraphicsEffectSource,
          IGraphicsEffectD2D1Interop> {
    InspectableClass(L"Glasswing.Composition.CompositeDestinationInEffect", BaseTrust)

public:
    HRESULT RuntimeClassInitialize(IGraphicsEffectSource* destination,
                                   IGraphicsEffectSource* mask) {
        if (destination == nullptr || mask == nullptr) {
            return E_INVALIDARG;
        }
        destination_ = destination;
        mask_ = mask;
        return S_OK;
    }

    HRESULT get_Name(HSTRING* name) override {
        if (name == nullptr) {
            return E_POINTER;
        }
        *name = nullptr;
        return S_OK;
    }
    HRESULT put_Name(HSTRING) override { return S_OK; }

    HRESULT GetEffectId(GUID* id) override {
        if (id == nullptr) {
            return E_POINTER;
        }
        *id = kCompositeEffectId;
        return S_OK;
    }

    HRESULT GetNamedPropertyMapping(LPCWSTR name,
                                    UINT* index,
                                    GRAPHICS_EFFECT_PROPERTY_MAPPING* mapping) override {
        if (name == nullptr || index == nullptr || mapping == nullptr) {
            return E_POINTER;
        }
        if (wcscmp(name, L"Mode") == 0) {
            *index = 0;
            *mapping = ABI::Windows::Graphics::Effects::GRAPHICS_EFFECT_PROPERTY_MAPPING_DIRECT;
            return S_OK;
        }
        return E_INVALIDARG;
    }

    HRESULT GetPropertyCount(UINT* count) override {
        if (count == nullptr) {
            return E_POINTER;
        }
        *count = 1;
        return S_OK;
    }

    HRESULT GetProperty(UINT index, ABI::Windows::Foundation::IPropertyValue** value) override {
        if (value == nullptr) {
            return E_POINTER;
        }
        *value = nullptr;
        if (index != 0) {
            return E_INVALIDARG;
        }
        try {
            auto boxed = winrt::Windows::Foundation::PropertyValue::CreateUInt32(
                static_cast<uint32_t>(D2D1_COMPOSITE_MODE_DESTINATION_IN));
            auto property = boxed.try_as<ABI::Windows::Foundation::IPropertyValue>();
            if (!property) {
                return E_FAIL;
            }
            property.copy_to(value);
            return S_OK;
        } catch (...) {
            return E_FAIL;
        }
    }

    HRESULT GetSourceCount(UINT* count) override {
        if (count == nullptr) {
            return E_POINTER;
        }
        *count = 2;
        return S_OK;
    }

    HRESULT GetSource(UINT index, IGraphicsEffectSource** source) override {
        if (source == nullptr) {
            return E_POINTER;
        }
        *source = nullptr;
        if (index == 0) {
            destination_.CopyTo(source);
            return S_OK;
        }
        if (index == 1) {
            mask_.CopyTo(source);
            return S_OK;
        }
        return E_INVALIDARG;
    }

private:
    ComPtr<IGraphicsEffectSource> destination_;
    ComPtr<IGraphicsEffectSource> mask_;
};

// 以条带笔刷为目标、固定 alpha 渐变为遮罩构建 DESTINATION_IN 效果工厂
bool CreateMaskEffectFactory(composition::Compositor const& compositor,
                             composition::CompositionEffectFactory* out) {
    composition::CompositionEffectSourceParameter destination_parameter{L"destination"};
    composition::CompositionEffectSourceParameter mask_parameter{L"mask"};
    ComPtr<IGraphicsEffectSource> destination_source;
    ComPtr<IGraphicsEffectSource> mask_source;
    auto* destination_raw =
        static_cast<abi::ICompositionEffectSourceParameter*>(
            winrt::get_abi(destination_parameter));
    auto* mask_raw =
        static_cast<abi::ICompositionEffectSourceParameter*>(winrt::get_abi(mask_parameter));
    HRESULT hr = destination_raw->QueryInterface(
        __uuidof(IGraphicsEffectSource),
        reinterpret_cast<void**>(destination_source.GetAddressOf()));
    if (FAILED(hr)) {
        return false;
    }
    hr = mask_raw->QueryInterface(__uuidof(IGraphicsEffectSource),
                                  reinterpret_cast<void**>(mask_source.GetAddressOf()));
    if (FAILED(hr)) {
        return false;
    }
    ComPtr<CompositeDestinationInEffect> effect_impl;
    hr = Microsoft::WRL::MakeAndInitialize<CompositeDestinationInEffect>(
        &effect_impl, destination_source.Get(), mask_source.Get());
    if (FAILED(hr)) {
        return false;
    }
    ComPtr<IGraphicsEffect> effect_abi;
    hr = effect_impl.As(&effect_abi);
    if (FAILED(hr)) {
        return false;
    }
    winrt::Windows::Graphics::Effects::IGraphicsEffect effect{
        effect_abi.Detach(), winrt::take_ownership_from_abi};
    *out = compositor.CreateEffectFactory(effect);
    return true;
}

}  // namespace

struct CompositorStrip::Impl {
    composition::Compositor compositor{nullptr};
    composition::CompositionGraphicsDevice graphics_device{nullptr};
    composition::ContainerVisual root{nullptr};

    // 视觉树：视口容器（圆角裁剪）→ 条带视觉（遮罩效果笔刷）→ 条带表面
    composition::ContainerVisual viewport{nullptr};
    composition::SpriteVisual strip{nullptr};
    composition::CompositionGeometricClip clip{nullptr};
    composition::CompositionRoundedRectangleGeometry clip_geometry{nullptr};
    composition::CompositionSurfaceBrush surface_brush{nullptr};
    composition::CompositionLinearGradientBrush mask{nullptr};
    composition::CompositionColorGradientStop mask_stops[4]{nullptr, nullptr, nullptr, nullptr};
    composition::CompositionEffectFactory factory{nullptr};
    composition::CompositionEffectBrush effect{nullptr};

    composition::CompositionDrawingSurface surface{nullptr};
    winrt::com_ptr<abi::ICompositionDrawingSurfaceInterop> surface_interop;
    int surface_width{0};
    int surface_height{0};
    bool drawing{false};

    Load load{Load::Pending};
    ULONGLONG pending_since{0};

    bool visible{false};
    bool animated{false};
    float applied_cycle{0.0f};
    float applied_speed{0.0f};
    // 已提交的几何与遮罩参数：只写变化量，避免每帧重复提交合成属性
    float applied_strip_width{-1.0f};
    float applied_strip_height{-1.0f};
    float applied_left{-1.0f};
    float applied_top{-1.0f};
    float applied_width{-1.0f};
    float applied_height{-1.0f};
    float applied_radius{-1.0f};
    float applied_mask_width{-1.0f};
    float applied_fade{-1.0f};
    float applied_opacity{-1.0f};
};

CompositorStrip::CompositorStrip() = default;

CompositorStrip::~CompositorStrip() {
    Reset();
}

bool CompositorStrip::Attach(composition::Compositor const& compositor,
                             composition::CompositionGraphicsDevice const& graphics_device,
                             composition::ContainerVisual const& root) {
    Reset();
    if (!compositor || !graphics_device || !root) {
        return false;
    }
    auto impl = std::make_unique<Impl>();
    impl->compositor = compositor;
    impl->graphics_device = graphics_device;
    impl->root = root;
    const char* step = "CreateContainerVisual";
    try {
        // 先完成全部可能失败的创建，再把视口挂进根容器，失败时不残留半成品视觉
        impl->viewport = compositor.CreateContainerVisual();
        step = "CreateRoundedRectangleGeometry";
        impl->clip_geometry = compositor.CreateRoundedRectangleGeometry();
        step = "CreateGeometricClip";
        impl->clip = compositor.CreateGeometricClip(impl->clip_geometry);
        impl->viewport.Clip(impl->clip);
        impl->viewport.IsVisible(false);
        step = "CreateSpriteVisual";
        impl->strip = compositor.CreateSpriteVisual();
        impl->strip.Offset({0.0f, 0.0f, 0.0f});
        impl->viewport.Children().InsertAtTop(impl->strip);
        step = "CreateSurfaceBrush";
        impl->surface_brush = compositor.CreateSurfaceBrush();
        impl->surface_brush.Stretch(composition::CompositionStretch::Fill);
        step = "CreateLinearGradientBrush";
        impl->mask = compositor.CreateLinearGradientBrush();
        // 绝对坐标 0..视口宽：渐变固定于视口两端，不随条带内容平移
        impl->mask.MappingMode(composition::CompositionMappingMode::Absolute);
        impl->mask.StartPoint({0.0f, 0.0f});
        impl->mask.EndPoint({1.0f, 0.0f});
        auto stops = impl->mask.ColorStops();
        for (int i = 0; i < 4; ++i) {
            impl->mask_stops[i] = compositor.CreateColorGradientStop(0.0f, WhiteWithAlpha(255));
            stops.Append(impl->mask_stops[i]);
        }
        step = "CreateEffectFactory";
        if (!CreateMaskEffectFactory(compositor, &impl->factory)) {
            Log::Warn("条带淡出遮罩效果工厂创建失败，标题静态呈现");
            return false;
        }
        step = "InsertViewport";
        root.Children().InsertAtTop(impl->viewport);
        impl->load = Load::Pending;
        impl->pending_since = GetTickCount64();
    } catch (winrt::hresult_error const& error) {
        // 局部实现对象在此释放：视口尚未挂入根容器或随后一并销毁，不残留半成品
        Log::Warn(std::string("条带合成层创建失败 step=") + step + " hr=" +
                  HresultText(error.code()));
        return false;
    } catch (...) {
        Log::Warn(std::string("条带合成层创建失败 step=") + step + " 未知异常");
        return false;
    }
    impl_ = std::move(impl);
    return true;
}

void CompositorStrip::Reset() {
    if (!impl_) {
        return;
    }
    try {
        // 根容器持有子视觉强引用：重建前必须从父容器摘除视口，
        // 仅置空句柄会让旧视口常驻视觉树并随每次重建累积
        if (impl_->root && impl_->viewport) {
            impl_->root.Children().Remove(impl_->viewport);
        }
        impl_->drawing = false;
        impl_->surface_interop = nullptr;
        impl_->effect = nullptr;
        impl_->strip = nullptr;
        impl_->surface_brush = nullptr;
        impl_->mask = nullptr;
        for (auto& stop : impl_->mask_stops) {
            stop = nullptr;
        }
        impl_->clip = nullptr;
        impl_->clip_geometry = nullptr;
        impl_->viewport = nullptr;
        impl_->factory = nullptr;
        impl_->surface = nullptr;
        impl_->root = nullptr;
        impl_->graphics_device = nullptr;
        impl_->compositor = nullptr;
    } catch (...) {
    }
    impl_.reset();
}

bool CompositorStrip::EnsureSurface(int width_px, int height_px, bool* created) {
    if (created != nullptr) {
        *created = false;
    }
    if (!impl_ || width_px <= 0 || height_px <= 0) {
        return false;
    }
    if (impl_->surface && impl_->surface_width == width_px &&
        impl_->surface_height == height_px) {
        return true;
    }
    try {
        // 条带表面必须与视觉尺寸严格对应：Fill 按视觉尺寸精确映射像素，
        // 容量复用会让旧尺寸内容被拉伸，因此尺寸变化即重建
        auto surface = impl_->graphics_device.CreateDrawingSurface(
            winrt::Windows::Foundation::Size{static_cast<float>(width_px),
                                             static_cast<float>(height_px)},
            winrt::Windows::Graphics::DirectX::DirectXPixelFormat::B8G8R8A8UIntNormalized,
            winrt::Windows::Graphics::DirectX::DirectXAlphaMode::Premultiplied);
        auto interop = surface.as<abi::ICompositionDrawingSurfaceInterop>();
        impl_->surface_brush.Surface(surface);
        impl_->surface = surface;
        impl_->surface_interop = interop;
        impl_->surface_width = width_px;
        impl_->surface_height = height_px;
        impl_->drawing = false;
        if (created != nullptr) {
            *created = true;
        }
        return true;
    } catch (winrt::hresult_error const& error) {
        Log::Warn("条带绘制表面创建失败 hr=" + HresultText(error.code()) + "，标题静态呈现");
        Fail();
        return false;
    } catch (...) {
        Log::Warn("条带绘制表面创建失败，标题静态呈现");
        Fail();
        return false;
    }
}

HRESULT CompositorStrip::BeginDraw(ID2D1DeviceContext** context, POINT* offset) {
    if (!impl_ || !impl_->surface_interop || context == nullptr || offset == nullptr) {
        return E_UNEXPECTED;
    }
    *context = nullptr;
    offset->x = 0;
    offset->y = 0;
    try {
        ID2D1DeviceContext* drawing = nullptr;
        const HRESULT result = impl_->surface_interop->BeginDraw(
            nullptr, __uuidof(ID2D1DeviceContext), reinterpret_cast<void**>(&drawing), offset);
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

HRESULT CompositorStrip::EndDraw() {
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

int CompositorStrip::surface_width() const {
    return impl_ ? impl_->surface_width : 0;
}

int CompositorStrip::surface_height() const {
    return impl_ ? impl_->surface_height : 0;
}

CompositorStrip::Load CompositorStrip::load() {
    if (!impl_) {
        return Load::Failed;
    }
    if (impl_->load != Load::Pending) {
        return impl_->load;
    }
    try {
        const auto status = impl_->factory.LoadStatus();
        if (status == composition::CompositionEffectFactoryLoadStatus::Success) {
            impl_->load = Load::Ready;
            Log::Info("灵动岛条带淡出遮罩已就绪");
        } else if (status != composition::CompositionEffectFactoryLoadStatus::Pending) {
            Log::Warn("条带淡出遮罩编译失败 status=" +
                      std::to_string(static_cast<int>(status)) + " hr=" +
                      HresultText(impl_->factory.ExtendedError()) + "，标题静态呈现");
            impl_->load = Load::Failed;
        } else if (GetTickCount64() - impl_->pending_since > kFactoryPendingTimeoutMs) {
            Log::Warn("条带淡出遮罩编译超时，标题静态呈现");
            impl_->load = Load::Failed;
        }
    } catch (winrt::hresult_error const& error) {
        Log::Warn("条带淡出遮罩加载异常 hr=" + HresultText(error.code()) + "，标题静态呈现");
        impl_->load = Load::Failed;
    } catch (...) {
        impl_->load = Load::Failed;
    }
    return impl_->load;
}

CompositorStrip::ApplyResult CompositorStrip::Apply(const Frame& frame) {
    if (!impl_) {
        return ApplyResult::Skipped;
    }
    // 前置条件不满足不属于后端故障：只隐藏并跳过本帧，
    // 不能让一次退化几何把整个条带层标记为失败、拖入退避重建。
    // 羽化无效时同样只跳过：条带绝不带着二值硬裁上屏，
    // 标题由整片路径的静态省略号承担。
    if (load() != Load::Ready || !impl_->surface || !(frame.viewport_width > 0.0f) ||
        !(frame.viewport_height > 0.0f) || !(frame.cycle_dip > 0.0f) ||
        !MarqueeFadeValid(frame.viewport_width, frame.fade_dip)) {
        Hide();
        return ApplyResult::Skipped;
    }
    try {
        if (!impl_->effect) {
            auto effect = impl_->factory.CreateBrush();
            effect.SetSourceParameter(L"destination", impl_->surface_brush);
            effect.SetSourceParameter(L"mask", impl_->mask);
            impl_->effect = effect;
            impl_->strip.Brush(effect);
        }
        // 条带视觉尺寸按表面像素换算成 DIP：Fill 后 1 表面像素对 1 物理像素
        if (impl_->applied_strip_width != frame.strip_width_dip ||
            impl_->applied_strip_height != frame.strip_height_dip) {
            impl_->strip.Size({frame.strip_width_dip, frame.strip_height_dip});
            impl_->applied_strip_width = frame.strip_width_dip;
            impl_->applied_strip_height = frame.strip_height_dip;
        }
        if (impl_->applied_left != frame.viewport_left ||
            impl_->applied_top != frame.viewport_top ||
            impl_->applied_width != frame.viewport_width ||
            impl_->applied_height != frame.viewport_height ||
            impl_->applied_radius != frame.corner_radius) {
            impl_->viewport.Offset({frame.viewport_left, frame.viewport_top, 0.0f});
            impl_->viewport.Size({frame.viewport_width, frame.viewport_height});
            impl_->clip_geometry.Size({frame.viewport_width, frame.viewport_height});
            impl_->clip_geometry.CornerRadius({frame.corner_radius, frame.corner_radius});
            impl_->applied_left = frame.viewport_left;
            impl_->applied_top = frame.viewport_top;
            impl_->applied_width = frame.viewport_width;
            impl_->applied_height = frame.viewport_height;
            impl_->applied_radius = frame.corner_radius;
        }
        if (impl_->applied_mask_width != frame.viewport_width ||
            impl_->applied_fade != frame.fade_dip) {
            const MarqueeFadeStops stops =
                ComputeMarqueeFadeStops(frame.viewport_width, frame.fade_dip);
            for (int i = 0; i < 4; ++i) {
                impl_->mask_stops[i].Offset(stops.offset[i]);
                const uint8_t alpha =
                    static_cast<uint8_t>(std::lround(std::clamp(stops.alpha[i], 0.0f, 1.0f) *
                                                     255.0f));
                impl_->mask_stops[i].Color(WhiteWithAlpha(alpha));
            }
            impl_->mask.EndPoint({frame.viewport_width, 0.0f});
            impl_->applied_mask_width = frame.viewport_width;
            impl_->applied_fade = frame.fade_dip;
        }
        const float opacity = std::clamp(frame.opacity, 0.0f, 1.0f);
        if (impl_->applied_opacity != opacity) {
            impl_->viewport.Opacity(opacity);
            impl_->applied_opacity = opacity;
        }
        const bool restart = !impl_->visible || !impl_->animated ||
                             frame.restart_animation ||
                             frame.cycle_dip != impl_->applied_cycle ||
                             frame.speed_dip_per_second != impl_->applied_speed;
        if (restart) {
            StartAnimation(frame);
        }
        if (!impl_->visible) {
            impl_->viewport.IsVisible(true);
            impl_->visible = true;
        }
        return ApplyResult::Applied;
    } catch (winrt::hresult_error const& error) {
        Log::Warn("条带合成层应用失败 hr=" + HresultText(error.code()) + "，标题静态呈现");
        Fail();
        return ApplyResult::Failed;
    } catch (...) {
        Log::Warn("条带合成层应用失败，标题静态呈现");
        Fail();
        return ApplyResult::Failed;
    }
}

void CompositorStrip::Fail() {
    if (!impl_) {
        return;
    }
    impl_->load = Load::Failed;
    Hide();
}

void CompositorStrip::Hide() {
    if (!impl_) {
        return;
    }
    try {
        if (impl_->visible) {
            impl_->viewport.IsVisible(false);
            impl_->visible = false;
        }
        if (impl_->animated) {
            impl_->surface_brush.StopAnimation(L"Offset");
            impl_->surface_brush.Offset({0.0f, 0.0f});
            impl_->animated = false;
            impl_->applied_cycle = 0.0f;
            impl_->applied_speed = 0.0f;
        }
    } catch (...) {
    }
}

void CompositorStrip::StartAnimation(const Frame& frame) {
    if (!impl_) {
        return;
    }
    impl_->surface_brush.StopAnimation(L"Offset");
    impl_->surface_brush.Offset({0.0f, 0.0f});
    impl_->animated = false;
    impl_->applied_cycle = 0.0f;
    impl_->applied_speed = 0.0f;
    if (!(frame.cycle_dip > 0.0f) || !(frame.speed_dip_per_second > 0.0f)) {
        return;
    }
    // 位移从起播相位线性推进一个周期并无限循环：条带表面容纳三份同相内容，
    // 任意起播相位都能覆盖视口，循环回绕前后画面完全一致
    const float phase = std::clamp(frame.start_phase_dip, 0.0f, frame.cycle_dip);
    auto animation = impl_->compositor.CreateVector2KeyFrameAnimation();
    animation.InsertKeyFrame(0.0f, float2{-phase, 0.0f});
    animation.InsertKeyFrame(1.0f, float2{-(phase + frame.cycle_dip), 0.0f});
    const int64_t duration_ms = std::max<int64_t>(
        1, static_cast<int64_t>(std::llround(
               static_cast<double>(frame.cycle_dip) /
               static_cast<double>(frame.speed_dip_per_second) * 1000.0)));
    animation.Duration(std::chrono::milliseconds(duration_ms));
    animation.IterationBehavior(composition::AnimationIterationBehavior::Forever);
    impl_->surface_brush.StartAnimation(L"Offset", animation);
    impl_->applied_cycle = frame.cycle_dip;
    impl_->applied_speed = frame.speed_dip_per_second;
    impl_->animated = true;
}

}  // namespace gw
