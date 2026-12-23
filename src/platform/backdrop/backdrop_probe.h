#pragma once

#include "platform/backdrop/backdrop_stats.h"

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

namespace gw {

enum class ProbeSurface { Dock, Island };

enum class ProbeStatus { Ok, Timeout, Unavailable };

struct ProbeRequest {
    ProbeSurface surface{ProbeSurface::Dock};
    // 窗口完整屏幕矩形；采样时向外扩出 ring_px，作为环境光读取带。
    RECT rect{};
    int ring_px{10};
};

struct ProbeResult {
    ProbeSurface surface{ProbeSurface::Dock};
    // 结果分类：超时表示桌面没有新帧（良性，保留上一次样本），
    // 只有不可用才代表设备/会话级失败，允许触发失效重置。
    ProbeStatus status{ProbeStatus::Unavailable};
    LuminanceStats stats;
};

// 环境光探针：DDA 工作线程只读取本应用窗口外沿环带，其余像素不复制、不落盘。
// UI 线程只提交矩形并消费统计结果，任何采集失败都退化为无效样本。
class BackdropProbe {
public:
    BackdropProbe() = default;
    ~BackdropProbe();

    BackdropProbe(const BackdropProbe&) = delete;
    BackdropProbe& operator=(const BackdropProbe&) = delete;

    void Start(HWND notify, UINT message);
    void Stop();
    void Request(std::vector<ProbeRequest> requests);
    std::vector<ProbeResult> TakeResults();
    // 暂停期间忽略请求、清空排队与结果，工作线程释放复制会话并停止空闲唤醒；
    // 仅锁内改标志、清有界容器并唤醒，不触碰设备资源。
    void SetPaused(bool paused);

private:
    struct DuplicationContext {
        HMONITOR monitor{nullptr};
        RECT output_rect{};
        Microsoft::WRL::ComPtr<ID3D11Device> device;
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
        Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> staging;
        int staging_width{0};
        int staging_height{0};
        DXGI_FORMAT staging_format{DXGI_FORMAT_UNKNOWN};
    };

    void Run();
    bool EnsureDuplication(HMONITOR monitor);
    ProbeResult Sample(const ProbeRequest& request);
    void ResetDuplication();
    // 同一表面的最小采样间隔内的请求必须保留为延迟候选：
    // 静默丢弃会让事件驱动采样的最新环境永远落不到窗口上。
    struct DeferredRequest {
        bool has{false};
        ProbeRequest request{};
        uint64_t due_ms{0};
        // 入队时的暂停代际：跨代际的候选必须作废，矩形可能已经变化
        uint64_t epoch{0};
    };

    HWND notify_{nullptr};
    UINT message_{0};
    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    std::vector<ProbeRequest> pending_;
    std::vector<ProbeResult> results_;
    bool running_{false};
    bool paused_{false};
    // 暂停代际：工作线程据此丢弃在途结果，即使暂停后快速恢复也先释放旧复制会话。
    uint64_t pause_epoch_{0};
    // 采集失败后的冷却时间：混合显卡、远程桌面与独占全屏下不反复重试。
    uint64_t retry_after_ms_{0};
    // 每个表面的最近采样时刻：工作线程独占访问，用于 500ms 最小间隔。
    uint64_t last_sample_ms_[2]{0, 0};
    // 被最小间隔挡下的最新请求（每表面一个），到期后自动并入队列。
    DeferredRequest deferred_[2]{};
    DuplicationContext duplication_{};
};

}  // namespace gw
