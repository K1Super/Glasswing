#pragma once

// 通知目标契约：跨线程投递的唯一入口。
// - 不可拷贝：闭包只能持有 NotifyTarget 的引用或 shared_ptr，Revoke 才能覆盖所有持有者。
// - Post 与 Revoke 共用同一把锁：Revoke 返回后不可能再向旧窗口投递。
// - generation 由 Bind 分配并随消息携带，窗口过程校验后丢弃过期消息。
#include <windows.h>

#include <memory>

namespace gw {

class NotifyTarget {
public:
    NotifyTarget();
    // 析构即 Revoke：宿主销毁后残留的投递一律失败。
    ~NotifyTarget();
    NotifyTarget(const NotifyTarget&) = delete;
    NotifyTarget& operator=(const NotifyTarget&) = delete;

    // 进程级单调递增的代际号；0 保留为无效值。
    static unsigned NextGeneration();

    void Bind(HWND window, unsigned generation);
    void Revoke();
    bool Post(UINT message, WPARAM wparam, LPARAM lparam, unsigned generation) const;

    bool alive() const;
    unsigned generation() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace gw
