#pragma once

// 回调生命周期令牌：菜单、提示等异步回调只持有 weak 令牌，
// 宿主销毁或令牌被撤销后回调安全失效，禁止把裸 this 捕获进延时路径。
#include <atomic>
#include <memory>

namespace gw {

class LifetimeGuard {
public:
    LifetimeGuard() : alive_(std::make_shared<std::atomic<bool>>(true)) {}
    ~LifetimeGuard() { Revoke(); }

    LifetimeGuard(const LifetimeGuard&) = delete;
    LifetimeGuard& operator=(const LifetimeGuard&) = delete;

    std::weak_ptr<std::atomic<bool>> token() const { return alive_; }
    void Revoke() {
        if (alive_) {
            alive_->store(false);
            alive_.reset();
        }
    }
    bool alive() const { return alive_ != nullptr && alive_->load(); }

private:
    std::shared_ptr<std::atomic<bool>> alive_;
};

inline bool TokenAlive(const std::weak_ptr<std::atomic<bool>>& token) {
    const auto locked = token.lock();
    return locked != nullptr && locked->load();
}

}  // namespace gw
