#pragma once

#include "platform/runtime/notify_target.h"

#include <windows.h>

#include <memory>
#include <mutex>
#include <vector>

namespace gw {

// 动画共用的高精度单调时钟，单位秒
double AnimationClockSeconds();

// 合成器节拍：按显示刷新节奏向订阅窗口投递帧消息，让动画帧与合成器时钟对齐。
// 节拍线程常驻，没有订阅窗口时挂起等待，避免每次动画启停都创建线程。
// 订阅持有通知目标的代际号：退订或窗口重建后，残留消息不再送达旧窗口。
class FrameClock {
public:
    // RAII 订阅：析构即退订；移动后仅保留唯一有效句柄。
    class Subscription {
    public:
        Subscription() = default;
        Subscription(Subscription&& other) noexcept;
        Subscription& operator=(Subscription&& other) noexcept;
        ~Subscription();

        Subscription(const Subscription&) = delete;
        Subscription& operator=(const Subscription&) = delete;

        bool active() const { return clock_ != nullptr; }
        void Reset();

    private:
        friend class FrameClock;
        Subscription(FrameClock* clock, unsigned id);

        FrameClock* clock_{nullptr};
        unsigned id_{0};
    };

    static FrameClock& Instance();

    // 订阅节拍；返回空订阅表示节拍线程不可用，调用方应退回定时器推进
    Subscription Subscribe(HWND window);

private:
    FrameClock() = default;

    FrameClock(const FrameClock&) = delete;
    FrameClock& operator=(const FrameClock&) = delete;

    struct Subscriber {
        unsigned id{0};
        std::shared_ptr<NotifyTarget> target;
        unsigned generation{0};
    };

    static DWORD WINAPI Run(void* context);
    void Unsubscribe(unsigned id);

    std::mutex mutex_;
    std::vector<Subscriber> subscribers_;
    unsigned next_id_{0};
    // 订阅集合变化时唤醒节拍线程
    HANDLE wake_{nullptr};
    bool started_{false};
    bool unavailable_{false};
};

}  // namespace gw
