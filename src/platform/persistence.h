#pragma once

#include <memory>
#include <string>
#include <vector>

namespace gw {

// 持久化写入调度：界面线程只提交快照，同一路径只保留最新一份，
// 由专用工作线程串行落盘。刷盘等待永远不发生在消息循环内。
class Persistence {
public:
    Persistence();
    ~Persistence();

    Persistence(const Persistence&) = delete;
    Persistence& operator=(const Persistence&) = delete;

    // 同一路径的多次提交合并为最后一次快照，避免高频交互堆积写任务
    void Queue(const std::wstring& path, std::vector<std::wstring> lines);
    // 退出前收尾：停止工作线程后同步写完剩余快照
    void Flush();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace gw
