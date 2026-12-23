#include "platform/backdrop/backdrop_probe.h"

#include "base/log.h"
#include "platform/runtime/notify_target.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <iterator>
#include <mutex>

namespace gw {
namespace {

constexpr int kSampleStride = 4;
constexpr int kMaxPendingRequests = 8;
constexpr int kMaxStoredResults = 8;
constexpr uint64_t kRetryCooldownMs = 30000;
constexpr unsigned kStopBudgetMs = 300;

struct FrameGuard {
    // 持有复制接口的独立引用：采样中途重置复制会话时，ReleaseFrame 仍然有效。
    Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication;
    ~FrameGuard() {
        if (duplication != nullptr) {
            duplication->ReleaseFrame();
        }
    }
};

}  // namespace

struct BackdropProbe::State {
    std::mutex mutex;
    std::condition_variable wake;
    // 后台只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
    UINT message{0};
    std::vector<ProbeRequest> pending;
    std::vector<ProbeResult> results;
    bool running{false};
    bool paused{false};
    // 暂停代际：工作线程据此丢弃在途结果，即使暂停后快速恢复也先释放旧复制会话。
    uint64_t pause_epoch{0};
    // 采集失败后的冷却时间：混合显卡、远程桌面与独占全屏下不反复重试。
    uint64_t retry_after_ms{0};
    // 每个表面的最近采样时刻：工作线程独占访问，用于 500ms 最小间隔。
    uint64_t last_sample_ms[2]{0, 0};
    // 被最小间隔挡下的最新请求（每表面一个），到期后自动并入队列。
    DeferredRequest deferred[2]{};
    DuplicationContext duplication;
};

// 采样体与 DXGI 资源必须随对象创建：Start/Stop 都通过 state_ 加锁，
// 默认构造会留下空指针并在首次 ApplyAppearance 时崩溃。
BackdropProbe::BackdropProbe() : state_(std::make_shared<State>()) {}

BackdropProbe::~BackdropProbe() {
    Stop();
}

void BackdropProbe::Start(HWND notify, UINT message) {
    if (worker_.started()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->target->Bind(notify, NotifyTarget::NextGeneration());
        state_->message = message;
        state_->running = true;
        state_->paused = false;
        state_->pause_epoch = 0;
        state_->pending.clear();
        state_->results.clear();
        state_->last_sample_ms[0] = 0;
        state_->last_sample_ms[1] = 0;
        state_->deferred[0] = DeferredRequest{};
        state_->deferred[1] = DeferredRequest{};
    }
    auto state = state_;
    if (!worker_.Start([state](std::shared_ptr<WorkerToken> token) {
            Run(state, std::move(token));
        })) {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->running = false;
        Log::Warn("环境光采样线程启动失败");
    }
}

void BackdropProbe::Stop() {
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->running) {
            return;
        }
        state_->running = false;
        state_->target->Revoke();
    }
    state_->wake.notify_all();
    worker_.RequestStop();
    // 采样可能卡在 D3D 调用：固定预算内等待，超时后线程只读写共享状态
    if (worker_.started() &&
        worker_.JoinFor(kStopBudgetMs) == WorkerThread::JoinResult::Detached) {
        Log::Warn("环境光采样线程未在预算内退出，已分离");
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->paused = false;
    state_->pending.clear();
    state_->results.clear();
    state_->deferred[0] = DeferredRequest{};
    state_->deferred[1] = DeferredRequest{};
}

void BackdropProbe::SetPaused(bool paused) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (state_->paused != paused) {
            state_->paused = paused;
            ++state_->pause_epoch;
            changed = true;
        }
        if (paused) {
            state_->pending.clear();
            state_->results.clear();
            state_->deferred[0] = DeferredRequest{};
            state_->deferred[1] = DeferredRequest{};
        }
    }
    if (changed || paused) {
        state_->wake.notify_all();
    }
}

void BackdropProbe::Request(std::vector<ProbeRequest> requests) {
    if (requests.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        if (!state_->running || state_->paused) {
            return;
        }
        for (auto& request : requests) {
            // 同一表面只保留最新矩形：事件密集时不会让重复请求占满队列并挤掉另一表面。
            const auto existing = std::find_if(
                state_->pending.begin(), state_->pending.end(),
                [&request](const ProbeRequest& item) {
                    return item.surface == request.surface;
                });
            if (existing != state_->pending.end()) {
                *existing = std::move(request);
            } else {
                state_->pending.push_back(std::move(request));
            }
        }
        if (state_->pending.size() > static_cast<size_t>(kMaxPendingRequests)) {
            state_->pending.erase(state_->pending.begin(),
                                  state_->pending.end() - kMaxPendingRequests);
        }
    }
    state_->wake.notify_all();
}

