#include "ui/core/motion/frame_clock.h"

#include "base/messages.h"
#include "platform/runtime/notify_target.h"

#include <dwmapi.h>

#include <algorithm>
#include <utility>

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

FrameClock::Subscription::Subscription(FrameClock* clock, unsigned id)
    : clock_(clock), id_(id) {}

FrameClock::Subscription::Subscription(Subscription&& other) noexcept
    : clock_(other.clock_), id_(other.id_) {
    other.clock_ = nullptr;
    other.id_ = 0;
}

FrameClock::Subscription& FrameClock::Subscription::operator=(Subscription&& other) noexcept {
    if (this != &other) {
        Reset();
        clock_ = other.clock_;
        id_ = other.id_;
        other.clock_ = nullptr;
        other.id_ = 0;
    }
    return *this;
}

FrameClock::Subscription::~Subscription() {
    Reset();
}

void FrameClock::Subscription::Reset() {
    if (clock_ != nullptr) {
        clock_->Unsubscribe(id_);
        clock_ = nullptr;
        id_ = 0;
    }
}

FrameClock& FrameClock::Instance() {
    // 进程生命周期对象：进程退出时节拍线程可能仍在等待合成器，析构顺序无法保证，因此有意不析构
    static FrameClock* const instance = new FrameClock();
    return *instance;
}

FrameClock::Subscription FrameClock::Subscribe(HWND window) {
    std::lock_guard<std::mutex> guard(mutex_);
    if (unavailable_ || window == nullptr) {
        return Subscription();
    }
    auto target = std::make_shared<NotifyTarget>();
    const unsigned generation = NotifyTarget::NextGeneration();
    target->Bind(window, generation);
    const unsigned id = ++next_id_;
    subscribers_.push_back(Subscriber{id, target, generation});
    if (!started_) {
        wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (wake_ == nullptr) {
            subscribers_.clear();
            unavailable_ = true;
            return Subscription();
        }
        const HANDLE thread = CreateThread(nullptr, 0, &FrameClock::Run, this, 0, nullptr);
        if (thread == nullptr) {
            CloseHandle(wake_);
            wake_ = nullptr;
            subscribers_.clear();
            unavailable_ = true;
            return Subscription();
        }
        CloseHandle(thread);
        started_ = true;
    } else {
        // 唤醒可能在挂起等待的节拍线程
        SetEvent(wake_);
    }
    return Subscription(this, id);
}

void FrameClock::Unsubscribe(unsigned id) {
    std::lock_guard<std::mutex> guard(mutex_);
    const auto found = std::find_if(subscribers_.begin(), subscribers_.end(),
                                    [id](const Subscriber& item) { return item.id == id; });
    if (found == subscribers_.end()) {
        return;
    }
    // 先撤销通知目标再移除：并行中的投递在锁内判定为失效
    found->target->Revoke();
    subscribers_.erase(found);
    if (started_ && wake_ != nullptr) {
        SetEvent(wake_);
    }
}

DWORD WINAPI FrameClock::Run(void* context) {
    auto* clock = static_cast<FrameClock*>(context);
    for (;;) {
        std::vector<Subscriber> targets;
        {
            std::lock_guard<std::mutex> guard(clock->mutex_);
            targets = clock->subscribers_;
        }
        if (targets.empty()) {
            // 没有动画在跑时挂起，下一次订阅会唤醒
            WaitForSingleObject(clock->wake_, INFINITE);
            continue;
        }
        for (const Subscriber& subscriber : targets) {
            subscriber.target->Post(msg::kFrameTick, 0, 0, subscriber.generation);
        }
        WaitCompositorTick();
    }
}

}  // namespace gw
