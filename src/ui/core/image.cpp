#include "ui/core/image.h"

#include <atomic>

namespace gw {

std::uint64_t NextImageIdentity() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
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
