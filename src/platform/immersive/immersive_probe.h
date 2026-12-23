#pragma once

// 沉浸场景探测器：独立工作线程采集系统通知状态与前台窗口几何，
// 通过不可变快照向界面线程发布判定；所有系统查询与事件钩子都在工作线程执行。
#include "platform/runtime/worker_thread.h"

#include <windows.h>

#include <cstdint>
#include <memory>

namespace gw {

struct ImmersiveSnapshot {
    bool settled{false};
    bool suppressed{false};
    uint32_t reasons{0};
    uint32_t quns_raw{0};
    bool foreground_fullscreen{false};
    // 每次采样实时判定，不受原因位冻结与演示模式影响；中性证据沿用上次值。
    bool session_occluding{false};
    // 本次快照的中性来源，仅用于边沿日志与问题定位。
    bool switch_session{false};
    bool session_restore{false};
    uint64_t generation{0};
    uint64_t revision{0};
};

class ImmersiveProbe {
public:
    ImmersiveProbe(HWND notify, UINT changed_message);
    ~ImmersiveProbe();

    ImmersiveProbe(const ImmersiveProbe&) = delete;
    ImmersiveProbe& operator=(const ImmersiveProbe&) = delete;

    // 启动工作线程；生命周期内可重复调用。
    void Start();
    // 异步切换启用态：锁内更新代际并唤醒线程，立即返回；停用时由工作线程注销钩子并无限等待。
    // 探针异常终止后保持终态快照且不重启线程。
    void SetActive(bool active);
    // 唤醒线程立即采样；与已有事件合并。
    void Request();
    // 显示配置变化：重置退出保持计时并请求采样。
    void RequestRestartHold();
    ImmersiveSnapshot Current() const;
    // 同锁清空通知目标与存活标记；返回后不再产生新的消息投递。
    void DetachNotify();
    void RequestStop();
    // 有界等待线程退出；超时分离，线程只持有共享状态并自行收尾。
    bool JoinFor(unsigned timeout_ms);

private:
    struct State;
    static void RunWorker(std::shared_ptr<State> state, std::shared_ptr<WorkerToken> token);
    static void PublishTerminal(std::shared_ptr<State> state, bool failed,
                                const std::shared_ptr<WorkerToken>& token = {});

    std::shared_ptr<State> state_;
    WorkerThread worker_;
};

}  // namespace gw
