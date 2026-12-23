#include "platform/desktop/pointer_watch.h"

namespace gw {

std::atomic<PointerWatch*> PointerWatch::active_{nullptr};

PointerWatch::~PointerWatch() {
    Stop();
}

bool PointerWatch::Start(HWND notify, UINT press_message, UINT ready_message) {
    if (started_.load(std::memory_order_acquire) && notify == notify_ &&
        press_message == press_message_ && ready_message == ready_message_) {
        return true;
    }
    Stop();
    notify_ = notify;
    press_message_ = press_message;
    ready_message_ = ready_message;
    ++session_;
    stop_event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (stop_event_ == nullptr) {
        return false;
    }
    // 只启动线程，不等待安装：安装结果由 ready_message 回投，
    // 调用方在此期间用轮询兜底，展开动画不会被钩子安装拖住
    thread_ = std::thread(&PointerWatch::Run, this);
    started_.store(true, std::memory_order_release);
    return true;
}

void PointerWatch::Stop() {
    started_.store(false, std::memory_order_release);
    if (!thread_.joinable()) {
        if (stop_event_ != nullptr) {
            CloseHandle(stop_event_);
            stop_event_ = nullptr;
        }
        return;
    }
    // 停止信号与消息等待共用同一只事件：线程无论处于等待还是分发中都能立即退出
    SetEvent(stop_event_);
    thread_.join();
    CloseHandle(stop_event_);
    stop_event_ = nullptr;
}

PointerWatch::Sample PointerWatch::For(unsigned long long serial) const {
    Sample sample;
    if (serial == 0) {
        return sample;
    }
    std::lock_guard<std::mutex> lock(slot_mutex_);
    for (const Slot& slot : slots_) {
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

void PointerWatch::Run() {
    MSG message{};
    // 先建立消息队列：低级钩子通过向安装线程投递消息来分发回调
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    active_.store(this, std::memory_order_release);
    HHOOK hook = SetWindowsHookExW(WH_MOUSE_LL, &PointerWatch::MouseProc,
                                   GetModuleHandleW(nullptr), 0);
    if (notify_ != nullptr && ready_message_ != 0) {
        // 安装结果先于任何按压事件回投：界面线程据此停用轮询兜底，
        // lparam 携带会话号，收起后排队的结果不会作用于下一次展开
        PostMessageW(notify_, ready_message_,
                     static_cast<WPARAM>(hook != nullptr ? 1 : 0),
                     static_cast<LPARAM>(session_));
    }
    if (hook == nullptr) {
        active_.store(nullptr, std::memory_order_release);
        return;
    }
    for (;;) {
        const DWORD wait =
            MsgWaitForMultipleObjects(1, &stop_event_, FALSE, INFINITE, QS_ALLINPUT);
        if (wait != WAIT_OBJECT_0 + 1) {
            // 停止信号或等待失败都直接结束：没有可处理的消息时继续等待没有意义
            break;
        }
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    UnhookWindowsHookEx(hook);
    active_.store(nullptr, std::memory_order_release);
}

LRESULT CALLBACK PointerWatch::MouseProc(int code, WPARAM wparam, LPARAM lparam) {
    if (code == HC_ACTION) {
        PointerWatch* self = active_.load(std::memory_order_acquire);
        if (self != nullptr) {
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
                    self->write_serial_.fetch_add(1, std::memory_order_acq_rel) + 1;
                {
                    // 按下与释放分槽登记，连续点击不会互相覆盖；
                    // 先登记后投递，界面线程收到消息时载荷一定已经就绪
                    std::lock_guard<std::mutex> lock(self->slot_mutex_);
                    Slot& slot = self->slots_[event == 1 ? 0 : 1];
                    slot.serial = serial;
                    slot.event = event;
                    slot.screen = info->pt;
                }
                if (self->notify_ != nullptr) {
                    PostMessageW(self->notify_, self->press_message_,
                                 static_cast<WPARAM>(serial), 0);
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

}  // namespace gw
