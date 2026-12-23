#include "ui/core/window/composited_window.h"

#include "base/log.h"
#include "ui/core/composition/composition_surface.h"
#include "ui/core/render/graphics.h"
#include "ui/core/render/painter.h"

#include <algorithm>
#include <string>
#include <vector>

namespace gw {
namespace {

std::vector<CompositedWindow*>& WindowRegistry() {
    static std::vector<CompositedWindow*> windows;
    return windows;
}

// 恢复过程重入标记：恢复期间任何窗口再次报告丢失都只排队重试，不再递归重建
bool g_recovering = false;
int g_failures = 0;
// 退避窗口截止时刻：重建失败后到点前拒绝任何新的重建请求。
// 否则每帧 Render 都会绕过退避直接重建设备，把界面线程钉死在设备创建上。
uint64_t g_retry_not_before = 0;

}  // namespace

void RegisterCompositedWindow(CompositedWindow* window) {
    if (window == nullptr) {
        return;
    }
    auto& registry = WindowRegistry();
    if (std::find(registry.begin(), registry.end(), window) == registry.end()) {
        registry.push_back(window);
    }
}

void UnregisterCompositedWindow(CompositedWindow* window) {
    auto& registry = WindowRegistry();
    registry.erase(std::remove(registry.begin(), registry.end(), window), registry.end());
}

void NotifyDeviceLost(Graphics& graphics, CompositedWindow* initiator) {
    (void)initiator;
    if (g_recovering) {
        return;
    }
    if (g_retry_not_before != 0 && GetTickCount64() < g_retry_not_before) {
        // 退避窗口内：已有重试排队，直接拒绝本次重建请求。
        // 定时器可能早于截止时刻触发，此处按剩余时间重新布防，避免重试彻底停摆。
        const unsigned remaining = static_cast<unsigned>(
            std::min<uint64_t>(g_retry_not_before - GetTickCount64(), 5000ull));
        for (CompositedWindow* window : WindowRegistry()) {
            window->ScheduleDeviceRetry(std::max(10u, remaining));
        }
        return;
    }
    g_recovering = true;
    auto& registry = WindowRegistry();
    // 第一阶段：全部窗口先卸下旧设备的组合资源与绘制器
    for (CompositedWindow* window : registry) {
        window->ReleaseDeviceResources();
    }
    // 第二阶段：单点重建图形设备
    const bool ok = graphics.RecreateDevice();
    g_recovering = false;
    if (!ok) {
        ++g_failures;
        const int shift = std::min(g_failures - 1, 3);
        const unsigned delay = static_cast<unsigned>(std::min(500 << shift, 5000));
        g_retry_not_before = GetTickCount64() + delay;
        Log::Warn("图形设备重建失败 attempt=" + std::to_string(g_failures) +
                  " 重试延迟ms=" + std::to_string(delay));
        for (CompositedWindow* window : registry) {
            window->ScheduleDeviceRetry(delay);
        }
        return;
    }
    g_failures = 0;
    g_retry_not_before = 0;
    Log::Info("图形设备已重建 generation=" + std::to_string(graphics.generation()));
    // 第三阶段：广播恢复，各窗口延迟到下一消息循环重建组合资源
    for (CompositedWindow* window : registry) {
        window->OnDeviceRestored();
    }
}

void CompositedWindow::ReleaseDeviceResources() {
    painter_.reset();
    // 合成器后端与图形设备代际绑定：设备丢失时必须连目标与表面一起重建
    compositor_surface_.reset();
    surface_.Reset();
    visual_.Reset();
    target_.Reset();
    surface_width_ = 0;
    surface_height_ = 0;
    device_generation_ = 0;
}

void CompositedWindow::CancelDeviceRetry() {
    if (hwnd_ != nullptr) {
        KillTimer(hwnd_, kDeviceRetryTimerId);
    }
}

void CompositedWindow::ScheduleDeviceRetry(unsigned delay_ms) {
    if (hwnd_ == nullptr) {
        return;
    }
    // 隐藏窗口与模态手势期间不布防重试：恢复后首次绘制会自行重建资源。
    if (IsWindowVisible(hwnd_) == FALSE || DefersRender()) {
        return;
    }
    SetTimer(hwnd_, kDeviceRetryTimerId, delay_ms, nullptr);
}

void CompositedWindow::OnDeviceRestored() {
    // 延迟到下一消息循环再重建：避免在恢复广播递归栈内再次绘制
    ScheduleDeviceRetry(1);
}

}  // namespace gw
