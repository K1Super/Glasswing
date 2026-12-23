#include "ui/core/motion/frame_clock.h"

#include "base/messages.h"

#include <dwmapi.h>

#include <algorithm>

namespace gw {
namespace {

constexpr DWORD kFallbackTickMs = 16;

// 等待下一次合成器节拍；合成器时钟接口在 Windows 11 才提供
using CompositorWait = HRESULT(WINAPI*)(UINT count, const HANDLE* handles, DWORD timeout_ms);

CompositorWait CompositorWaitFunction() {
    static const CompositorWait wait = []() -> CompositorWait {
        HMODULE module = GetModuleHandleW(L"dcomp.dll");
        if (module == nullptr) {
            return nullptr;
        }
        return reinterpret_cast<CompositorWait>(
            GetProcAddress(module, "DCompositionWaitForCompositorClock"));
    }();
    return wait;
}

void WaitCompositorTick() {
    const CompositorWait wait = CompositorWaitFunction();
    const HRESULT result = wait != nullptr ? wait(0, nullptr, INFINITE) : DwmFlush();
    if (FAILED(result)) {
        // 取不到节拍时按显示刷新周期等待，避免线程空转
        Sleep(kFallbackTickMs);
    }
}

}  // namespace

double AnimationClockSeconds() {
    static const double frequency = []() {
        LARGE_INTEGER value{};
        QueryPerformanceFrequency(&value);
        return static_cast<double>(value.QuadPart);
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / frequency;
}

FrameClock& FrameClock::Instance() {
    // 进程生命周期对象：进程退出时节拍线程可能仍在等待合成器，析构顺序无法保证，因此有意不析构
    static FrameClock* const instance = new FrameClock();
    return *instance;
}

bool FrameClock::Attach(HWND window) {
    std::lock_guard<std::mutex> guard(mutex_);
    if (unavailable_) {
        return false;
    }
    if (std::find(windows_.begin(), windows_.end(), window) == windows_.end()) {
        windows_.push_back(window);
    }
    if (!started_) {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (wake_ == nullptr) {
            windows_.pop_back();
            unavailable_ = true;
            return false;
        }
        const HANDLE thread = CreateThread(nullptr, 0, &FrameClock::Run, this, 0, nullptr);
        if (thread == nullptr) {
            CloseHandle(wake_);
            wake_ = nullptr;
            windows_.pop_back();
            unavailable_ = true;
            return false;
        }
        CloseHandle(thread);
        started_ = true;
    } else {
        // 唤醒可能在挂起等待的节拍线程
        SetEvent(wake_);
    }
    return true;
}

void FrameClock::Detach(HWND window) {
    std::lock_guard<std::mutex> guard(mutex_);
    windows_.erase(std::remove(windows_.begin(), windows_.end(), window), windows_.end());
}

DWORD WINAPI FrameClock::Run(void* context) {
    auto* clock = static_cast<FrameClock*>(context);
    for (;;) {
        std::vector<HWND> targets;
        {
            std::lock_guard<std::mutex> guard(clock->mutex_);
            targets = clock->windows_;
        }
        if (targets.empty()) {
            // 没有动画在跑时挂起，下一次订阅会唤醒
            WaitForSingleObject(clock->wake_, INFINITE);
            continue;
        }
        for (HWND window : targets) {
            PostMessageW(window, msg::kFrameTick, 0, 0);
        }
        WaitCompositorTick();
    }
}

}  // namespace gw
