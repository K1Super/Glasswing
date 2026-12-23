#pragma once

#include <windows.h>

namespace gw {

// 设备丢失 HRESULT 判定：与 D3D/D2D/DComp 链接无关，供渲染层与测试共用。
// DXGI_ERROR_DEVICE_REMOVED / DXGI_ERROR_DEVICE_RESET / D2DERR_RECREATE_TARGET
inline bool IsDeviceLostResult(HRESULT hr) {
    constexpr HRESULT kDeviceRemoved = static_cast<HRESULT>(0x887A0005L);
    constexpr HRESULT kDeviceReset = static_cast<HRESULT>(0x887A0007L);
    constexpr HRESULT kRecreateTarget = static_cast<HRESULT>(0x8899000CL);
    return hr == kDeviceRemoved || hr == kDeviceReset || hr == kRecreateTarget;
}

}  // namespace gw
