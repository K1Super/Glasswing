#pragma once

#include "platform/runtime/job_queue.h"

#include <atomic>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>

namespace gw {

// 单专用工作线程：进入线程即初始化 MTA，供 Com/UIA/WinRT 调用使用。
// 任务完成回调在工作线程执行，只允许做线程安全的轻量动作（例如 PostMessage）。
// 析构有界等待 2 秒；超时后线程被分离，内部状态由共享指针保证自净。
class AsyncJob {
public:
    using Job = JobQueue::Job;

    explicit AsyncJob(std::function<void()> on_complete = {});
    ~AsyncJob();

    AsyncJob(const AsyncJob&) = delete;
    AsyncJob& operator=(const AsyncJob&) = delete;

    void SubmitRefresh(Job job);
    // 返回 false 表示命令队列已满（调用方需向用户暴露失败）。
    bool SubmitCommand(Job job);
    bool busy() const;
    // 仅发出停止信号，不等待；用于在退出时先让全部工作线程并行收尾
    void RequestStop();
    // 有界等待并 join；返回 true 表示线程已正常结束，false 表示超时后已分离
    bool JoinFor(unsigned timeout_ms);
    // 有界等待 2 秒；返回 true 表示线程已正常结束并 join，false 表示已分离
    bool CancelAndJoin();

private:
    struct State {
        std::mutex mutex;
        std::condition_variable cv;
        std::condition_variable done_cv;
        JobQueue queue;
        std::atomic<bool> busy{false};
        bool stop{false};
        bool done{false};
    };

    std::shared_ptr<State> state_;
    std::function<void()> on_complete_;
    std::thread thread_;
    // 线程已分离：后续 CancelAndJoin 必须返回 false，避免调用方误判“已安全收尾”
    bool detached_{false};
};

}  // namespace gw
