#include "app/dock_actions.h"

#include "app/app.h"
#include "app/support/lifecycle_support.h"
#include "base/log.h"
#include "base/win_util.h"
#include "platform/runtime/async_job.h"
#include "platform/shell/shortcut.h"

#include <algorithm>

namespace gw {

DockActions::DockActions(AppHostServices& services) : services_(services) {}

DockActions::~DockActions() = default;

void DockActions::CreateJob() {
    action_job_ = std::make_unique<AsyncJob>();
}

void DockActions::DockLaunch(const DockApp& app) {
    if (!action_job_) {
        return;
    }
    const std::wstring target = app.target;
    const std::wstring aumid = app.aumid;
    if (!action_job_->SubmitCommand([target, aumid]() { LaunchPinnedTarget(target, aumid); })) {
        Log::Warn("启动任务被丢弃（队列已满）: " + WideToUtf8(app.name));
    }
}

void DockActions::DockActivate(const DockApp& app) {
    if (app.windows.empty()) {
        DockLaunch(app);
        return;
    }
    HWND foreground = GetForegroundWindow();
    if (foreground != nullptr) {
        foreground = GetAncestor(foreground, GA_ROOT);
    }
    const bool active = std::any_of(app.windows.begin(), app.windows.end(),
                                    [&](const RunningWindow& window) {
                                        return window.hwnd == foreground;
                                    });
    if (active) {
        ShowWindow(foreground, SW_MINIMIZE);
        return;
    }
    app_support::ActivateTopLevelWindow(app.windows.front().hwnd);
}

void DockActions::DockActivateWindow(HWND window) {
    if (window == nullptr || !IsWindow(window)) {
        return;
    }
    // 预览卡片点击已是前台窗口时不重复抢焦点：置顶浮层刚撤下，
    // 再次 SetForegroundWindow 只会带来一次无意义的 z 序抖动
    HWND foreground = GetForegroundWindow();
    if (foreground != nullptr &&
        GetAncestor(foreground, GA_ROOT) == GetAncestor(window, GA_ROOT)) {
        return;
    }
    app_support::ActivateTopLevelWindow(window);
}

void DockActions::DockCloseWindows(const std::vector<RunningWindow>& windows) {
    for (const auto& window : windows) {
        if (IsWindow(window.hwnd)) {
            PostMessageW(window.hwnd, WM_CLOSE, 0, 0);
        }
    }
}

void DockActions::DockReveal(const std::wstring& target) {
    // 与文件页、截图页共用即时投递：不与任何串行任务排队
    if (!RevealPathAsync(target)) {
        Log::Warn("定位任务投递失败: " + WideToUtf8(target));
    }
}

void DockActions::RequestStop() {
    if (action_job_) {
        action_job_->RequestStop();
    }
}

void DockActions::JoinFor(unsigned timeout_ms) {
    if (action_job_) {
        action_job_->JoinFor(timeout_ms);
    }
}

void DockActions::Reset() {
    action_job_.reset();
}

}  // namespace gw