std::vector<ProbeResult> BackdropProbe::TakeResults() {
    std::lock_guard<std::mutex> lock(state_->mutex);
    std::vector<ProbeResult> results;
    results.swap(state_->results);
    return results;
}

void BackdropProbe::Run(std::shared_ptr<State> state,
                        std::shared_ptr<WorkerToken> token) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    uint64_t local_pause_epoch = 0;
    for (;;) {
        std::vector<ProbeRequest> batch;
        uint64_t batch_epoch = 0;
        {
            std::unique_lock<std::mutex> lock(state->mutex);
            for (;;) {
                if (!state->running || token->stop.load()) {
                    lock.unlock();
                    ResetDuplication(*state);
                    CoUninitialize();
                    return;
                }
                if (state->pause_epoch != local_pause_epoch) {
                    // 暂停（或暂停后快速恢复）会推进代际：由工作线程释放旧复制会话并重置采样冷却。
                    local_pause_epoch = state->pause_epoch;
                    lock.unlock();
                    ResetDuplication(*state);
                    lock.lock();
                    state->last_sample_ms[0] = 0;
                    state->last_sample_ms[1] = 0;
                    state->retry_after_ms = 0;
                    state->deferred[0] = DeferredRequest{};
                    state->deferred[1] = DeferredRequest{};
                    continue;
                }
                if (state->paused) {
                    state->wake.wait(lock, [&state]() {
                        return !state->running || !state->paused || !state->pending.empty();
                    });
                    continue;
                }
                // 到期候选先并入队列：必须在“队列为空”的等待分支之前结算，
                // 否则到期后队列仍为空会进入无等待重试。
                const uint64_t promote_now = GetTickCount64();
                for (DeferredRequest& item : state->deferred) {
                    if (!item.has) {
                        continue;
                    }
                    if (item.epoch != state->pause_epoch) {
                        // 暂停代际已变化：旧矩形的候选直接作废
                        item.has = false;
                        continue;
                    }
                    if (promote_now < item.due_ms) {
                        continue;
                    }
                    item.has = false;
                    const auto existing = std::find_if(
                        state->pending.begin(), state->pending.end(),
                        [&item](const ProbeRequest& entry) {
                            return entry.surface == item.request.surface;
                        });
                    if (existing != state->pending.end()) {
                        *existing = item.request;
                    } else {
                        state->pending.push_back(item.request);
                    }
                }
                if (state->pending.empty()) {
                    // 延迟候选取最早到期时刻作为一次有界等待：
                    // 到期后必须醒来并入队，不能依赖下一次外部请求唤醒。
                    const uint64_t wait_now = GetTickCount64();
                    uint64_t due = 0;
                    for (const DeferredRequest& item : state->deferred) {
                        if (!item.has) {
                            continue;
                        }
                        due = due == 0 ? item.due_ms : std::min(due, item.due_ms);
                    }
                    if (due == 0) {
                        state->wake.wait(lock, [&state]() {
                            return !state->running || state->paused || !state->pending.empty();
                        });
                    } else if (due > wait_now) {
                        state->wake.wait_until(
                            lock,
                            std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(due - wait_now),
                            [&state]() {
                                return !state->running || state->paused ||
                                       !state->pending.empty();
                            });
                    }
                    continue;
                }
                batch.swap(state->pending);
                batch_epoch = state->pause_epoch;
                break;
            }
        }
        std::vector<ProbeResult> results;
        results.reserve(batch.size());
        bool aborted = false;
        const uint64_t now = GetTickCount64();
        for (const auto& request : batch) {
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (!state->running || state->paused || state->pause_epoch != batch_epoch) {
                    aborted = true;
                    break;
                }
            }
            const int index =
                request.surface == ProbeSurface::Dock ? 0 : 1;
            // 同一表面最小采样间隔 500ms：事件密集时只保留最新请求作为延迟候选，
            // 到期后自动补采，不能让这次环境变化被静默丢掉。
            if (state->last_sample_ms[index] != 0 && now - state->last_sample_ms[index] < 500) {
                // 延迟候选由暂停/停止清理，写入必须与清理同一把锁
                std::lock_guard<std::mutex> lock(state->mutex);
                DeferredRequest& slot = state->deferred[index];
                slot.has = true;
                slot.request = request;
                slot.due_ms = state->last_sample_ms[index] + 500;
                slot.epoch = batch_epoch;
                continue;
            }
            state->last_sample_ms[index] = now;
            results.push_back(Sample(*state, request));
        }
        if (aborted || token->readonly.load()) {
            results.clear();
        }
        if (results.empty()) {
            continue;
        }
        bool post = false;
        {
            std::lock_guard<std::mutex> lock(state->mutex);
            // 暂停期间产生的结果不得进入队列或投递。
            if (state->running && !state->paused && state->pause_epoch == batch_epoch &&
                !token->readonly.load()) {
                for (auto& result : results) {
                    state->results.push_back(result);
                }
                if (state->results.size() > static_cast<size_t>(kMaxStoredResults)) {
                    state->results.erase(state->results.begin(),
                                         state->results.end() - kMaxStoredResults);
                }
                post = state->message != 0;
            }
        }
        if (post) {
            // 投递与状态读取共用通知目标：撤销后天然失败
            state->target->Post(state->message, 0, 0, state->target->generation());
        }
    }
}

