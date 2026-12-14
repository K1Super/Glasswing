#pragma once

#include "platform/clipboard_history.h"
#include "platform/file_status.h"
#include "platform/icon_cache.h"
#include "platform/media_session.h"
#include "platform/persistence.h"
#include "platform/pinned_store.h"
#include "platform/preferences.h"
#include "platform/shell_environment.h"
#include "platform/staging_store.h"
#include "platform/window_catalog.h"
#include "platform/async_job.h"
#include "ui/core/graphics.h"
#include "ui/core/theme.h"
#include "ui/taskbar/dock_window.h"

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
    struct PinDropResult;

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT HandleHostMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);

    bool CreateHostWindow();
    bool CreateUi();
    void Shutdown();
    void OnPollTimer();
    void ApplyTheme(bool force);
    void RebuildDock();
    void PreloadPinnedIcons();
    void QueueFileIcon(const std::wstring& path);
    void ApplyPinDropResult(PinDropResult& result);
    void AddStagedFiles(const std::vector<std::wstring>& paths);
    void SetDockVisible(bool visible);
    void SetIslandVisible(bool visible);
    void ShowIslandFromTray();
    void AddTrayIcon();
    void RemoveTrayIcon();
    void ShowTrayMenu();
    void QueuePinnedSave();
    void QueueStagingSave();
    void QueuePreferencesSave();
    bool ShouldAttemptIcon(const std::wstring& key);
    std::wstring SettingsPath() const;
    std::wstring PinnedPath() const;
    std::wstring StagingPath() const;

    HINSTANCE instance_{nullptr};
    HWND host_{nullptr};
    HANDLE mutex_{nullptr};
    bool ole_initialized_{false};
    bool shutting_down_{false};
    UINT single_instance_message_{0};
    UINT taskbar_created_message_{0};

    std::wstring root_;
    Graphics graphics_;
    Theme theme_{Theme::Dark};
    Palette palette_{};
    Preferences preferences_;
    PinnedStore pinned_;
    StagingStore staging_;
    ClipboardHistory clipboard_;
    std::shared_ptr<IconCache> icons_{std::make_shared<IconCache>()};
    WindowCatalog catalog_;
    MediaSession media_;
    ShellEnvironmentCache environment_;
    std::unique_ptr<Persistence> persistence_;
    std::unique_ptr<FileStatusCache> file_status_;

    std::unique_ptr<MenuWindow> menu_;
    std::unique_ptr<TooltipWindow> tooltip_;
    std::unique_ptr<DockWindow> dock_;
    std::unique_ptr<IslandWindow> island_;

    std::unique_ptr<AsyncJob> icon_job_;
    std::unique_ptr<AsyncJob> action_job_;
    std::unique_ptr<AsyncJob> pin_job_;
    std::set<std::wstring> pending_icons_;
    // 图标提取节流：失败后冷却 30 秒再重试，而不是整个会话永久缺图标
    std::map<std::wstring, std::uint64_t> icon_attempts_;
    // 拖入固定的结果先入队再通知，避免用裸堆指针跨线程传递
    std::mutex pin_mutex_;
    std::vector<std::unique_ptr<PinDropResult>> pin_results_;

    HICON tray_icon_{nullptr};
    bool tray_added_{false};
    bool theme_applied_{false};
};

int RunApplication();

}  // namespace gw
