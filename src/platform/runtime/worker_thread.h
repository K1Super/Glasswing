#pragma once

// 工作线程契约：线程与宿主共享同一份令牌，宿主在分离后据此进入只读终态。
// 线程体只允许捕获值、shared_ptr 状态与通知目标，禁止捕获宿主对象指针。
#include <atomic>
#include <functional>
#include <memory>
#include <span>

namespace gw {

struct WorkerToken {
    // 宿主请求停止：线程应在下一个可中断点退出。
    std::atomic<bool> stop{false};
    // 宿主已放弃等待：线程此后不得写盘、不得投递、不得触碰外部对象。
    std::atomic<bool> detached{false};
    // 只读终态标记：分离后由宿主置位，服务据此拒绝写入与通知。
    std::atomic<bool> readonly{false};
    // 丢弃语义：与 stop 同时置位，表示未执行任务不再需要完成。
    std::atomic<bool> aborted{false};
};

class WorkerThread {
public:
    enum class JoinResult { Joined, Detached };

    WorkerThread();
    // 析构只 Abort + JoinFor(0)，不执行 drain；drain 由宿主停机流程统一负责。
    ~WorkerThread();
    WorkerThread(const WorkerThread&) = delete;
    WorkerThread& operator=(const WorkerThread&) = delete;

    // 启动线程；重复启动或空函数体返回 false。
    bool Start(std::function<void(std::shared_ptr<WorkerToken>)> body);
    // 请求停止：线程继续执行已入队任务直至自行退出（drain 语义由线程体实现）。
    void RequestStop();
    // 丢弃语义：置 stop 与 aborted。
    void Abort();
    // 有界等待；超时则分离线程并把令牌置为 detached。
    JoinResult JoinFor(unsigned timeout_ms);
    // 并行停机的统一入口：共享同一截止时刻，总等待不超过 overall_budget_ms。
    static void JoinAll(std::span<WorkerThread*> services, unsigned overall_budget_ms);

    std::shared_ptr<WorkerToken> token() const;
    bool started() const;
    bool detached() const;

private:
    struct State;
    std::shared_ptr<State> state_;
};

}  // namespace gw
