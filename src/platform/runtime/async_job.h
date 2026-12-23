#pragma once

#include "platform/runtime/job_queue.h"
#include "platform/runtime/worker_thread.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>

namespace gw {

// 单专用工作线程：进入线程即初始化 MTA，供 Com/UIA/WinRT 调用使用。
// 生命周期由 WorkerThread 统一托管：
// - RequestStop：拒绝新任务，已入队任务继续执行到队列为空（drain）；
// - Abort：丢弃未执行任务；
// - JoinFor 超时：线程被分离，令牌进入只读终态，任务与完成回调都不再触碰外部对象。
// 任务闭包只允许捕获值、shared_ptr 共享状态与 NotifyTarget，禁止捕获宿主对象或裸 HWND。
class AsyncJob {
public:
    using Job = JobQueue::Job;

    explicit AsyncJob(std::function<void()> on_complete = {});
    // 析构只 Abort + JoinFor(0)：drain 由宿主停机流程统一执行。
    ~AsyncJob();

    AsyncJob(const AsyncJob&) = delete;
    AsyncJob& operator=(const AsyncJob&) = delete;

    void SubmitRefresh(Job job);
    // 返回 false 表示命令队列已满或已停止接收（调用方需向用户暴露失败）。
    bool SubmitCommand(Job job);
    bool busy() const;
    // 仅发出停止信号，不等待；用于在退出时先让全部工作线程并行收尾。
    void RequestStop();
    // 丢弃语义：未执行任务不再需要完成。
    void Abort();
    // 有界等待并 join；返回 true 表示线程已正常结束，false 表示超时后已分离。
    bool JoinFor(unsigned timeout_ms);
    // 有界等待 2 秒；返回 false 表示线程已被分离。
    bool CancelAndJoin();
    // 只读终态：分离后任务不得写盘、不得投递。
    bool readonly() const;
    std::shared_ptr<WorkerToken> token() const;

private:
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        JobQueue queue;
        std::atomic<bool> busy{false};
        bool stop{false};
    };

    std::shared_ptr<State> state_;
    WorkerThread worker_;
};

}  // namespace gw
