#include "platform/desktop/shell_environment.h"

#include "base/log.h"
#include "platform/runtime/notify_target.h"

#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>

namespace gw {
namespace {

constexpr uint64_t kMaxAgeMs = 5000;

bool SameRect(const RECT& left, const RECT& right) {
    return left.left == right.left && left.top == right.top && left.right == right.right &&
           left.bottom == right.bottom;
}

bool SameEnvironment(const ShellEnvironment& left, const ShellEnvironment& right) {
    return left.monitor == right.monitor && SameRect(left.monitor_bounds, right.monitor_bounds) &&
           SameRect(left.work, right.work) && left.dpi == right.dpi &&
           left.taskbar.enabled == right.taskbar.enabled &&
           left.taskbar.edge == right.taskbar.edge &&
           SameRect(left.taskbar.rect, right.taskbar.rect) &&
           left.taskbar.thickness == right.taskbar.thickness;
}

ShellEnvironment CollectEnvironment() {
    ShellEnvironment env;
    env.monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(env.monitor, &info)) {
        env.monitor_bounds = info.rcMonitor;
        env.work = info.rcWork;
    } else {
        env.monitor_bounds = GetMonitorRect(env.monitor);
        env.work = env.monitor_bounds;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &env.work, 0);
    }
    env.dpi = GetMonitorDpi(env.monitor);
    env.taskbar = GetAutoHideTaskbar();
    if (env.taskbar.enabled && env.taskbar.thickness > 0 &&
        MonitorFromRect(&env.taskbar.rect, MONITOR_DEFAULTTONULL) == env.monitor) {
        // 自动隐藏时工作区仍是全屏，布局需要预留浮出边缘，避免被任务栏覆盖
        if (env.taskbar.edge == ABE_BOTTOM) {
            env.work.bottom = std::max(env.work.top, env.work.bottom - env.taskbar.thickness);
        } else if (env.taskbar.edge == ABE_TOP) {
            env.work.top = std::min(env.work.bottom, env.work.top + env.taskbar.thickness);
        }
    }
    return env;
}

// 首次异步采集完成前的无阻塞回退：只读进程内即可获取的主屏信息，
// 不调用跨进程 SHAppBarMessage，避免界面线程在几何路径等待外壳进程。
ShellEnvironment FallbackEnvironment() {
    ShellEnvironment env;
    env.monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (GetMonitorInfoW(env.monitor, &info)) {
        env.monitor_bounds = info.rcMonitor;
        env.work = info.rcWork;
    } else {
        env.monitor_bounds = GetMonitorRect(env.monitor);
        env.work = env.monitor_bounds;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &env.work, 0);
    }
    env.dpi = GetMonitorDpi(env.monitor);
    return env;
}

}  // namespace

struct ShellEnvironmentCache::State {
    std::mutex mutex;
    std::condition_variable cv;
    ShellEnvironment env{};
    bool valid{false};
    bool dirty{true};
    bool stop{false};
    bool alive{true};
    bool notify_pending{false};
    // 采集期间出现更新请求（失效或 DPI 提示）时递增，过期采集结果必须丢弃
    uint64_t request_epoch{0};
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    UINT message{0};
};

ShellEnvironmentCache::ShellEnvironmentCache() : state_(std::make_shared<State>()) {}

ShellEnvironmentCache::~ShellEnvironmentCache() {
    Stop();
}

void ShellEnvironmentCache::Start(HWND notify, UINT message) {
    if (!state_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->target->Bind(notify, NotifyTarget::NextGeneration());
        state_->message = message;
        if (worker_.started() || !state_->alive) {
            return;
        }
        state_->stop = false;
        state_->dirty = true;
    }
    auto state = state_;
    if (!worker_.Start([state](std::shared_ptr<WorkerToken> token) {
            RunWorker(state, std::move(token));
        })) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->alive = false;
    }
    state_->cv.notify_all();
}

void ShellEnvironmentCache::Stop() {
    if (!state_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stop = true;
        state_->target->Revoke();
        state_->message = 0;
        state_->alive = false;
    }
    state_->cv.notify_all();
    worker_.RequestStop();
    if (worker_.started() && worker_.JoinFor(500) == WorkerThread::JoinResult::Detached) {
        // 跨进程外壳查询无超时控制：超时分离线程，状态由共享对象保持到线程自然退出。
        Log::Warn("外壳环境采集线程未在预算内退出，已分离");
    }
}

ShellEnvironment ShellEnvironmentCache::Get() const {
    if (!state_) {
        return ShellEnvironment{};
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->valid) {
            return state_->env;
        }
    }
    return FallbackEnvironment();
}

void ShellEnvironmentCache::SetDpiHint(unsigned dpi) {
    if (!state_ || dpi == 0) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->valid) {
            state_->env = FallbackEnvironment();
            state_->valid = true;
        }
        state_->env.dpi = dpi;
        state_->dirty = true;
        ++state_->request_epoch;
    }
    state_->cv.notify_all();
}

void ShellEnvironmentCache::Invalidate() {
    if (!state_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->dirty = true;
        ++state_->request_epoch;
    }
    state_->cv.notify_all();
}

void ShellEnvironmentCache::RunWorker(std::shared_ptr<State> state,
                                      std::shared_ptr<WorkerToken> token) {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    auto next_refresh = std::chrono::steady_clock::now();
    for (;;) {
        uint64_t epoch = 0;
        {
            std::unique_lock<std::mutex> lock(state->mutex);
            if (state->stop || token->stop.load()) {
                break;
            }
            if (!state->dirty) {
                state->cv.wait_until(lock, next_refresh, [&state]() {
                    return state->stop || state->dirty;
                });
            }
            if (state->stop) {
                break;
            }
            state->dirty = false;
            epoch = state->request_epoch;
        }
        const ShellEnvironment fresh = CollectEnvironment();
        bool stale = false;
        bool retry_notify = false;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            if (state->stop) {
                break;
            }
            if (state->request_epoch != epoch) {
                // 采集期间已有新请求：丢弃过期结果并立即重采
                state->dirty = true;
                stale = true;
            } else {
                const bool changed = !state->valid || !SameEnvironment(state->env, fresh);
                if (changed) {
                    state->env = fresh;
                    state->valid = true;
                    if (state->message != 0 && !token->readonly.load()) {
                        state->notify_pending =
                            !state->target->Post(state->message, 0, 0,
                                                 state->target->generation());
                    } else {
                        state->notify_pending = false;
                    }
                } else if (state->notify_pending && state->message != 0 &&
                           !token->readonly.load()) {
                    state->notify_pending =
                        !state->target->Post(state->message, 0, 0,
                                             state->target->generation());
                }
                retry_notify = state->notify_pending;
            }
        }
        if (stale) {
            continue;
        }
        next_refresh = std::chrono::steady_clock::now() +
                       (retry_notify ? std::chrono::milliseconds(200)
                                     : std::chrono::milliseconds(static_cast<long long>(kMaxAgeMs)));
    }
}

}  // namespace gw
