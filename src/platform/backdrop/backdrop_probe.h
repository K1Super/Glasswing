#pragma once

#include "platform/backdrop/backdrop_stats.h"
#include "platform/runtime/worker_thread.h"

#include <windows.h>

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <memory>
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
// 采样体与 DXGI 资源全部位于共享 State：线程不持 this，分离后只读写共享状态。
class BackdropProbe {
public:
    BackdropProbe();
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

    // 同一表面的最小采样间隔内的请求必须保留为延迟候选：
    // 静默丢弃会让事件驱动采样的最新环境永远落不到窗口上。
    struct DeferredRequest {
        bool has{false};
        ProbeRequest request{};
        uint64_t due_ms{0};
        // 入队时的暂停代际：跨代际的候选必须作废，矩形可能已经变化
        uint64_t epoch{0};
    };

    struct State;

    static void Run(std::shared_ptr<State> state, std::shared_ptr<WorkerToken> token);
    static bool EnsureDuplication(State& state, HMONITOR monitor);
    static ProbeResult Sample(State& state, const ProbeRequest& request);
    static void ResetDuplication(State& state);

    std::shared_ptr<State> state_;
    WorkerThread worker_;
};

}  // namespace gw
