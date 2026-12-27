#include "ui/core/render/graphics.h"

#include "base/log.h"
#include "base/win_util.h"
#include "ui/core/render/display_adapter_policy.h"
#include "ui/core/theme/theme.h"

#include <cstddef>
#include <iterator>
#include <vector>

namespace gw {
namespace {

const D3D_FEATURE_LEVEL kFeatureLevels[] = {
    D3D_FEATURE_LEVEL_11_1,
    D3D_FEATURE_LEVEL_11_0,
    D3D_FEATURE_LEVEL_10_1,
    D3D_FEATURE_LEVEL_10_0,
};

struct FormatSpec {
    float size;
    DWRITE_FONT_WEIGHT weight;
};

const FormatSpec kFormatSpecs[] = {
    {22.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {17.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {13.0f, DWRITE_FONT_WEIGHT_NORMAL},
    {13.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {12.0f, DWRITE_FONT_WEIGHT_NORMAL},
    {11.0f, DWRITE_FONT_WEIGHT_NORMAL},
    {11.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
    {10.0f, DWRITE_FONT_WEIGHT_NORMAL},
    {10.0f, DWRITE_FONT_WEIGHT_SEMI_BOLD},
};

struct AdapterProbe {
    std::vector<AdapterOutputBinding> bindings;
    std::vector<Microsoft::WRL::ComPtr<IDXGIAdapter1>> adapters;
};

// 枚举适配器与其桌面输出，供纯函数按主屏输出选择设备适配器。
// 枚举失败只返回空表，调用方退回系统默认适配器，不阻断初始化。
AdapterProbe ProbeAdapters() {
    AdapterProbe probe;
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.GetAddressOf())))) {
        return probe;
    }
    const HMONITOR primary = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    for (UINT index = 0;; ++index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        const HRESULT adapter_result = factory->EnumAdapters1(index, adapter.GetAddressOf());
        if (adapter_result == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (FAILED(adapter_result) || !adapter) {
            // 枚举异常时退回系统默认适配器：继续解引用空 ComPtr 会在启动或设备恢复时崩溃
            break;
        }
        bool attached = false;
        bool is_primary = false;
        for (UINT output_index = 0;; ++output_index) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            const HRESULT output_result = adapter->EnumOutputs(output_index, output.GetAddressOf());
            if (output_result == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            if (FAILED(output_result) || !output) {
                break;
            }
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.AttachedToDesktop) {
                attached = true;
                is_primary = is_primary || desc.Monitor == primary;
            }
        }
        probe.bindings.push_back(AdapterOutputBinding{attached, is_primary});
        probe.adapters.push_back(adapter);
    }
    return probe;
}

}  // namespace

bool Graphics::Initialize() {
    D2D1_FACTORY_OPTIONS factory_options{};
#ifdef _DEBUG
    factory_options.debugLevel = D2D1_DEBUG_LEVEL_INFORMATION;
#endif
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                   __uuidof(ID2D1Factory1),
                                   &factory_options,
                                   reinterpret_cast<void**>(d2d_factory_.GetAddressOf()));
    if (FAILED(hr)) {
        Log::Error("D2D1CreateFactory 失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }

    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED,
                             __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwrite_.GetAddressOf()));
    if (FAILED(hr)) {
        Log::Error("DirectWrite 工厂创建失败");
        return false;
    }

    hr = CoCreateInstance(CLSID_WICImagingFactory,
                          nullptr,
                          CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(&wic_));
    if (FAILED(hr)) {
        Log::Error("WIC 工厂创建失败");
        return false;
    }

    if (!CreateDeviceObjects()) {
        return false;
    }
    generation_ = 1;

    if (!CreateTextFormats()) {
        return false;
    }
    Log::Info("图形设备初始化完成");
    return true;
}

