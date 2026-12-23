#include "platform/runtime/async_job.h"

#include "base/log.h"

#include <windows.h>
#include <objbase.h>

#include <chrono>
#include <utility>

namespace gw {

AsyncJob::AsyncJob(std::function<void()> on_complete)
    : state_(std::make_shared<State>()) {
    std::shared_ptr<State> state = state_;
    const bool started = worker_.Start(
        [state, callback = std::move(on_complete)](std::shared_ptr<WorkerToken> token) {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            for (;;) {
                Job job;
                {
                    std::unique_lock<std::mutex> lock(state->mutex);
                    state->cv.wait(lock,
                                   [&state]() { return state->stop || !state->queue.empty(); });
                    if (token->aborted.load() || token->readonly.load()) {
                        // 中止或只读终态：未执行任务不再需要完成
                        state->queue.Drop();
                        state->busy.store(false);
                        break;
                    }
                    if (!state->queue.Pop(job)) {
                        // stop 且队列已空：drain 完成
                        state->busy.store(false);
                        break;
                    }
                }
                try {
                    if (job) {
                        job();
                    }
                    if (callback && !token->readonly.load() && !token->aborted.load()) {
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
        });
    if (!started) {
        Log::Error("异步任务线程启动失败");
    }
}

AsyncJob::~AsyncJob() {
    // 只丢弃并立即返回：drain 由宿主停机流程统一负责
    Abort();
}

void AsyncJob::SubmitRefresh(Job job) {
    if (!job) {
        return;
    }
    if (readonly()) {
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
    if (readonly()) {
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
    worker_.RequestStop();
    state_->cv.notify_all();
}

void AsyncJob::Abort() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stop = true;
        state_->queue.Drop();
        state_->busy.store(false);
    }
    worker_.Abort();
    state_->cv.notify_all();
}

bool AsyncJob::JoinFor(unsigned timeout_ms) {
    return worker_.JoinFor(timeout_ms) == WorkerThread::JoinResult::Joined;
}

bool AsyncJob::CancelAndJoin() {
    RequestStop();
    return JoinFor(2000);
}

bool AsyncJob::readonly() const {
    return worker_.token()->readonly.load();
}

std::shared_ptr<WorkerToken> AsyncJob::token() const {
    return worker_.token();
}

}  // namespace gw
