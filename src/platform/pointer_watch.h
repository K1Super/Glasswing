#pragma once

// 全局按压观察：面板展开期间在独立线程挂一条低级鼠标钩子，
// 把按下与释放的屏幕坐标投递给界面线程。
// 安装异步完成：Start 只负责启动线程，安装结果经消息回投，
// 界面线程在结果到达前使用轮询兜底，不会为安装等待。
// 钩子回调只登记事件并 PostMessage，不查询窗口、不等待界面线程；
// 观察范围只在展开期间存在。
#include <windows.h>

#include <atomic>
#include <mutex>
#include <thread>

namespace gw {

class PointerWatch {
public:
    enum class Event { Down, Up };

    struct Sample {
        unsigned long long serial{0};
        Event event{Event::Down};
        POINT screen{};
    };

    PointerWatch() = default;
    ~PointerWatch();

    PointerWatch(const PointerWatch&) = delete;
    PointerWatch& operator=(const PointerWatch&) = delete;

    // 启动观察线程并立即返回；钩子安装结果通过 ready_message 投递：
    // wparam 为 1 表示已安装、0 表示安装失败，lparam 为本次会话号。
    // 返回 false 仅表示线程未能启动，调用方保留轮询兜底。
    bool Start(HWND notify, UINT press_message, UINT ready_message);
    // 摘钩并等待观察线程退出；只能由界面线程调用。
    void Stop();
    // 按消息携带的序号取回完整事件；返回值的序号为 0 表示已被后续事件覆盖。
    // 按下与释放各占一个槽位，连续两次点击不会互相顶掉。
    Sample For(unsigned long long serial) const;
    // 已登记的事件总数：布防时用它跳过排队中的旧事件
    unsigned long long serial() const { return write_serial_.load(std::memory_order_acquire); }
    // 当前观察会话号：安装结果与事件据此区分属于哪一次布防
    unsigned long long session() const { return session_; }

private:
    static LRESULT CALLBACK MouseProc(int code, WPARAM wparam, LPARAM lparam);
    void Run();

    struct Slot {
        unsigned long long serial{0};
        int event{0};
        POINT screen{};
    };

    // 钩子过程是自由函数：同一时刻只允许一个观察者注册
    static std::atomic<PointerWatch*> active_;

    HWND notify_{nullptr};
    UINT press_message_{0};
    UINT ready_message_{0};
    std::thread thread_;
    HANDLE stop_event_{nullptr};
    // 观察会话已启动：Start 用它识别重复调用，Stop 负责复位
    std::atomic<bool> started_{false};
    // 会话号随每次启动递增：只在 Start 中写、线程启动前完成
    unsigned long long session_{0};
    std::atomic<unsigned long long> write_serial_{0};
    // 槽位只保存最新一次按下与最新一次释放：临界区只有三次赋值，
    // 不会拖慢系统输入，也避免多块原子字段之间的载荷错配
    mutable std::mutex slot_mutex_;
    Slot slots_[2];
};

}  // namespace gw
