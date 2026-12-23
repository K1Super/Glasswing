#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <utility>

namespace gw {

// 异步任务队列的纯逻辑（无 Win32 依赖，可直接单测）：
// 刷新任务可被最新一次覆盖；命令任务严格先进先出，绝不被合并丢弃。
class JobQueue {
public:
    using Job = std::function<void()>;

    static constexpr std::size_t kMaxCommands = 16;

    void PushRefresh(Job job) {
        refresh_ = std::move(job);
        has_refresh_ = true;
    }

    bool PushCommand(Job job) {
        if (commands_.size() >= kMaxCommands) {
            return false;
        }
        commands_.push_back(std::move(job));
        return true;
    }

    // 命令优先于刷新；返回 false 表示当前无待执行任务。
    bool Pop(Job& job) {
        if (!commands_.empty()) {
            job = std::move(commands_.front());
            commands_.pop_front();
            return true;
        }
        if (has_refresh_) {
            job = std::move(refresh_);
            refresh_ = nullptr;
            has_refresh_ = false;
            return true;
        }
        return false;
    }

    // 丢弃语义：中止时清空全部待执行任务，刷新槽一并作废。
    void Drop() {
        refresh_ = nullptr;
        has_refresh_ = false;
        commands_.clear();
    }

    bool empty() const { return !has_refresh_ && commands_.empty(); }
    bool has_refresh() const { return has_refresh_; }
    std::size_t pending_commands() const { return commands_.size(); }

private:
    Job refresh_;
    bool has_refresh_{false};
    std::deque<Job> commands_;
};

}  // namespace gw
