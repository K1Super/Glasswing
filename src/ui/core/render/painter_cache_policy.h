#pragma once

#include <cstdint>

namespace gw {

// DirectComposition 表面每次 BeginDraw 返回的渲染目标指针都会变化，
// 但同一图形设备创建的设备资源可跨渲染目标复用；只有首次绑定或设备代际变化才清空缓存。
inline bool PainterCacheRequiresReset(bool bound,
                                      std::uint64_t cached_device_generation,
                                      std::uint64_t current_device_generation) {
    return !bound || cached_device_generation != current_device_generation;
}

}  // namespace gw
