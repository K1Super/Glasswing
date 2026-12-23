#include "platform/runtime/async_job.h"

#include "base/log.h"

#include <windows.h>
#include <objbase.h>

#include <chrono>

namespace gw {

AsyncJob::AsyncJob(std::function<void()> on_complete)
    : state_(std::make_shared<State>()), on_complete_(std::move(on_complete)) {
    thread_ = std::thread([state = state_, callback = on_complete_]() {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        for (;;) {
            JobQueue::Job job;
            {
                std::unique_lock<std::mutex> lock(state->mutex);
                state->cv.wait(lock, [&state]() { return state->stop || !state->queue.empty(); });
                if (state->stop) {
                    break;
                }
                if (!state->queue.Pop(job)) {
                    continue;
                }
            }
            try {
                if (job) {
                    job();
                }
                if (callback) {
                    callback();
                }
            } catch (const std::exception& error) {
                Log::Error(std::string("异步任务异常: ") + error.what());
            } catch (...) {
                Log::Error("异步任务出现未知异常");
            }
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (state->queue.empty()) {
                    state->busy.store(false);
                }
            }
        }
        if (SUCCEEDED(com)) {
            CoUninitialize();
        }
        std::lock_guard<std::mutex> lock(state->mutex);
        state->done = true;
        state->done_cv.notify_all();
    });
}

AsyncJob::~AsyncJob() {
    CancelAndJoin();
}

void AsyncJob::SubmitRefresh(Job job) {
    if (!job) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->stop) {
            return;
        }
        state_->queue.PushRefresh(std::move(job));
        state_->busy.store(true);
    }
    state_->cv.notify_one();
}

bool AsyncJob::SubmitCommand(Job job) {
    if (!job) {
        return false;
    }
    bool accepted = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->stop) {
            return false;
        }
        accepted = state_->queue.PushCommand(std::move(job));
        if (accepted) {
            state_->busy.store(true);
        }
    }
    if (accepted) {
        state_->cv.notify_one();
    }
    return accepted;
}

bool AsyncJob::busy() const {
    return state_->busy.load();
}

void AsyncJob::RequestStop() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stop = true;
    }
    state_->cv.notify_all();
}

bool AsyncJob::JoinFor(unsigned timeout_ms) {
    if (!thread_.joinable()) {
        // 已分离的线程仍在运行：调用方不得据此释放线程可能在用的资源
        return !detached_;
    }
    std::unique_lock<std::mutex> lock(state_->mutex);
    const bool finished = state_->done_cv.wait_for(
        lock, std::chrono::milliseconds(timeout_ms), [this]() { return state_->done; });
    lock.unlock();
    if (finished) {
        thread_.join();
        return true;
    }
    // 工作线程阻塞在不可中断的跨进程调用中：分离线程，共享状态自行收尾
    detached_ = true;
    thread_.detach();
    return false;
}

bool AsyncJob::CancelAndJoin() {
    RequestStop();
    return JoinFor(2000);
}

}  // namespace gw
