#include "platform/runtime/notify_target.h"

#include <atomic>
#include <mutex>

namespace gw {

struct NotifyTarget::State {
    mutable std::mutex mutex;
    HWND window{nullptr};
    unsigned generation{0};
    bool alive{false};
};

NotifyTarget::NotifyTarget() : state_(std::make_shared<State>()) {}

NotifyTarget::~NotifyTarget() {
    Revoke();
}

unsigned NotifyTarget::NextGeneration() {
    static std::atomic<unsigned> counter{0};
    unsigned next = counter.fetch_add(1) + 1;
    if (next == 0) {
        // 回绕时跳过 0，保证 0 永远表示无效代际。
        next = counter.fetch_add(1) + 1;
    }
    return next;
}

void NotifyTarget::Bind(HWND window, unsigned generation) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->window = window;
    state_->generation = generation;
    state_->alive = window != nullptr && generation != 0;
}

void NotifyTarget::Revoke() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->window = nullptr;
    state_->generation = 0;
    state_->alive = false;
}

bool NotifyTarget::Post(UINT message, WPARAM wparam, LPARAM lparam, unsigned generation) const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->alive || state_->window == nullptr || generation != state_->generation) {
        return false;
    }
    // 持锁投递：Revoke 返回后不可能再进入 PostMessage。
    return PostMessageW(state_->window, message, wparam, lparam) != FALSE;
}

bool NotifyTarget::alive() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->alive;
}

unsigned NotifyTarget::generation() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->generation;
}

}  // namespace gw