bool BackdropProbe::EnsureDuplication(State& state, HMONITOR monitor) {
    if (state.duplication.duplication != nullptr && state.duplication.monitor == monitor) {
        return true;
    }
    const uint64_t now = GetTickCount64();
    if (now < state.retry_after_ms) {
        return false;
    }
    ResetDuplication(state);

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) {
        state.retry_after_ms = now + kRetryCooldownMs;
        return false;
    }
    for (UINT adapter_index = 0;; ++adapter_index) {
        Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
        if (factory->EnumAdapters1(adapter_index, &adapter) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        if (!adapter) {
            continue;
        }
        for (UINT output_index = 0;; ++output_index) {
            Microsoft::WRL::ComPtr<IDXGIOutput> output;
            if (adapter->EnumOutputs(output_index, &output) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            DXGI_OUTPUT_DESC description{};
            if (!output || FAILED(output->GetDesc(&description))) {
                continue;
            }
            if (description.Monitor != monitor || description.AttachedToDesktop == FALSE) {
                continue;
            }
            Microsoft::WRL::ComPtr<IDXGIOutput1> output1;
            if (FAILED(output.As(&output1)) || !output1) {
                continue;
            }
            const D3D_FEATURE_LEVEL levels[] = {
                D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
            Microsoft::WRL::ComPtr<ID3D11Device> device;
            Microsoft::WRL::ComPtr<ID3D11DeviceContext> context;
            D3D_FEATURE_LEVEL level{};
            if (FAILED(D3D11CreateDevice(
                    adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                    D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                    static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, &device,
                    &level, &context)) ||
                !device || !context) {
                continue;
            }
            Microsoft::WRL::ComPtr<IDXGIOutputDuplication> duplication;
            if (FAILED(output1->DuplicateOutput(device.Get(), &duplication)) ||
                !duplication) {
                continue;
            }
            state.duplication.monitor = monitor;
            state.duplication.output_rect = description.DesktopCoordinates;
            state.duplication.device = device;
            state.duplication.context = context;
            state.duplication.duplication = duplication;
            return true;
        }
    }
    state.retry_after_ms = now + kRetryCooldownMs;
    return false;
}

ProbeResult BackdropProbe::Sample(State& state, const ProbeRequest& request) {
    ProbeResult result;
    result.surface = request.surface;
    const HMONITOR monitor = MonitorFromRect(&request.rect, MONITOR_DEFAULTTONEAREST);
    if (state.duplication.duplication != nullptr && state.duplication.monitor != monitor) {
        // 窗口跨屏后必须换到目标输出，否则采样矩形会落在旧输出的坐标系外。
        ResetDuplication(state);
    }
    if (!EnsureDuplication(state, monitor)) {
        return result;
    }

    DXGI_OUTDUPL_FRAME_INFO frame_info{};
    Microsoft::WRL::ComPtr<IDXGIResource> resource;
    const HRESULT acquired =
        state.duplication.duplication->AcquireNextFrame(0, &frame_info, &resource);
    if (acquired == DXGI_ERROR_WAIT_TIMEOUT) {
        // 桌面没有新帧：静态桌面的正常状态，保留应用层上一次有效样本。
        result.status = ProbeStatus::Timeout;
        return result;
    }
    if (FAILED(acquired) || !resource) {
        // 除超时外的取帧失败都可能是设备/会话级问题：重建下一次请求的复制会话。
        ResetDuplication(state);
        state.retry_after_ms = GetTickCount64() + 5000;
        return result;
    }
    FrameGuard guard{state.duplication.duplication};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> frame;
    if (FAILED(resource.As(&frame)) || !frame) {
        return result;
    }
    D3D11_TEXTURE2D_DESC description{};
    frame->GetDesc(&description);

    RECT monitor_rect{};
    MONITORINFO monitor_info{};
    monitor_info.cbSize = sizeof(monitor_info);
    if (!GetMonitorInfoW(state.duplication.monitor, &monitor_info)) {
        return result;
    }
    monitor_rect = monitor_info.rcMonitor;

    const int ring = std::max(0, request.ring_px);
    const LONG left = std::max({request.rect.left - ring, state.duplication.output_rect.left,
                                monitor_rect.left});
    const LONG top = std::max({request.rect.top - ring, state.duplication.output_rect.top,
                               monitor_rect.top});
    const LONG right = std::min({request.rect.right + ring, state.duplication.output_rect.right,
                                 monitor_rect.right});
    const LONG bottom = std::min({request.rect.bottom + ring,
                                  state.duplication.output_rect.bottom, monitor_rect.bottom});
    if (right - left < 4 || bottom - top < 4) {
        return result;
    }
    const int width = static_cast<int>(right - left);
    const int height = static_cast<int>(bottom - top);
    if (width > static_cast<int>(description.Width) ||
        height > static_cast<int>(description.Height)) {
        return result;
    }

    const bool fp16 = description.Format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    if (!fp16 && description.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        return result;
    }

    if (!state.duplication.staging || width > state.duplication.staging_width ||
        height > state.duplication.staging_height ||
        description.Format != state.duplication.staging_format) {
        state.duplication.staging.Reset();
        D3D11_TEXTURE2D_DESC staging{};
        staging.Width = static_cast<UINT>(width);
        staging.Height = static_cast<UINT>(height);
        staging.MipLevels = 1;
        staging.ArraySize = 1;
        staging.Format = description.Format;
        staging.SampleDesc.Count = 1;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(state.duplication.device->CreateTexture2D(
                &staging, nullptr, &state.duplication.staging)) ||
            !state.duplication.staging) {
            // 设备移除或资源失败：丢弃会话并冷却，避免在失效设备上反复采样。
            ResetDuplication(state);
            state.retry_after_ms = GetTickCount64() + 5000;
            return result;
        }
        state.duplication.staging_width = width;
        state.duplication.staging_height = height;
        state.duplication.staging_format = description.Format;
    }

    D3D11_BOX box{};
    box.left = static_cast<UINT>(left - state.duplication.output_rect.left);
    box.top = static_cast<UINT>(top - state.duplication.output_rect.top);
    box.front = 0;
    box.right = box.left + static_cast<UINT>(width);
    box.bottom = box.top + static_cast<UINT>(height);
    box.back = 1;
    state.duplication.context->CopySubresourceRegion(
        state.duplication.staging.Get(), 0, 0, 0, 0, frame.Get(), 0, &box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(state.duplication.context->Map(state.duplication.staging.Get(), 0,
                                              D3D11_MAP_READ, 0, &mapped)) ||
        mapped.pData == nullptr) {
        // 映射失败常见于设备移除：FrameGuard 持有独立引用，先释放会话再返回。
        ResetDuplication(state);
        state.retry_after_ms = GetTickCount64() + 5000;
        return result;
    }
    std::vector<PixelRect> excluded;
    excluded.push_back(PixelRect{
        static_cast<int>(request.rect.left - left),
        static_cast<int>(request.rect.top - top),
        static_cast<int>(request.rect.right - left),
        static_cast<int>(request.rect.bottom - top)});
    result.stats = ComputeLuminanceStats(
        static_cast<const std::uint8_t*>(mapped.pData), width, height,
        static_cast<int>(mapped.RowPitch), fp16 ? 8 : 4, fp16, excluded, kSampleStride);
    state.duplication.context->Unmap(state.duplication.staging.Get(), 0);
    result.status = result.stats.valid ? ProbeStatus::Ok : ProbeStatus::Unavailable;
    return result;
}

void BackdropProbe::ResetDuplication(State& state) {
    state.duplication.staging.Reset();
    state.duplication.duplication.Reset();
    state.duplication.context.Reset();
    state.duplication.device.Reset();
    state.duplication.monitor = nullptr;
    state.duplication.output_rect = RECT{};
    state.duplication.staging_width = 0;
    state.duplication.staging_height = 0;
    state.duplication.staging_format = DXGI_FORMAT_UNKNOWN;
}

}  // namespace gw
