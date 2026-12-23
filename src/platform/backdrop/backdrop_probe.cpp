#include "platform/backdrop/backdrop_probe.h"

#include <algorithm>
#include <chrono>
#include <iterator>

namespace gw {
namespace {

constexpr int kSampleStride = 4;
constexpr int kMaxPendingRequests = 8;
constexpr int kMaxStoredResults = 8;
constexpr uint64_t kRetryCooldownMs = 30000;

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

BackdropProbe::~BackdropProbe() {
    Stop();
}

void BackdropProbe::Start(HWND notify, UINT message) {
    if (thread_.joinable()) {
        return;
    }
    notify_ = notify;
    message_ = message;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        running_ = true;
        paused_ = false;
        pause_epoch_ = 0;
        pending_.clear();
        results_.clear();
        last_sample_ms_[0] = 0;
        last_sample_ms_[1] = 0;
        deferred_[0] = DeferredRequest{};
        deferred_[1] = DeferredRequest{};
    }
    thread_ = std::thread(&BackdropProbe::Run, this);
}

void BackdropProbe::Stop() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_) {
            return;
        }
        running_ = false;
    }
    wake_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    paused_ = false;
    pending_.clear();
    results_.clear();
    deferred_[0] = DeferredRequest{};
    deferred_[1] = DeferredRequest{};
}

void BackdropProbe::SetPaused(bool paused) {
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (paused_ != paused) {
            paused_ = paused;
            ++pause_epoch_;
            changed = true;
        }
        if (paused) {
            pending_.clear();
            results_.clear();
            deferred_[0] = DeferredRequest{};
            deferred_[1] = DeferredRequest{};
        }
    }
    if (changed || paused) {
        wake_.notify_all();
    }
}

void BackdropProbe::Request(std::vector<ProbeRequest> requests) {
    if (requests.empty()) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!running_ || paused_) {
            return;
        }
        for (auto& request : requests) {
            // 同一表面只保留最新矩形：事件密集时不会让重复请求占满队列并挤掉另一表面。
            const auto existing = std::find_if(
                pending_.begin(), pending_.end(), [&request](const ProbeRequest& item) {
                    return item.surface == request.surface;
                });
            if (existing != pending_.end()) {
                *existing = std::move(request);
            } else {
                pending_.push_back(std::move(request));
            }
        }
        if (pending_.size() > static_cast<size_t>(kMaxPendingRequests)) {
            pending_.erase(pending_.begin(),
                           pending_.end() - kMaxPendingRequests);
        }
    }
    wake_.notify_all();
}

std::vector<ProbeResult> BackdropProbe::TakeResults() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<ProbeResult> results;
    results.swap(results_);
    return results;
}

