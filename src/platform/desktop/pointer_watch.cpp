#include "platform/desktop/pointer_watch.h"

#include "base/log.h"
#include "platform/runtime/notify_target.h"

namespace gw {
namespace {

// 布防与摘钩都在观察线程的消息循环内完成，钩子过程由同一线程分发。
thread_local void* tls_state = nullptr;

constexpr unsigned kShutdownBudgetMs = 300;

}  // namespace

struct PointerWatch::State {
    std::mutex mutex;
    std::shared_ptr<NotifyTarget> target;
    UINT press_message{0};
    UINT ready_message{0};
    unsigned generation{0};
    unsigned long long session{0};
    std::atomic<bool> armed{false};
    HANDLE stop_event{nullptr};
    HANDLE arm_event{nullptr};
    std::atomic<unsigned long long> write_serial{0};
    // 槽位只保存最新一次按下与最新一次释放：临界区只有三次赋值，
    // 不会拖慢系统输入，也避免多块原子字段之间的载荷错配
    mutable std::mutex slot_mutex;
    Slot slots[2];

    ~State() {
        if (stop_event != nullptr) {
            CloseHandle(stop_event);
        }
        if (arm_event != nullptr) {
            CloseHandle(arm_event);
        }
    }
};

PointerWatch::PointerWatch() : state_(std::make_shared<State>()) {
    state_->stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    state_->arm_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
}

PointerWatch::~PointerWatch() {
    Stop();
    if (state_ != nullptr) {
        if (state_->stop_event != nullptr) {
            SetEvent(state_->stop_event);
        }
        // 摘钩与线程退出都在固定预算内结算；超时后线程只持有共享状态并自行收尾
        worker_.RequestStop();
        if (worker_.JoinFor(kShutdownBudgetMs) == WorkerThread::JoinResult::Detached) {
            Log::Warn("按压观察线程未在预算内退出，已分离");
        }
    }
}

bool PointerWatch::Start(HWND notify, UINT press_message, UINT ready_message) {
    if (!state_ || state_->stop_event == nullptr || state_->arm_event == nullptr) {
        return false;
    }
    if (!thread_started_) {
        auto state = state_;
        if (!worker_.Start(
                [state](std::shared_ptr<WorkerToken> token) { Run(state, token); })) {
            return false;
        }
        thread_started_ = true;
    }
    auto target = std::make_shared<NotifyTarget>();
    const unsigned generation = NotifyTarget::NextGeneration();
    target->Bind(notify, generation);
    std::shared_ptr<NotifyTarget> previous;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        previous = state_->target;
        state_->target = target;
        state_->generation = generation;
        state_->press_message = press_message;
        state_->ready_message = ready_message;
        ++state_->session;
        state_->armed.store(notify != nullptr && press_message != 0 && ready_message != 0);
    }
    // 旧通知目标立即失效：重新布防后旧窗口不会再收到按压事件
    if (previous != nullptr && previous != target) {
        previous->Revoke();
    }
    SetEvent(state_->arm_event);
    return true;
}

void PointerWatch::Stop() {
    if (!state_) {
        return;
    }
    std::shared_ptr<NotifyTarget> target;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->armed.store(false);
        target = std::move(state_->target);
    }
    // 先撤销通知目标：摘钩前已登记的事件不再送达界面线程
    if (target != nullptr) {
        target->Revoke();
    }
    if (state_->arm_event != nullptr) {
        SetEvent(state_->arm_event);
    }
}

PointerWatch::Sample PointerWatch::For(unsigned long long serial) const {
    Sample sample;
    if (serial == 0 || !state_) {
        return sample;
    }
    std::lock_guard<std::mutex> lock(state_->slot_mutex);
    for (const Slot& slot : state_->slots) {
        if (slot.serial != serial) {
            continue;
        }
        sample.serial = serial;
        sample.event = slot.event == 2 ? Event::Up : Event::Down;
        sample.screen = slot.screen;
        return sample;
    }
    return sample;
}

unsigned long long PointerWatch::serial() const {
    return state_ ? state_->write_serial.load(std::memory_order_acquire) : 0;
}

