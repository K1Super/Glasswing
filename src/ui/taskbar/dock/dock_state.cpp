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

// 身份、固定顺序与目标决定布局与稳定键；任何一项变化都必须重建布局。
bool SameLayoutIdentity(const DockApp& left, const DockApp& right) {
    return left.key == right.key && left.target == right.target &&
           left.aumid == right.aumid && left.exe == right.exe &&
           left.pinned == right.pinned && left.pinned_index == right.pinned_index;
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
        if (!SameLayoutIdentity(before, after)) {
            return DockModelChange::Structural;
        }
        // 内容判定走整项等价比较：图标等全部字段都参与，
        // 任何一项真实变化都会落到 ContentOnly，不会被当成无变化丢弃。
        if (!(before == after)) {
            content_changed = true;
        }
    }
    return content_changed ? DockModelChange::ContentOnly : DockModelChange::None;
}

}  // namespace gw
