#pragma once

#include <cstdint>
#include <vector>

namespace gw {

struct PixelRect {
    int left{0};
    int top{0};
    int right{0};
    int bottom{0};
};

// 环带亮度统计：分位值用于把最坏区域而不是平均值作为可读性判据。
struct LuminanceStats {
    float p10{0.0f};
    float p50{0.0f};
    float p90{0.0f};
    float spread{0.0f};
    int samples{0};
    bool valid{false};
};

// pixels 为 BGRA8 或 RGBA16F 的紧凑缓冲；excluded 使用缓冲局部坐标。
LuminanceStats ComputeLuminanceStats(const std::uint8_t* pixels,
                                     int width,
                                     int height,
                                     int pitch,
                                     int bytes_per_pixel,
                                     bool fp16,
                                     const std::vector<PixelRect>& excluded,
                                     int stride);

}  // namespace gw