void BackdropProbe::Run() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    uint64_t local_pause_epoch = 0;
    for (;;) {
        std::vector<ProbeRequest> batch;
        uint64_t batch_epoch = 0;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            for (;;) {
                if (!running_) {
                    lock.unlock();
                    ResetDuplication();
                    CoUninitialize();
                    return;
                }
                if (pause_epoch_ != local_pause_epoch) {
                    // 暂停（或暂停后快速恢复）会推进代际：由工作线程释放旧复制会话并重置采样冷却。
                    local_pause_epoch = pause_epoch_;
                    lock.unlock();
                    ResetDuplication();
                    lock.lock();
                    last_sample_ms_[0] = 0;
                    last_sample_ms_[1] = 0;
                    retry_after_ms_ = 0;
                    deferred_[0] = DeferredRequest{};
                    deferred_[1] = DeferredRequest{};
                    continue;
                }
                if (paused_) {
                    wake_.wait(lock, [this]() {
                        return !running_ || !paused_ || !pending_.empty();
                    });
                    continue;
                }
                // 到期候选先并入队列：必须在“队列为空”的等待分支之前结算，
                // 否则到期后队列仍为空会进入无等待重试。
                const uint64_t promote_now = GetTickCount64();
                for (DeferredRequest& item : deferred_) {
                    if (!item.has) {
                        continue;
                    }
                    if (item.epoch != pause_epoch_) {
                        // 暂停代际已变化：旧矩形的候选直接作废
                        item.has = false;
                        continue;
                    }
                    if (promote_now < item.due_ms) {
                        continue;
                    }
                    item.has = false;
                    const auto existing = std::find_if(
                        pending_.begin(), pending_.end(),
                        [&item](const ProbeRequest& entry) {
                            return entry.surface == item.request.surface;
                        });
                    if (existing != pending_.end()) {
                        *existing = item.request;
                    } else {
                        pending_.push_back(item.request);
                    }
                }
                if (pending_.empty()) {
                    // 延迟候选取最早到期时刻作为一次有界等待：
                    // 到期后必须醒来并入队，不能依赖下一次外部请求唤醒。
                    const uint64_t wait_now = GetTickCount64();
                    uint64_t due = 0;
                    for (const DeferredRequest& item : deferred_) {
                        if (!item.has) {
                            continue;
                        }
                        due = due == 0 ? item.due_ms : std::min(due, item.due_ms);
                    }
                    if (due == 0) {
                        wake_.wait(lock, [this]() {
                            return !running_ || paused_ || !pending_.empty();
                        });
                    } else if (due > wait_now) {
                        wake_.wait_until(
                            lock,
                            std::chrono::steady_clock::now() +
                                std::chrono::milliseconds(due - wait_now),
                            [this]() {
                                return !running_ || paused_ || !pending_.empty();
                            });
                    }
                    continue;
                }
                batch.swap(pending_);
                batch_epoch = pause_epoch_;
                break;
            }
        }
        std::vector<ProbeResult> results;
        results.reserve(batch.size());
        bool aborted = false;
        const uint64_t now = GetTickCount64();
        for (const auto& request : batch) {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (!running_ || paused_ || pause_epoch_ != batch_epoch) {
                    aborted = true;
                    break;
                }
            }
            const int index =
                request.surface == ProbeSurface::Dock ? 0 : 1;
            // 同一表面最小采样间隔 500ms：事件密集时只保留最新请求作为延迟候选，
            // 到期后自动补采，不能让这次环境变化被静默丢掉。
            if (last_sample_ms_[index] != 0 && now - last_sample_ms_[index] < 500) {
                // 延迟候选由暂停/停止清理，写入必须与清理同一把锁
                std::lock_guard<std::mutex> lock(mutex_);
                DeferredRequest& slot = deferred_[index];
                slot.has = true;
                slot.request = request;
                slot.due_ms = last_sample_ms_[index] + 500;
                slot.epoch = batch_epoch;
                continue;
            }
            last_sample_ms_[index] = now;
            results.push_back(Sample(request));
        }
        if (aborted) {
            results.clear();
        }
        if (results.empty()) {
            continue;
        }
        HWND notify = nullptr;
        UINT message = 0;
        bool post = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            // 暂停期间产生的结果不得进入队列或投递。
            if (running_ && !paused_ && pause_epoch_ == batch_epoch) {
                for (auto& result : results) {
                    results_.push_back(result);
                }
                if (results_.size() > static_cast<size_t>(kMaxStoredResults)) {
                    results_.erase(results_.begin(), results_.end() - kMaxStoredResults);
                }
                notify = notify_;
                message = message_;
                post = notify != nullptr && message != 0;
            }
        }
        if (post) {
            PostMessageW(notify, message, 0, 0);
        }
    }
}

bool BackdropProbe::EnsureDuplication(HMONITOR monitor) {
    if (duplication_.duplication != nullptr && duplication_.monitor == monitor) {
        return true;
    }
    const uint64_t now = GetTickCount64();
    if (now < retry_after_ms_) {
        return false;
    }
    ResetDuplication();

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory))) || !factory) {
        retry_after_ms_ = now + kRetryCooldownMs;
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
            duplication_.monitor = monitor;
            duplication_.output_rect = description.DesktopCoordinates;
            duplication_.device = device;
            duplication_.context = context;
            duplication_.duplication = duplication;
            return true;
        }
    }
    retry_after_ms_ = now + kRetryCooldownMs;
    return false;
}

