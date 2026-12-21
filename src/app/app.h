#pragma once

#include "app/immersive_guard.h"
#include "platform/clipboard_history.h"
#include "platform/file_status.h"
#include "platform/icon_cache.h"
#include "platform/media_session.h"
#include "platform/persistence.h"
#include "platform/pinned_store.h"
#include "platform/preferences.h"
#include "platform/screenshot_store.h"
#include "platform/shell_environment.h"
#include "platform/staging_store.h"
#include "platform/window_catalog.h"
#include "platform/async_job.h"
#include "platform/backdrop_probe.h"
#include "ui/core/graphics.h"
#include "ui/core/scene_governor.h"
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
    struct PinDropState;
    // 拖出移动的共享收尾队列：工作线程只触碰该状态（shared_ptr 保活），
    // 超时分离后也不访问 App 成员，与 pin_drop_ 同一生命周期纪律
    struct StagingMoveQueue {
        std::mutex mutex;
        std::vector<std::pair<std::wstring, bool>> results;
    };

    static LRESULT CALLBACK HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
    LRESULT HandleHostMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam);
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
    void OnCatalogInvalidated();

    bool CreateHostWindow();
    bool CreateUi();
    void Shutdown();
    void OnPollTimer();
    void ApplyAppearance(bool force, bool animate = true);
    void SetAppearance(ThemeKind kind);
    bool IslandMonitorNeeded() const;
    void SyncImmersiveGuardEnabled();
    void SyncBackdropProbe();
    void OnOcclusionChanged(bool session_occluding);
    void ApplyIslandAvailability(IslandAvailability from, IslandAvailability to);
    void ClearIslandSceneForSuppression();
    void BeginExit();
    void OnIslandDragOutFinished();
    void ScheduleDisplayConfigurationCheck();
    void UpdateProbeState();
    void RequestSceneSample();
    void IssueSceneRequests();
    void ApplySceneSamples();
    void ResetSceneBaselines();
    void EnterSceneFallback();
    void ConfigureSceneGovernors();
    void SettleDeferredSceneApply();
    void RebuildDock();
    // 开机与启动入场：灵动岛先、任务栏后；系统刚启动时等待合成器就绪
    void PlayStartupEntrance();
    void WaitForDesktopReady();
    // 退出/关机/注销退场：发出联动退场后在预算内泵消息等待动画完成
    void PlayExitAndWait(uint32_t budget_ms, bool shutdown);
    void PumpFor(uint32_t duration_ms);
    void PreloadPinnedIcons();
    void QueueFileIcon(const std::wstring& path, int size);
    void ApplyPinDropResult(PinDropResult& result);
    void AddStagedFiles(const std::vector<std::wstring>& paths);
    // 拖出移动收尾：提交工作线程确认原数据，完成后回投界面移除条目
    void FinalizeStagingMove(const std::wstring& path, bool source_delete_required);
    void TakeStagingMoveResults();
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
    HWINEVENTHOOK foreground_hook_{nullptr};
    // 窗口对象事件订阅：任一事件失效时目录刷新回退为周期轮询
    std::vector<HWINEVENTHOOK> catalog_hooks_;
    bool catalog_settle_armed_{false};
    uint64_t last_catalog_refresh_ms_{0};
    int catalog_poll_ticks_{0};
    // 退场编排：灵动岛延后收回的定时器是否已布防
    bool island_exit_armed_{false};
    // 系统关机/注销已进入退出流程：不再执行应用退场的额外等待
    bool system_shutdown_{false};
    // 退出仲裁、启动编排与沉浸抑制联动状态
    bool exiting_{false};
    bool startup_phase_{true};
    bool pending_open_{false};
    bool session_occluding_{false};
    bool backdrop_paused_{false};
    bool display_change_armed_{false};
    bool sync_guard_after_drag_out_{false};
    // 环境光稳态：raw 样本只进入判定器，窗口只消费已提交样本
    SceneGovernor dock_scene_governor_;
    SceneGovernor island_scene_governor_;
    SceneAvailabilityWatch scene_availability_;
    bool scene_request_armed_{false};
    uint64_t last_scene_request_ms_{0};
    int scene_unavailable_streak_{0};
    bool scene_apply_deferred_{false};
    uint64_t last_scene_report_ms_{0};
    uint32_t scene_commit_count_{0};
    uint32_t scene_noop_count_{0};
    uint32_t scene_timeout_count_{0};
    uint32_t scene_unavailable_count_{0};
    std::unique_ptr<IslandImmersiveGuard> guard_;

    std::wstring root_;
    Graphics graphics_;
    ThemeKind appearance_{ThemeKind::Adaptive};
    Tone system_tone_{Tone::Dark};
    SceneSample dock_scene_{};
    SceneSample island_scene_{};
    bool appearance_applied_{false};
    std::unique_ptr<BackdropProbe> probe_;
    bool probe_started_{false};
    Preferences preferences_;
    PinnedStore pinned_;
    StagingStore staging_;
    // 声明在剪贴板之前：析构顺序保证剪贴板的观察者回调不会触达已销毁的截图库
    ScreenshotStore screenshots_;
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
    // 拖出移动收尾专用线程：确认与外壳删除不得与图标提取排队竞争，
    // 否则网络路径上的删除会拖住整个图标管线
    std::unique_ptr<AsyncJob> drag_move_job_;
    std::shared_ptr<StagingMoveQueue> drag_move_queue_{std::make_shared<StagingMoveQueue>()};
    std::set<std::wstring> pending_icons_;
    // 图标提取节流：失败后冷却 30 秒再重试，而不是整个会话永久缺图标
    std::map<std::wstring, std::uint64_t> icon_attempts_;
    // 拖入固定的后台状态：与 App 对象生命周期解耦；
    // 等待超时后被分离的工作线程只触碰该共享状态，绝不访问 App 成员
    std::shared_ptr<PinDropState> pin_drop_;

    HICON tray_icon_{nullptr};
    bool tray_added_{false};
};

int RunApplication();

}  // namespace gw
