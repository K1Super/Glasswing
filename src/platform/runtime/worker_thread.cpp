#include "platform/runtime/worker_thread.h"

#include "base/log.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace gw {

struct WorkerThread::State {
    std::mutex mutex;
    std::condition_variable done_cv;
    WorkerToken token;
    std::thread thread;
    bool started{false};
    bool done{false};
    bool joined{false};
};

WorkerThread::WorkerThread() : state_(std::make_shared<State>()) {}

WorkerThread::~WorkerThread() {
    Abort();
    JoinFor(0);
}

bool WorkerThread::Start(std::function<void(std::shared_ptr<WorkerToken>)> body) {
    if (!body) {
        return false;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->started) {
        return false;
    }
    state_->started = true;
    std::shared_ptr<State> state = state_;
    std::shared_ptr<WorkerToken> token(state, &state->token);
    try {
        state->thread = std::thread([state, body = std::move(body), token]() mutable {
            try {
                body(token);
            } catch (const std::exception& error) {
                Log::Error(std::string("工作线程异常: ") + error.what());
            } catch (...) {
                Log::Error("工作线程出现未知异常");
            }
            std::lock_guard<std::mutex> done_lock(state->mutex);
            state->done = true;
            state->done_cv.notify_all();
        });
    } catch (...) {
        state_->started = false;
        return false;
    }
    return true;
}

void WorkerThread::RequestStop() {
    state_->token.stop.store(true);
}

void WorkerThread::Abort() {
    state_->token.aborted.store(true);
    state_->token.stop.store(true);
}

WorkerThread::JoinResult WorkerThread::JoinFor(unsigned timeout_ms) {
    std::unique_lock<std::mutex> lock(state_->mutex);
    if (!state_->started) {
        return JoinResult::Joined;
    }
    if (state_->joined) {
        return state_->token.detached.load() ? JoinResult::Detached : JoinResult::Joined;
    }
    const bool finished = state_->done_cv.wait_for(lock, std::chrono::milliseconds(timeout_ms),
                                                   [this]() { return state_->done; });
    if (!finished) {
        // 超时后线程继续运行，令牌与共享状态必须比宿主活得更久。
        state_->joined = true;
        state_->token.detached.store(true);
        state_->token.readonly.store(true);
        if (state_->thread.joinable()) {
            state_->thread.detach();
        }
        return JoinResult::Detached;
    }
    state_->joined = true;
    if (state_->thread.joinable()) {
        lock.unlock();
        state_->thread.join();
    }
    return JoinResult::Joined;
}

void WorkerThread::JoinAll(std::span<WorkerThread*> services, unsigned overall_budget_ms) {
    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(overall_budget_ms);
    for (WorkerThread* service : services) {
        if (service == nullptr) {
            continue;
        }
        const auto now = std::chrono::steady_clock::now();
        const unsigned remaining =
            now >= deadline
                ? 0u
                : static_cast<unsigned>(
                      std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        service->JoinFor(remaining);
    }
}

std::shared_ptr<WorkerToken> WorkerThread::token() const {
    return std::shared_ptr<WorkerToken>(state_, &state_->token);
}

bool WorkerThread::started() const {
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->started;
}

bool WorkerThread::detached() const {
    return state_->token.detached.load();
}

}  // namespace gw
