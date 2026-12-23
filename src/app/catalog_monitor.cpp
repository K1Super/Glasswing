#include "app/catalog_monitor.h"

#include "app/app.h"
#include "app/app_constants.h"
#include "app/support/lifecycle_support.h"
#include "base/log.h"
#include "base/messages.h"
#include "platform/desktop/catalog_events.h"

#include <atomic>

namespace gw {
namespace {

// 事件回调发生在系统线程：只经由原子窗口句柄把信号投递给宿主线程
std::atomic<HWND> g_foreground_host{nullptr};
// 窗口对象事件同样跨线程：合并为单次刷新请求后投递，事件风暴不放大枚举次数
std::atomic<HWND> g_catalog_host{nullptr};
std::atomic<bool> g_catalog_event_posted{false};
std::atomic<bool> g_catalog_lifecycle_event{false};

}  // namespace

CatalogMonitor::CatalogMonitor(AppHostServices& services) : services_(services) {}

CatalogMonitor::~CatalogMonitor() = default;

void CALLBACK CatalogMonitor::ForegroundEventProc(HWINEVENTHOOK hook,
                                                  DWORD event,
                                                  HWND window,
                                                  LONG object_id,
                                                  LONG child_id,
                                                  DWORD thread_id,
                                                  DWORD time) {
    (void)hook;
    (void)window;
    (void)object_id;
    (void)child_id;
    (void)thread_id;
    (void)time;
    if (event != EVENT_SYSTEM_FOREGROUND) {
        return;
    }
    const HWND host = g_foreground_host.load();
    if (host != nullptr) {
        PostMessageW(host, msg::kForegroundChanged, 0, 0);
    }
}

void CALLBACK CatalogMonitor::CatalogEventProc(HWINEVENTHOOK hook,
                                               DWORD event,
                                               HWND window,
                                               LONG object_id,
                                               LONG child_id,
                                               DWORD thread_id,
                                               DWORD time) {
    (void)hook;
    (void)thread_id;
    (void)time;
    if (ClassifyCatalogEvent(event, object_id, child_id, window) ==
            CatalogEventAction::Ignore ||
        !app_support::IsLikelyTaskbarWindow(window)) {
        return;
    }
    if (event != EVENT_OBJECT_NAMECHANGE) {
        g_catalog_lifecycle_event.store(true);
    }
    // 已有在途刷新请求时只补充事件语义，不再重复投递
    if (g_catalog_event_posted.exchange(true)) {
        return;
    }
    const HWND host = g_catalog_host.load();
    if (host == nullptr || !PostMessageW(host, msg::kCatalogInvalidated, 0, 0)) {
        g_catalog_event_posted.store(false);
    }
}

void CatalogMonitor::InstallHooks() {
    // 前台归属改为系统事件驱动：任务栏不再以固定周期轮询窗口状态
    g_foreground_host.store(*services_.host);
    foreground_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                       nullptr, &CatalogMonitor::ForegroundEventProc, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (foreground_hook_ == nullptr) {
        Log::Warn("前台窗口事件订阅失败，回退为低速轮询");
    }
    // 窗口生命周期改为系统事件驱动：应用启动、关闭、显示、隐藏与虚拟桌面切换
    // 不再等待轮询周期，任务栏条目与运行指示在事件到达后立即刷新
    g_catalog_host.store(*services_.host);
    constexpr DWORD kCatalogEvents[] = {
        EVENT_OBJECT_CREATE,     EVENT_OBJECT_DESTROY, EVENT_OBJECT_SHOW,
        EVENT_OBJECT_HIDE,       EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED,
        EVENT_OBJECT_NAMECHANGE};
    for (const DWORD catalog_event : kCatalogEvents) {
        const HWINEVENTHOOK hook =
            SetWinEventHook(catalog_event, catalog_event, nullptr, &CatalogMonitor::CatalogEventProc,
                            0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (hook != nullptr) {
            catalog_hooks_.push_back(hook);
        }
    }
    if (catalog_hooks_.empty()) {
        Log::Warn("窗口生命周期事件订阅失败，任务栏回退为周期刷新");
    }
}

void CatalogMonitor::DetachHooks() {
    // 前台事件订阅随窗口注销：回调不再向即将销毁的宿主窗口投递
    g_foreground_host.store(nullptr);
    if (foreground_hook_ != nullptr) {
        UnhookWinEvent(foreground_hook_);
        foreground_hook_ = nullptr;
    }
    g_catalog_host.store(nullptr);
    g_catalog_event_posted.store(false);
    g_catalog_lifecycle_event.store(false);
    for (HWINEVENTHOOK hook : catalog_hooks_) {
        UnhookWinEvent(hook);
    }
    catalog_hooks_.clear();
    if (*services_.host != nullptr && catalog_settle_armed_) {
        KillTimer(*services_.host, kCatalogSettleTimer);
        catalog_settle_armed_ = false;
    }
}

void CatalogMonitor::OnCatalogInvalidated() {
    g_catalog_event_posted.store(false);
    const bool lifecycle = g_catalog_lifecycle_event.exchange(false);
    const uint64_t now = GetTickCount64();
    // 生命周期事件立即刷新，同批事件按最短间隔合并；
    // 仅标题变化时只做短延迟复核，避免浏览器切标签这类高频事件引发密集枚举
    if (lifecycle) {
        services_.guard_request_probe();
    }
    if (lifecycle && services_.preferences->dock_visible &&
        now - last_catalog_refresh_ms_ >= kCatalogRefreshMinGapMs) {
        last_catalog_refresh_ms_ = now;
        services_.catalog->Refresh(true);
    }
    // 事件到达时窗口状态可能尚未稳定（显示后设置标题、异步 cloak 等）：
    // 固定延迟后无条件复核一次，保证目录最终与桌面一致
    if (services_.preferences->dock_visible && !catalog_settle_armed_ && *services_.host != nullptr) {
        SetTimer(*services_.host, kCatalogSettleTimer, kCatalogSettleDelayMs, nullptr);
        catalog_settle_armed_ = true;
    }
}

void CatalogMonitor::OnSettleTimer() {
    KillTimer(*services_.host, kCatalogSettleTimer);
    catalog_settle_armed_ = false;
    if (services_.preferences->dock_visible) {
        last_catalog_refresh_ms_ = GetTickCount64();
        services_.catalog->Refresh(true);
    }
}

void CatalogMonitor::OnPollTick() {
    if (!services_.preferences->dock_visible) {
        return;
    }
    // 窗口事件订阅可用时只做低频兜底，事件丢失也能在数秒内自愈；
    // 订阅失败时恢复每秒刷新，保证任务栏不会永久停在旧状态
    if (catalog_hooks_.empty() || ++catalog_poll_ticks_ >= kCatalogFallbackTicks) {
        catalog_poll_ticks_ = 0;
        services_.catalog->Refresh();
    }
    // 事件订阅不可用时以低频轮询兜底，保证激活指示不会永久停在旧状态
    if (foreground_hook_ == nullptr && services_.dock) {
        services_.dock->OnForegroundChanged();
    }
}

}  // namespace gw
