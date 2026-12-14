#pragma once

#include <cstdint>
#include <memory>
#include <vector>

namespace gw {

// 不可变位图数据：后台线程解码/抠图，UI 线程只按永久身份缓存上屏。
// 像素格式统一为预乘 Alpha 的 BGRA，可直接创建 D2D 位图。
struct ImageData {
    std::uint64_t id{0};
    int width{0};
    int height{0};
    std::vector<std::uint8_t> pixels;
};

using ImageRef = std::shared_ptr<const ImageData>;

std::uint64_t NextImageIdentity();

inline ImageRef MakeImageRef(int width,
                             int height,
                             std::vector<std::uint8_t> pixels,
                             std::uint64_t identity = 0) {
    if (width <= 0 || height <= 0 ||
        pixels.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4) {
        return nullptr;
    }
    auto data = std::make_shared<ImageData>();
    data->id = identity != 0 ? identity : NextImageIdentity();
    data->width = width;
    data->height = height;
    data->pixels = std::move(pixels);
    return data;
}

}  // namespace gw
