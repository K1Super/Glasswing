#include "ui/core/image.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace gw {
namespace {

float Linearize(float value) {
    const float channel = std::clamp(value, 0.0f, 1.0f);
    if (channel <= 0.04045f) {
        return channel / 12.92f;
    }
    return std::pow((channel + 0.055f) / 1.055f, 2.4f);
}

}  // namespace

std::uint64_t NextImageIdentity() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

float MeanImageLuminance(const ImageData& image) {
    if (image.width <= 0 || image.height <= 0 ||
        image.pixels.size() < static_cast<size_t>(image.width) * image.height * 4) {
        return 0.5f;
    }
    double weighted = 0.0;
    double weight = 0.0;
    for (int y = 0; y < image.height; ++y) {
        const std::uint8_t* row =
            image.pixels.data() + static_cast<size_t>(y) * image.width * 4;
        for (int x = 0; x < image.width; ++x) {
            const std::uint8_t* pixel = row + static_cast<size_t>(x) * 4;
            const float alpha = static_cast<float>(pixel[3]) / 255.0f;
            if (alpha <= 0.004f) {
                continue;
            }
            // 预乘 BGRA 先还原直通颜色，再按透明度加权；否则半透明边缘会拉低亮度。
            const float blue =
                Linearize(std::min(1.0f, static_cast<float>(pixel[0]) / 255.0f / alpha));
            const float green =
                Linearize(std::min(1.0f, static_cast<float>(pixel[1]) / 255.0f / alpha));
            const float red =
                Linearize(std::min(1.0f, static_cast<float>(pixel[2]) / 255.0f / alpha));
            weighted += (0.2126f * red + 0.7152f * green + 0.0722f * blue) * alpha;
            weight += alpha;
        }
    }
    if (weight <= 0.0) {
        return 0.5f;
    }
    return static_cast<float>(weighted / weight);
}

std::uint64_t HashImagePixels(const ImageData& image) {
    std::uint64_t hash = 1469598103934665603ull;
    for (const std::uint8_t byte : image.pixels) {
        hash ^= byte;
        hash *= 1099511628211ull;
    }
    return hash;
}

}  // namespace gw
