#pragma once

// 全局按压观察：面板展开期间由常驻观察线程挂一条低级鼠标钩子，
// 把按下与释放的屏幕坐标投递给界面线程。
// 线程只持有共享状态（不持 this），布防与摘钩都是原子切换：
// Start 只提交布防并立即返回，安装结果经消息回投；Stop 解除布防后立即返回。
// 钩子回调只登记事件并投递通知，不查询窗口、不等待界面线程。
#include <windows.h>

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>

#include "platform/runtime/notify_target.h"
#include "platform/runtime/worker_thread.h"

namespace gw {

class PointerWatch {
public:
    enum class Event { Down, Up };

    struct Sample {
        unsigned long long serial{0};
        Event event{Event::Down};
        POINT screen{};
    };

    PointerWatch();
    ~PointerWatch();

    PointerWatch(const PointerWatch&) = delete;
    PointerWatch& operator=(const PointerWatch&) = delete;

    // 提交布防并立即返回；钩子安装结果通过 ready_message 投递：
    // wparam 为 1 表示已安装、0 表示安装失败，lparam 为本次会话号。
    // 返回 false 仅表示观察线程未能启动，调用方保留轮询兜底。
    bool Start(HWND notify, UINT press_message, UINT ready_message);
    // 解除布防：撤销通知目标并立即返回，观察线程常驻等待下一次布防。
    void Stop();
    // 按消息携带的序号取回完整事件；返回值的序号为 0 表示已被后续事件覆盖。
    // 按下与释放各占一个槽位，连续两次点击不会互相顶掉。
    Sample For(unsigned long long serial) const;
    // 已登记的事件总数：布防时用它跳过排队中的旧事件
    unsigned long long serial() const;
    // 当前观察会话号：安装结果与事件据此区分属于哪一次布防
    unsigned long long session() const;

private:
    struct State;
    struct Slot {
        unsigned long long serial{0};
        int event{0};
        POINT screen{};
    };

    static void Run(std::shared_ptr<State> state, std::shared_ptr<WorkerToken> token);
    static LRESULT CALLBACK MouseProc(int code, WPARAM wparam, LPARAM lparam);

    std::shared_ptr<State> state_;
    WorkerThread worker_;
    bool thread_started_{false};
};

}  // namespace gw