bool Graphics::CreateDeviceObjects() {
    D3D_FEATURE_LEVEL feature_level{};
    // 设备绑定驱动主屏输出的适配器：混合显卡下不盲目采用系统默认适配器，
    // GPU 切换后重建设备会重新按当前主屏输出选择
    const AdapterProbe probe = ProbeAdapters();
    const int adapter_index = SelectPrimaryOutputAdapter(
        probe.bindings.data(), static_cast<int>(probe.bindings.size()));
    Microsoft::WRL::ComPtr<IDXGIAdapter1> chosen;
    if (adapter_index >= 0 && static_cast<std::size_t>(adapter_index) < probe.adapters.size()) {
        chosen = probe.adapters[static_cast<std::size_t>(adapter_index)];
    }
    HRESULT hr = E_FAIL;
    if (chosen) {
        hr = D3D11CreateDevice(chosen.Get(),
                               D3D_DRIVER_TYPE_UNKNOWN,
                               nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               kFeatureLevels,
                               static_cast<UINT>(std::size(kFeatureLevels)),
                               D3D11_SDK_VERSION,
                               &d3d_,
                               &feature_level,
                               nullptr);
    } else {
        hr = D3D11CreateDevice(nullptr,
                               D3D_DRIVER_TYPE_HARDWARE,
                               nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               kFeatureLevels,
                               static_cast<UINT>(std::size(kFeatureLevels)),
                               D3D11_SDK_VERSION,
                               &d3d_,
                               &feature_level,
                               nullptr);
    }
    if (FAILED(hr)) {
        Log::Warn("硬件 D3D11 设备创建失败，尝试 WARP: " + WideToUtf8(FormatHResult(hr)));
        hr = D3D11CreateDevice(nullptr,
                               D3D_DRIVER_TYPE_WARP,
                               nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                               kFeatureLevels,
                               static_cast<UINT>(std::size(kFeatureLevels)),
                               D3D11_SDK_VERSION,
                               &d3d_,
                               &feature_level,
                               nullptr);
    }
    if (FAILED(hr)) {
        Log::Error("D3D11 设备创建失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    hr = d3d_.As(&dxgi_);
    if (FAILED(hr)) {
        Log::Error("获取 IDXGIDevice 失败");
        return false;
    }

    hr = d2d_factory_->CreateDevice(dxgi_.Get(), &d2d_device_);
    if (FAILED(hr)) {
        Log::Error("D2D1 设备创建失败");
        return false;
    }

    hr = DCompositionCreateDevice2(d2d_device_.Get(),
                                   __uuidof(IDCompositionDevice),
                                   reinterpret_cast<void**>(dcomp_.GetAddressOf()));
    if (FAILED(hr)) {
        Log::Error("DirectComposition 设备创建失败: " + WideToUtf8(FormatHResult(hr)));
        return false;
    }
    return true;
}

bool Graphics::RecreateDevice() {
    if (d2d_factory_ == nullptr) {
        return false;
    }
    dcomp_.Reset();
    d2d_device_.Reset();
    dxgi_.Reset();
    d3d_.Reset();
    if (!CreateDeviceObjects()) {
        return false;
    }
    ++generation_;
    return true;
}

void Graphics::Shutdown() {
    for (auto& format : formats_) {
        format.Reset();
    }
    wic_.Reset();
    dwrite_.Reset();
    dcomp_.Reset();
    d2d_device_.Reset();
    d2d_factory_.Reset();
    dxgi_.Reset();
    d3d_.Reset();
    generation_ = 0;
}

bool Graphics::CreateTextFormats() {
    for (size_t i = 0; i < static_cast<size_t>(TextStyle::Count); ++i) {
        const FormatSpec& spec = kFormatSpecs[i];
        HRESULT hr = dwrite_->CreateTextFormat(kFontFamily,
                                               nullptr,
                                               spec.weight,
                                               DWRITE_FONT_STYLE_NORMAL,
                                               DWRITE_FONT_STRETCH_NORMAL,
                                               spec.size,
                                               L"zh-cn",
                                               &formats_[i]);
        if (FAILED(hr)) {
            Log::Error("CreateTextFormat 失败 index=" + std::to_string(i));
            return false;
        }
        formats_[i]->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        formats_[i]->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        formats_[i]->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    return true;
}

IDWriteTextFormat* Graphics::format(TextStyle style) const {
    const size_t index = static_cast<size_t>(style);
    if (index >= static_cast<size_t>(TextStyle::Count)) {
        return nullptr;
    }
    return formats_[index].Get();
}

}  // namespace gw
