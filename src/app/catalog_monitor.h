#pragma once

#include "app/host_services.h"

// 运行目录监视：前台与窗口生命周期 WinEvent 钩子、目录失效合并、settle 计时与兜底轮询。
// 事件回调只经文件级原子向宿主窗口投递，不捕获 App 或模块指针。
#include <windows.h>

#include <cstdint>
#include <vector>

namespace gw {


class CatalogMonitor {
public:
    explicit CatalogMonitor(AppHostServices& services);
    ~CatalogMonitor();

    CatalogMonitor(const CatalogMonitor&) = delete;
    CatalogMonitor& operator=(const CatalogMonitor&) = delete;

    void InstallHooks();
    void DetachHooks();
    void OnCatalogInvalidated();
    void OnSettleTimer();
    void OnPollTick();

private:

    // 系统前台事件：只把变化投递给宿主线程，所有窗口操作都在 UI 线程完成
    static void CALLBACK ForegroundEventProc(HWINEVENTHOOK hook,
                                             DWORD event,
                                             HWND window,
                                             LONG object_id,
                                             LONG child_id,
                                             DWORD thread_id,
                                             DWORD time);
    // 窗口生命周期事件：创建、销毁、显示、隐藏、cloak 与标题变化驱动目录刷新
    static void CALLBACK CatalogEventProc(HWINEVENTHOOK hook,
                                          DWORD event,
                                          HWND window,
                                          LONG object_id,
                                          LONG child_id,
                                          DWORD thread_id,
                                          DWORD time);
    AppHostServices& services_;
    HWINEVENTHOOK foreground_hook_{nullptr};
    // 窗口对象事件订阅：任一事件失效时目录刷新回退为周期轮询
    std::vector<HWINEVENTHOOK> catalog_hooks_;
    bool catalog_settle_armed_{false};
    uint64_t last_catalog_refresh_ms_{0};
    int catalog_poll_ticks_{0};
};

}  // namespace gw
