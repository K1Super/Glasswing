#include "ui/core/image.h"

#include <atomic>

namespace gw {

std::uint64_t NextImageIdentity() {
    static std::atomic<std::uint64_t> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace gw
