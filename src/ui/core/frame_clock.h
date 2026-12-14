#pragma once

#include <windows.h>

#include <mutex>
#include <vector>

namespace gw {

// 动画共用的高精度单调时钟，单位秒
double AnimationClockSeconds();

// 合成器节拍：按显示刷新节奏向订阅窗口投递帧消息，让动画帧与合成器时钟对齐。
// 节拍线程常驻，没有订阅窗口时挂起等待，避免每次动画启停都创建线程。
class FrameClock {
public:
    static FrameClock& Instance();

    // 订阅节拍；返回 false 表示节拍线程不可用，调用方应退回定时器推进
    bool Attach(HWND window);
    void Detach(HWND window);

private:
    FrameClock() = default;

    FrameClock(const FrameClock&) = delete;
    FrameClock& operator=(const FrameClock&) = delete;

    static DWORD WINAPI Run(void* context);

    std::mutex mutex_;
    std::vector<HWND> windows_;
    // 订阅集合从空变为非空时唤醒节拍线程
    HANDLE wake_{nullptr};
    bool started_{false};
    bool unavailable_{false};
};

}  // namespace gw
