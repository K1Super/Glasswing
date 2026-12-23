// 工作线程与通知目标的基础设施测试：不创建可见 UI，只使用消息窗口验证投递语义。
#include "platform/runtime/async_job.h"
#include "platform/runtime/job_queue.h"
#include "platform/runtime/notify_target.h"
#include "platform/runtime/worker_thread.h"
#include "platform/desktop/pointer_watch.h"
#include "ui/core/motion/frame_clock.h"

#include <windows.h>

#include <atomic>
#include <chrono>
#include <iostream>
#include <thread>

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

bool WaitFor(const std::atomic<bool>& flag, int timeout_ms) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(timeout_ms);
    while (std::chrono::steady_clock::now() < deadline) {
        if (flag.load()) {
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return flag.load();
}

void TestWorkerThreadLifecycle() {
    gw::WorkerThread worker;
    std::atomic<bool> running{false};
    Check(worker.Start([&](std::shared_ptr<gw::WorkerToken> token) {
              running.store(true);
              while (!token->stop.load()) {
                  std::this_thread::sleep_for(std::chrono::milliseconds(2));
              }
          }),
          "工作线程可启动");
    Check(WaitFor(running, 1000), "工作线程体开始运行");
    Check(!worker.Start([](std::shared_ptr<gw::WorkerToken>) {}), "重复启动被拒绝");
    worker.RequestStop();
    Check(worker.JoinFor(1000) == gw::WorkerThread::JoinResult::Joined, "停止后正常汇合");
    Check(!worker.detached(), "正常汇合后不处于分离态");
}

void TestWorkerThreadDetach() {
    gw::WorkerThread worker;
    std::atomic<bool> finished{false};
    Check(worker.Start([&](std::shared_ptr<gw::WorkerToken> token) {
              std::this_thread::sleep_for(std::chrono::milliseconds(200));
              token->readonly.store(true);
              finished.store(true);
          }),
          "阻塞任务可启动");
    Check(worker.JoinFor(10) == gw::WorkerThread::JoinResult::Detached, "超时有界返回并分离");
    Check(worker.detached(), "分离标志置位");
    Check(worker.token()->detached.load() && worker.token()->readonly.load(),
          "令牌同步进入只读终态");
    Check(WaitFor(finished, 2000), "分离线程最终自行结束");
}

void TestWorkerThreadDestructorDoesNotDrain() {
    const auto started = std::chrono::steady_clock::now();
    {
        gw::WorkerThread worker;
        worker.Start([](std::shared_ptr<gw::WorkerToken> token) {
            while (!token->stop.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        });
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    Check(elapsed < 200, "析构只 Abort，不在停机预算外等待");
}

void TestWorkerThreadJoinAllBudget() {
    gw::WorkerThread first;
    gw::WorkerThread second;
    first.Start([](std::shared_ptr<gw::WorkerToken>) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    });
    second.Start([](std::shared_ptr<gw::WorkerToken>) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
    });
    gw::WorkerThread* services[] = {&first, &second};
    const auto started = std::chrono::steady_clock::now();
    gw::WorkerThread::JoinAll(services, 40);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    Check(elapsed < 400, "JoinAll 共享总预算");
    Check(first.detached() && second.detached(), "预算耗尽后全部进入分离态");
    // 让被分离的线程自然结束，避免测试进程退出时仍有线程在运行。
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
}

// 停止语义：已入队命令必须全部执行完（drain），新命令被拒绝。
void TestAsyncJobDrainOnStop() {
    gw::AsyncJob job;
    std::atomic<bool> first_started{false};
    std::atomic<bool> release{false};
    std::atomic<int> executed{0};
    std::atomic<bool> order_ok{true};
    job.SubmitCommand([&]() {
        executed.store(1);
        first_started.store(true);
        while (!release.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        if (executed.load() != 1) {
            order_ok.store(false);
        }
    });
    Check(WaitFor(first_started, 1000), "命令在专用线程开始执行");
    Check(job.SubmitCommand([&]() {
              if (executed.load() != 1) {
                  order_ok.store(false);
              }
              executed.store(2);
          }),
          "停止前命令被接纳");
    Check(job.SubmitCommand([&]() {
              if (executed.load() != 2) {
                  order_ok.store(false);
              }
              executed.store(3);
          }),
          "第二条命令被接纳");
    job.RequestStop();
    Check(!job.SubmitCommand([]() {}), "停止后拒绝新命令");
    release.store(true);
    Check(job.JoinFor(2000), "停止后线程在预算内汇合");
    Check(executed.load() == 3, "停止时已入队命令全部执行");
    Check(order_ok.load(), "命令保持先进先出顺序");
}

// 中止语义：未执行任务直接丢弃，不产生副作用。
void TestAsyncJobAbortDiscards() {
    gw::AsyncJob job;
    std::atomic<bool> first_started{false};
    std::atomic<bool> release{false};
    std::atomic<int> executed{0};
    job.SubmitCommand([&]() {
        executed.store(1);
        first_started.store(true);
        while (!release.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    });
    Check(WaitFor(first_started, 1000), "中止用例的首条命令开始执行");
    Check(job.SubmitCommand([&]() { executed.store(2); }), "中止前排队一条命令");
    job.Abort();
    release.store(true);
    Check(job.JoinFor(2000), "中止后线程在预算内汇合");
    Check(executed.load() == 1, "中止后排队命令不再执行");
}

// 分离语义：只读终态下任务与完成回调都不再运行。
void TestAsyncJobDetachReadonly() {
    // 分离线程只持有堆上的共享状态：测试返回后也不会访问已销毁的栈对象
    struct DetachState {
        std::atomic<bool> started{false};
        std::atomic<bool> release{false};
        std::atomic<bool> finished{false};
        std::atomic<int> completed{0};
    };
    auto state = std::make_shared<DetachState>();
    gw::AsyncJob job([state]() { ++state->completed; });
    job.SubmitCommand([state]() {
        state->started.store(true);
        while (!state->release.load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        state->finished.store(true);
    });
    Check(WaitFor(state->started, 1000), "阻塞命令开始执行");
    Check(!job.JoinFor(10), "超时返回分离结果");
    Check(job.readonly(), "分离后任务进入只读终态");
    Check(!job.SubmitCommand([]() {}), "只读终态拒绝新命令");
    state->release.store(true);
    // 等分离线程真正退出后再断言，不使用固定睡眠猜测
    Check(WaitFor(state->finished, 2000), "分离线程在预算内退出");
    Check(state->completed.load() == 0, "分离后完成回调不再执行");
}

// 析构只中止不 drain：慢任务不能把销毁拖出预算。
void TestAsyncJobDestructorDoesNotDrain() {
    const auto started = std::chrono::steady_clock::now();
    {
        gw::AsyncJob job;
        const auto token = job.token();
        for (int i = 0; i < 4; ++i) {
            job.SubmitCommand([token]() {
                while (!token->stop.load()) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(1));
                }
            });
        }
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - started)
                             .count();
    Check(elapsed < 300, "AsyncJob 析构不在停机预算外等待");
}

void TestJobQueueDrop() {
    gw::JobQueue queue;
    Check(queue.PushCommand([]() {}), "命令入队");
    queue.PushRefresh([]() {});
    Check(!queue.empty(), "队列非空");
    queue.Drop();
    Check(queue.empty(), "丢弃后队列为空");
}

LRESULT CALLBACK TestWindowProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    return DefWindowProcW(hwnd, message, wparam, lparam);
}void TestNotifyTarget() {
    gw::NotifyTarget target;
    Check(!target.alive(), "未绑定的通知目标不可用");
    Check(!target.Post(WM_APP + 1, 0, 0, 1), "未绑定时投递失败");

    const wchar_t* class_name = L"GlasswingNotifyTargetTest";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &TestWindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = class_name;
    RegisterClassExW(&window_class);
    HWND window = CreateWindowExW(0, class_name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  window_class.hInstance, nullptr);
    Check(window != nullptr, "消息窗口可用于投递测试");
    if (window == nullptr) {
        return;
    }

    const unsigned generation = gw::NotifyTarget::NextGeneration();
    Check(generation != 0, "代际号非零");
    target.Bind(window, generation);
    Check(target.alive(), "绑定后通知目标可用");
    Check(target.Post(WM_APP + 2, 11, 22, generation), "绑定后投递成功");

    MSG message{};
    const bool found =
        PeekMessageW(&message, window, WM_APP + 2, WM_APP + 2, PM_REMOVE) != FALSE;
    Check(found && message.wParam == 11 && message.lParam == 22, "投递载荷保持完整");
    Check(!target.Post(WM_APP + 3, 0, 0, generation + 1), "过期代际被拒绝");

    target.Revoke();
    Check(!target.alive(), "撤销后通知目标失效");
    Check(!target.Post(WM_APP + 2, 0, 0, generation), "撤销后投递失败");
    DestroyWindow(window);
    UnregisterClassW(class_name, window_class.hInstance);
}

void TestFrameClockSubscription() {
    const wchar_t* class_name = L"GlasswingFrameClockTest";
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &TestWindowProc;
    window_class.hInstance = GetModuleHandleW(nullptr);
    window_class.lpszClassName = class_name;
    RegisterClassExW(&window_class);
    HWND window = CreateWindowExW(0, class_name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                  window_class.hInstance, nullptr);
    Check(window != nullptr, "帧时钟用例需要消息窗口");
    if (window == nullptr) {
        UnregisterClassW(class_name, window_class.hInstance);
        return;
    }

    gw::FrameClock& clock = gw::FrameClock::Instance();
    Check(!clock.Subscribe(nullptr).active(), "空窗口不建立帧时钟订阅");
    {
        gw::FrameClock::Subscription subscription = clock.Subscribe(window);
        Check(subscription.active(), "帧时钟订阅在节拍线程可用时生效");
        gw::FrameClock::Subscription moved = std::move(subscription);
        Check(!subscription.active(), "移动后源订阅失效");
        Check(moved.active(), "移动后唯一订阅保持有效");
        moved.Reset();
        Check(!moved.active(), "Reset 即退订");
        Check(!moved.active(), "重复 Reset 幂等");
    }

    // 排空节拍消息后再销毁窗口，避免残留投递在窗口销毁后到达
    MSG message{};
    while (PeekMessageW(&message, window, 0, 0, PM_REMOVE)) {
    }
    DestroyWindow(window);
    UnregisterClassW(class_name, window_class.hInstance);
}

void TestPointerWatchArmingBudget() {
    const auto begin = std::chrono::steady_clock::now();
    unsigned long long last_session = 0;
    {
        gw::PointerWatch watch;
        Check(watch.session() == 0, "未布防时没有观察会话");
        Check(watch.serial() == 0, "未布防时没有事件序号");
        watch.Stop();
        for (int i = 0; i < 3; ++i) {
            // 观察线程常驻：重复布防只切换会话，不为每次布防新建线程
            Check(watch.Start(nullptr, 0, 0), "观察线程可常驻启动");
            Check(watch.session() > last_session, "每次布防开启新会话");
            last_session = watch.session();
            watch.Stop();
            watch.Stop();
        }
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - begin)
                             .count();
    Check(elapsed < 500, "观察线程在停机预算内退出");
}

}  // namespace

struct RuntimeTestSummary {
    int checks{0};
    int failures{0};
};

RuntimeTestSummary RunRuntimeTests() {
    g_checks = 0;
    g_failures = 0;
    TestWorkerThreadLifecycle();
    TestWorkerThreadDetach();
    TestWorkerThreadDestructorDoesNotDrain();
    TestWorkerThreadJoinAllBudget();
    TestAsyncJobDrainOnStop();
    TestAsyncJobAbortDiscards();
    TestAsyncJobDetachReadonly();
    TestAsyncJobDestructorDoesNotDrain();
    TestJobQueueDrop();
    TestNotifyTarget();
    TestFrameClockSubscription();
    TestPointerWatchArmingBudget();
    RuntimeTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}
