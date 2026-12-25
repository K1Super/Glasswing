#pragma once

#include "app/host_services.h"

// 图标服务：视口需要的图标统一排队提取，失败按指数退避重试，就绪后回投重建。
#include <windows.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace gw {

class AsyncJob;
class NotifyTarget;

// 视口对一枚图标的提取需求：缓存键由 IconKey(source, aumid, size) 唯一确定，
// 需求来源与视口读取缓存时使用的键必须完全一致，否则提取成功也读不到。
struct IconNeed {
    std::wstring source;
    std::wstring aumid;
    int size{0};
};

// 失败后的重新提取间隔：首次失败 2 秒起逐次翻倍，封顶 60 秒。
// failures 为累计失败次数，0 表示尚未失败。
std::uint64_t IconRetryDelayMs(int failures);

// 单个图标需求的重试状态：只做判定，不提交任务，便于独立验证语义。
// 只有真实提取失败才抬高退避；队列背压只是推迟到下一轮，不污染失败曲线。
struct IconRetryState {
    int failures{0};
    std::uint64_t next_due_ms{0};

    bool Due(std::uint64_t now_ms) const { return now_ms >= next_due_ms; }
    void OnSucceeded();
    void OnExtractionFailed(std::uint64_t now_ms);
    void OnDeferred(std::uint64_t now_ms);
};

class IconService {
public:
    explicit IconService(AppHostServices& services);
    ~IconService();

    IconService(const IconService&) = delete;
    IconService& operator=(const IconService&) = delete;

    void CreateJob(HWND host);
    // 以视口当前需要为准整体替换追踪集合：模型变化即重新对齐，不累积历史条目，
    // 同时保留同一键的在途与退避状态，模型频繁重建不会重置重试节奏。
    void SyncDockNeeds(const std::vector<IconNeed>& needs);
    // 文件图标只登记需求与活跃时间：真正提交由退避状态机决定，
    // 调用方重复请求不会直接形成入队风暴。
    void QueueFileIcon(const std::wstring& path, int size);
    // 由既有秒级轮询驱动：结算在途提取，按退避重新提交仍缺失的图标。
    void Tick(std::uint64_t now_ms);
    void OnImagesReady();
    void RequestStop();
    void JoinFor(unsigned timeout_ms);
    void Reset();

private:
    // 单次提取的在途状态：工作线程只写结果，界面线程据此结算，
    // 不依赖完成消息与具体命令的对应关系，也不会把仍在执行的键误判为失败。
    struct Attempt {
        std::atomic<bool> done{false};
        std::atomic<bool> succeeded{false};
    };

    struct Tracked {
        std::wstring source;
        std::wstring aumid;
        int size{0};
        // 文件图标最近一次被请求的时间：暂存条目移走后不再刷新，据此淘汰过期记录
        std::uint64_t last_request_ms{0};
        IconRetryState retry;
        std::shared_ptr<Attempt> attempt;
    };

    void Submit(Tracked& tracked, const std::wstring& key, std::uint64_t now_ms);
    void Pump(std::uint64_t now_ms);
    void PumpNeeds(std::map<std::wstring, Tracked>& needs, std::uint64_t now_ms);
    void TrimFileNeeds(std::uint64_t now_ms);

    AppHostServices& services_;
    std::unique_ptr<AsyncJob> icon_job_;
    // 图标就绪通知只持有通知目标：服务停止后不再向旧窗口投递
    std::shared_ptr<NotifyTarget> icon_target_;
    // 任务栏需求：键即缓存键，集合规模与任务栏条目数同级
    std::map<std::wstring, Tracked> tracked_;
    // 文件图标需求：键即缓存键，集合规模由暂存条目数与容量上限共同约束
    std::map<std::wstring, Tracked> file_tracked_;
};

}  // namespace gw
