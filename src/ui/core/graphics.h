#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <dcomp.h>
#include <dwrite.h>
#include <dxgi.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>

namespace gw {

// 单一字族的语义字号层级，取值对齐桌面端正文 13、最小 10 的可读下限。
enum class TextStyle {
    LargeTitle,
    Title2,
    Headline,
    Body,
    BodyStrong,
    Callout,
    Caption,
    CaptionStrong,
    Micro,
    MicroStrong,
    Count,
};

class Graphics {
public:
    bool Initialize();
    void Shutdown();

    bool RecreateDevice();
    uint64_t generation() const { return generation_; }

    ID2D1Factory1* d2d_factory() const { return d2d_factory_.Get(); }
    ID2D1Device* d2d_device() const { return d2d_device_.Get(); }
    IDCompositionDevice* dcomp() const { return dcomp_.Get(); }
    IDWriteFactory* dwrite() const { return dwrite_.Get(); }
    IWICImagingFactory* wic() const { return wic_.Get(); }

    IDWriteTextFormat* format(TextStyle style) const;

private:
    bool CreateDeviceObjects();
    bool CreateTextFormats();

    Microsoft::WRL::ComPtr<ID3D11Device> d3d_;
    Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_;
    Microsoft::WRL::ComPtr<ID2D1Factory1> d2d_factory_;
    Microsoft::WRL::ComPtr<ID2D1Device> d2d_device_;
    Microsoft::WRL::ComPtr<IDCompositionDevice> dcomp_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<IWICImagingFactory> wic_;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> formats_[static_cast<size_t>(TextStyle::Count)];
    uint64_t generation_{0};
};

}  // namespace gw
