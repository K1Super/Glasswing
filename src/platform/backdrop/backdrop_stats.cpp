#include "platform/backdrop/backdrop_stats.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>

namespace gw {
namespace {

float Linearize(float value) {
    const float channel = std::clamp(value, 0.0f, 1.0f);
    if (channel <= 0.04045f) {
        return channel / 12.92f;
    }
    return std::pow((channel + 0.055f) / 1.055f, 2.4f);
}

// F16 转 F32：DDA 在 HDR 输出上返回 RGBA16F，数值本身已是线性光。
float HalfToFloat(std::uint16_t half) {
    const std::uint32_t sign = (half >> 15) & 0x1u;
    std::uint32_t exponent = (half >> 10) & 0x1Fu;
    std::uint32_t mantissa = half & 0x3FFu;
    float value = 0.0f;
    if (exponent == 0) {
        if (mantissa != 0) {
            exponent = 1;
            while ((mantissa & 0x400u) == 0) {
                mantissa <<= 1;
                --exponent;
            }
            mantissa &= 0x3FFu;
            value = std::ldexp(1.0f + static_cast<float>(mantissa) / 1024.0f,
                               static_cast<int>(exponent) - 15);
        }
    } else if (exponent == 31) {
        value = mantissa != 0 ? std::nanf("") : std::numeric_limits<float>::infinity();
    } else {
        value = std::ldexp(1.0f + static_cast<float>(mantissa) / 1024.0f,
                           static_cast<int>(exponent) - 15);
    }
    return sign != 0 ? -value : value;
}

bool Inside(const PixelRect& rect, int x, int y) {
    return x >= rect.left && x < rect.right && y >= rect.top && y < rect.bottom;
}

int PercentileIndex(int count, int percent) {
    return std::clamp((count - 1) * percent / 100, 0, count - 1);
}

}  // namespace

LuminanceStats ComputeLuminanceStats(const std::uint8_t* pixels,
                                     int width,
                                     int height,
                                     int pitch,
                                     int bytes_per_pixel,
                                     bool fp16,
                                     const std::vector<PixelRect>& excluded,
                                     int stride) {
    LuminanceStats stats;
    if (pixels == nullptr || width <= 0 || height <= 0 || pitch <= 0 ||
        bytes_per_pixel <= 0) {
        return stats;
    }
    const int step = std::max(1, stride);
    std::vector<float> values;
    values.reserve(static_cast<size_t>(width / step + 1) *
                   static_cast<size_t>(height / step + 1));
    for (int y = 0; y < height; y += step) {
        const std::uint8_t* row = pixels + static_cast<std::ptrdiff_t>(y) * pitch;
        for (int x = 0; x < width; x += step) {
            bool skip = false;
            for (const PixelRect& rect : excluded) {
                if (Inside(rect, x, y)) {
                    skip = true;
                    break;
                }
            }
            if (skip) {
                continue;
            }
            float luminance = 0.0f;
            if (fp16) {
                const auto* pixel =
                    reinterpret_cast<const std::uint16_t*>(row + x * bytes_per_pixel);
                luminance = 0.2126f * HalfToFloat(pixel[0]) +
                            0.7152f * HalfToFloat(pixel[1]) +
                            0.0722f * HalfToFloat(pixel[2]);
            } else {
                const std::uint8_t* pixel = row + x * bytes_per_pixel;
                // BGRA8：低字节为蓝，随后绿、红。
                luminance = 0.2126f * Linearize(static_cast<float>(pixel[2]) / 255.0f) +
                            0.7152f * Linearize(static_cast<float>(pixel[1]) / 255.0f) +
                            0.0722f * Linearize(static_cast<float>(pixel[0]) / 255.0f);
            }
            values.push_back(std::clamp(luminance, 0.0f, 1.0f));
        }
    }
    if (values.size() < 16) {
        return stats;
    }
    std::sort(values.begin(), values.end());
    const int count = static_cast<int>(values.size());
    stats.p10 = values[static_cast<size_t>(PercentileIndex(count, 10))];
    stats.p50 = values[static_cast<size_t>(PercentileIndex(count, 50))];
    stats.p90 = values[static_cast<size_t>(PercentileIndex(count, 90))];
    stats.spread = stats.p90 - stats.p10;
    stats.samples = count;
    stats.valid = true;
    return stats;
}

}  // namespace gw