unsigned long long PointerWatch::session() const {
    if (!state_) {
        return 0;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->session;
}

void PointerWatch::Run(std::shared_ptr<State> state, std::shared_ptr<WorkerToken> token) {
    MSG message{};
    // 先建立消息队列：低级钩子通过向安装线程投递消息来分发回调
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    tls_state = state.get();
    HHOOK hook = nullptr;
    // 已回投安装结果的会话号：重新布防时即使钩子仍在，也要为新会话补发结果
    unsigned long long ready_session = 0;
    for (;;) {
        if (token->stop.load()) {
            break;
        }
        if (!state->armed.load(std::memory_order_acquire)) {
            if (hook != nullptr) {
                UnhookWindowsHookEx(hook);
                hook = nullptr;
            }
            ready_session = 0;
            HANDLE handles[2] = {state->stop_event, state->arm_event};
            const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
            if (wait == WAIT_FAILED) {
                break;
            }
            continue;
        }
        if (hook == nullptr) {
            hook = SetWindowsHookExW(WH_MOUSE_LL, &PointerWatch::MouseProc,
                                     GetModuleHandleW(nullptr), 0);
            if (hook == nullptr) {
                std::shared_ptr<NotifyTarget> target;
                UINT ready_message = 0;
                unsigned generation = 0;
                unsigned long long session = 0;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    target = state->target;
                    ready_message = state->ready_message;
                    generation = state->generation;
                    session = state->session;
                    // 安装失败：保持未布防，等待下一次展开重试
                    state->armed.store(false);
                }
                if (target != nullptr && ready_message != 0 && !token->readonly.load()) {
                    target->Post(ready_message, 0, static_cast<LPARAM>(session), generation);
                }
                continue;
            }
        }
        {
            std::shared_ptr<NotifyTarget> target;
            UINT ready_message = 0;
            unsigned generation = 0;
            unsigned long long session = 0;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                target = state->target;
                ready_message = state->ready_message;
                generation = state->generation;
                session = state->session;
            }
            if (target != nullptr && ready_message != 0 && session != ready_session &&
                !token->readonly.load()) {
                // 安装结果先于任何按压事件回投：界面线程据此停用轮询兜底，
                // lparam 携带会话号，收起后排队的结果不会作用于下一次展开
                target->Post(ready_message, 1, static_cast<LPARAM>(session), generation);
                ready_session = session;
            }
        }
        HANDLE handles[2] = {state->stop_event, state->arm_event};
        const DWORD wait =
            MsgWaitForMultipleObjects(2, handles, FALSE, INFINITE, QS_ALLINPUT);
        if (wait == WAIT_OBJECT_0 || wait == WAIT_FAILED) {
            break;
        }
        if (wait == WAIT_OBJECT_0 + 1) {
            // 布防状态已变化：回到循环顶部决定摘钩或重装
            continue;
        }
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    if (hook != nullptr) {
        UnhookWindowsHookEx(hook);
    }
    tls_state = nullptr;
}

LRESULT CALLBACK PointerWatch::MouseProc(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION) {
        auto* state = static_cast<State*>(tls_state);
        if (state != nullptr && state->armed.load(std::memory_order_acquire)) {
            int event = 0;
            switch (wparam) {
                case WM_LBUTTONDOWN:
                case WM_RBUTTONDOWN:
                case WM_MBUTTONDOWN:
                    event = 1;
                    break;
                case WM_LBUTTONUP:
                case WM_RBUTTONUP:
                case WM_MBUTTONUP:
                    event = 2;
                    break;
                default:
                    break;
            }
            if (event != 0) {
                const auto* info = reinterpret_cast<const MSLLHOOKSTRUCT*>(lparam);
                const unsigned long long serial =
                    state->write_serial.fetch_add(1, std::memory_order_acq_rel) + 1;
                {
                    // 按下与释放分槽登记，连续点击不会互相覆盖；
                    // 先登记后投递，界面线程收到消息时载荷一定已经就绪
                    std::lock_guard<std::mutex> lock(state->slot_mutex);
                    Slot& slot = state->slots[event == 1 ? 0 : 1];
                    slot.serial = serial;
                    slot.event = event;
                    slot.screen = info->pt;
                }
                std::shared_ptr<NotifyTarget> target;
                UINT press_message = 0;
                unsigned generation = 0;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    target = state->target;
                    press_message = state->press_message;
                    generation = state->generation;
                }
                if (target != nullptr && press_message != 0) {
                    target->Post(press_message, static_cast<WPARAM>(serial), 0, generation);
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

}  // namespace gw
