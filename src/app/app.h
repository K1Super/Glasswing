#pragma once

#include "app/immersive_guard.h"
#include "platform/clipboard/clipboard_history.h"
#include "platform/storage/file_status.h"
#include "platform/shell/icon_cache.h"
#include "platform/media/media_session.h"
#include "platform/storage/persistence.h"
#include "platform/storage/pinned_store.h"
#include "platform/storage/preferences.h"
#include "platform/capture/screenshot_store.h"
#include "platform/desktop/shell_environment.h"
#include "platform/storage/staging_store.h"
#include "platform/desktop/window_catalog.h"
#include "platform/runtime/async_job.h"
#include "platform/backdrop/backdrop_probe.h"
#include "ui/core/render/graphics.h"
#include "ui/core/theme/scene_governor.h"
#include "ui/core/theme/theme.h"
#include "ui/taskbar/dock/dock_window.h"

#include <windows.h>

#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace gw {

class MenuWindow;
class TooltipWindow;
class IslandWindow;
class SceneController;
class CatalogMonitor;
class TrayController;
class IconService;
class LibraryService;
class IslandCoordinator;
class DockActions;
class LifecycleCoordinator;

class App : public DockHost {
public:
    App();
    ~App() override;

    int Run(HINSTANCE instance);

    // DockHost
    void DockLaunch(const DockApp& app) override;
    void DockActivate(const DockApp& app) override;
    void DockActivateWindow(HWND window) override;
    void DockCloseWindows(const std::vector<RunningWindow>& windows) override;
    void DockReveal(const std::wstring& target) override;
    void DockPin(const DockApp& app) override;
    void DockUnpin(const std::wstring& key) override;
    void DockMovePinned(int from, int to) override;
    void DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index) override;

private:
    friend class SceneController;
    friend class CatalogMonitor;
    friend class TrayController;
    friend class IconService;
    friend class LibraryService;
    friend class IslandCoordinator;
    friend class DockActions;
    friend class LifecycleCoordinator;

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT HandleHostMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

    bool CreateHostWindow();
    bool CreateUi();
    void Shutdown();
    void OnPollTimer();
    void SetAppearance(ThemeKind kind);
    void BeginExit();
    void RebuildDock();
    void SetDockVisible(bool visible);
    void ShowTrayMenu();

    // 跨模块转发：模块只依赖 App 注入的服务与这些窄接口，避免模块间互相包含。
    bool GuardPresent() const;
    bool GuardEnabled() const;
    IslandAvailability GuardAvailability() const;
    ImmersiveSnapshot GuardSnapshot() const;
    void GuardRequestProbe();
    void GuardNotifyDisplayConfigurationChanged();
    void OnIslandExitCancelled();
    bool SettleStartupIsland();
    void OnOcclusionChanged(bool session_occluding);
    void SyncBackdropProbe();
    void UpdateProbeState();
    void RequestSceneSample();
    void ResetSceneBaselines();
    void ResetIslandGovernor();
    void ClearIslandSceneForSuppression();
    void SettleDeferredSceneApply();
    void QueuePreferencesSave();
    void PreloadPinnedIcons();
    void ScheduleDisplayConfigurationCheck();
    ThemeKind Appearance() const;
    const PinnedStore& Pinned() const;

    HINSTANCE instance_{nullptr};
    HWND host_{nullptr};
    HANDLE mutex_{nullptr};
    bool ole_initialized_{false};
    bool shutting_down_{false};
    // 系统关机/注销已进入退出流程：不再执行应用退场的额外等待
    bool system_shutdown_{false};
    // 退出仲裁与启动编排状态
    bool exiting_{false};
    bool startup_phase_{true};
    UINT single_instance_message_{0};
    UINT taskbar_created_message_{0};

    Graphics graphics_;
    Preferences preferences_;
    // 声明在剪贴板之前：析构顺序保证剪贴板的观察者回调不会触达已销毁的截图库
    ScreenshotStore screenshots_;
    ClipboardHistory clipboard_;
    std::shared_ptr<IconCache> icons_{std::make_shared<IconCache>()};
    WindowCatalog catalog_;
    MediaSession media_;
    ShellEnvironmentCache environment_;
    std::unique_ptr<FileStatusCache> file_status_;

    std::unique_ptr<MenuWindow> menu_;
    std::unique_ptr<TooltipWindow> tooltip_;
    std::unique_ptr<DockWindow> dock_;
    std::unique_ptr<IslandWindow> island_;

    // 模块声明在所有服务成员之后：最后声明、最先析构
    std::unique_ptr<SceneController> scene_controller_;
    std::unique_ptr<CatalogMonitor> catalog_monitor_;
    std::unique_ptr<TrayController> tray_controller_;
    std::unique_ptr<IconService> icon_service_;
    std::unique_ptr<LibraryService> library_service_;
    std::unique_ptr<IslandCoordinator> island_coordinator_;
    std::unique_ptr<DockActions> dock_actions_;
    std::unique_ptr<LifecycleCoordinator> lifecycle_coordinator_;
};

int RunApplication();

}  // namespace gw
