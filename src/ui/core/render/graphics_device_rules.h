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

// 合成器能力探测分类：图形设备未就绪属于设备丢失或重建退避期间的暂时态，
// 必须等待设备恢复后重试；只有设备就绪且创建合成器表面失败才永久回退。
enum class CompositorProbeDecision {
    ReuseExisting,
    DeferForDevice,
    CreateSurface,
};

inline CompositorProbeDecision DecideCompositorProbe(bool existing_valid, bool device_ready) {
    if (!device_ready) {
        return CompositorProbeDecision::DeferForDevice;
    }
    if (existing_valid) {
        return CompositorProbeDecision::ReuseExisting;
    }
    return CompositorProbeDecision::CreateSurface;
}

}  // namespace gw