ProbeResult BackdropProbe::Sample(const ProbeRequest& request) {
    ProbeResult result;
    result.surface = request.surface;
    const HMONITOR monitor = MonitorFromRect(&request.rect, MONITOR_DEFAULTTONEAREST);
    if (duplication_.duplication != nullptr && duplication_.monitor != monitor) {
        // 窗口跨屏后必须换到目标输出，否则采样矩形会落在旧输出的坐标系外。
        ResetDuplication();
    }
    if (!EnsureDuplication(monitor)) {
        return result;
    }

    DXGI_OUTDUPL_FRAME_INFO frame_info{};
    Microsoft::WRL::ComPtr<IDXGIResource> resource;
    const HRESULT acquired =
        duplication_.duplication->AcquireNextFrame(0, &frame_info, &resource);
    if (acquired == DXGI_ERROR_WAIT_TIMEOUT) {
        // 桌面没有新帧：静态桌面的正常状态，保留应用层上一次有效样本。
        result.status = ProbeStatus::Timeout;
        return result;
    }
    if (FAILED(acquired) || !resource) {
        // 除超时外的取帧失败都可能是设备/会话级问题：重建下一次请求的复制会话。
        ResetDuplication();
        retry_after_ms_ = GetTickCount64() + 5000;
        return result;
    }
    FrameGuard guard{duplication_.duplication};
    Microsoft::WRL::ComPtr<ID3D11Texture2D> frame;
    if (FAILED(resource.As(&frame)) || !frame) {
        return result;
    }
    D3D11_TEXTURE2D_DESC description{};
    frame->GetDesc(&description);

    RECT monitor_rect{};
    MONITORINFO monitor_info{};
    monitor_info.cbSize = sizeof(monitor_info);
    if (!GetMonitorInfoW(duplication_.monitor, &monitor_info)) {
        return result;
    }
    monitor_rect = monitor_info.rcMonitor;

    const int ring = std::max(0, request.ring_px);
    const LONG left = std::max({request.rect.left - ring, duplication_.output_rect.left,
                                monitor_rect.left});
    const LONG top = std::max({request.rect.top - ring, duplication_.output_rect.top,
                               monitor_rect.top});
    const LONG right = std::min({request.rect.right + ring, duplication_.output_rect.right,
                                 monitor_rect.right});
    const LONG bottom = std::min({request.rect.bottom + ring,
                                  duplication_.output_rect.bottom, monitor_rect.bottom});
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

    if (!duplication_.staging || width > duplication_.staging_width ||
        height > duplication_.staging_height ||
        description.Format != duplication_.staging_format) {
        duplication_.staging.Reset();
        D3D11_TEXTURE2D_DESC staging{};
        staging.Width = static_cast<UINT>(width);
        staging.Height = static_cast<UINT>(height);
        staging.MipLevels = 1;
        staging.ArraySize = 1;
        staging.Format = description.Format;
        staging.SampleDesc.Count = 1;
        staging.Usage = D3D11_USAGE_STAGING;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(duplication_.device->CreateTexture2D(&staging, nullptr,
                                                        &duplication_.staging)) ||
            !duplication_.staging) {
            // 设备移除或资源失败：丢弃会话并冷却，避免在失效设备上反复采样。
            ResetDuplication();
            retry_after_ms_ = GetTickCount64() + 5000;
            return result;
        }
        duplication_.staging_width = width;
        duplication_.staging_height = height;
        duplication_.staging_format = description.Format;
    }

    D3D11_BOX box{};
    box.left = static_cast<UINT>(left - duplication_.output_rect.left);
    box.top = static_cast<UINT>(top - duplication_.output_rect.top);
    box.front = 0;
    box.right = box.left + static_cast<UINT>(width);
    box.bottom = box.top + static_cast<UINT>(height);
    box.back = 1;
    duplication_.context->CopySubresourceRegion(duplication_.staging.Get(), 0, 0, 0, 0,
                                                frame.Get(), 0, &box);

    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(duplication_.context->Map(duplication_.staging.Get(), 0, D3D11_MAP_READ, 0,
                                         &mapped)) ||
        mapped.pData == nullptr) {
        // 映射失败常见于设备移除：FrameGuard 持有独立引用，先释放会话再返回。
        ResetDuplication();
        retry_after_ms_ = GetTickCount64() + 5000;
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
    duplication_.context->Unmap(duplication_.staging.Get(), 0);
    result.status = result.stats.valid ? ProbeStatus::Ok : ProbeStatus::Unavailable;
    return result;
}

void BackdropProbe::ResetDuplication() {
    duplication_.staging.Reset();
    duplication_.duplication.Reset();
    duplication_.context.Reset();
    duplication_.device.Reset();
    duplication_.monitor = nullptr;
    duplication_.output_rect = RECT{};
    duplication_.staging_width = 0;
    duplication_.staging_height = 0;
    duplication_.staging_format = DXGI_FORMAT_UNKNOWN;
}

}  // namespace gw
