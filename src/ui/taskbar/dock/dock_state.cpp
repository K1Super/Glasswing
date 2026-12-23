// 任务栏状态辅助：宿主动作队列结算与浮层仲裁的纯逻辑实现。
#include "ui/taskbar/dock/dock_state.h"

namespace gw {

void DockCommandQueue::Drain() {
    std::deque<std::function<void()>> batch;
    batch.swap(commands_);
    for (auto& command : batch) {
        if (command) {
            command();
        }
    }
}

namespace {

bool SameWindows(const std::vector<RunningWindow>& left, const std::vector<RunningWindow>& right) {
    if (left.size() != right.size()) {
        return false;
    }
    for (size_t i = 0; i < left.size(); ++i) {
        if (left[i].hwnd != right[i].hwnd || left[i].title != right[i].title) {
            return false;
        }
    }
    return true;
}

}  // namespace

DockModelChange ClassifyDockModelChange(const DockModel& previous, const DockModel& next) {
    if (previous.pinned_count != next.pinned_count ||
        previous.running_count != next.running_count ||
        previous.apps.size() != next.apps.size()) {
        return DockModelChange::Structural;
    }
    bool content_changed = false;
    for (size_t i = 0; i < previous.apps.size(); ++i) {
        const DockApp& before = previous.apps[i];
        const DockApp& after = next.apps[i];
        // 身份、固定顺序与目标决定布局与稳定键；任何一项变化都必须重建
        if (before.key != after.key || before.target != after.target ||
            before.aumid != after.aumid || before.exe != after.exe ||
            before.pinned != after.pinned || before.pinned_index != after.pinned_index) {
            return DockModelChange::Structural;
        }
        if (before.name != after.name || before.running != after.running ||
            before.active != after.active || !SameWindows(before.windows, after.windows)) {
            content_changed = true;
        }
    }
    return content_changed ? DockModelChange::ContentOnly : DockModelChange::None;
}

}  // namespace gw
