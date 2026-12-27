#include "app/app.h"

#include "app/app_constants.h"
#include "app/appearance_controller.h"
#include "app/catalog_monitor.h"
#include "app/dock_actions.h"
#include "app/icon_service.h"
#include "app/island_coordinator.h"
#include "app/language_menu.h"
#include "app/library_service.h"
#include "app/lifecycle_coordinator.h"
#include "app/support/lifecycle_support.h"
#include "app/theme_menu.h"
#include "app/tray_controller.h"

#include "base/log.h"
#include "base/messages.h"
#include "base/win_util.h"
#include "base/window_classes.h"
#include "ui/core/window/input_policy.h"
#include "platform/clipboard/file_clipboard.h"
#include "platform/shell/autostart.h"
#include "platform/shell/shortcut.h"
#include "platform/storage/crash_marker.h"
#include "shell/single_instance.h"
#include "ui/island/island_window.h"
#include "ui/overlay/menu_window.h"
#include "ui/overlay/tooltip_window.h"

#include <objbase.h>
#include <shobjidl.h>
#include <wtsapi32.h>

#include <atomic>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gw {

namespace {
// 低级键盘钩子回调没有窗口上下文：只保留宿主句柄的原子快照，
// 回调内不解引用 App，避免退出竞态与跨线程访问成员
std::atomic<HWND> g_keyboard_host{nullptr};
}  // namespace

App::App() {
    // 宿主服务接线：只暴露引用与窄动作，模块不再持有 App 指针
    host_services_.host = &host_;
    host_services_.graphics = &graphics_;
    host_services_.preferences = &preferences_;
    host_services_.screenshots = &screenshots_;
    host_services_.clipboard = &clipboard_;
    host_services_.icons = icons_.get();
    host_services_.catalog = &catalog_;
    host_services_.media = &media_;
    host_services_.environment = &environment_;
    host_services_.exiting = &exiting_;
    host_services_.shutting_down = &shutting_down_;
    host_services_.startup_phase = &startup_phase_;
    host_services_.system_shutdown = &system_shutdown_;
    host_services_.set_appearance = [this](ThemeKind kind) { SetAppearance(kind); };
    host_services_.begin_exit = [this] { BeginExit(); };
    host_services_.rebuild_dock = [this] { RebuildDock(); };
    host_services_.set_dock_visible = [this](bool visible) { SetDockVisible(visible); };
    host_services_.show_tray_menu = [this] { ShowTrayMenu(); };
    host_services_.appearance = [this] { return Appearance(); };
    host_services_.pinned = [this]() -> const PinnedStore& { return Pinned(); };
    host_services_.guard_present = [this] { return GuardPresent(); };
    host_services_.guard_enabled = [this] { return GuardEnabled(); };
    host_services_.guard_availability = [this] { return GuardAvailability(); };
    host_services_.guard_snapshot = [this] { return GuardSnapshot(); };
    host_services_.guard_request_probe = [this] { GuardRequestProbe(); };
    host_services_.guard_notify_display_changed = [this] {
        GuardNotifyDisplayConfigurationChanged();
    };
    host_services_.on_island_exit_cancelled = [this] { OnIslandExitCancelled(); };
    host_services_.settle_startup_island = [this] { return SettleStartupIsland(); };
    host_services_.queue_preferences_save = [this] { QueuePreferencesSave(); };
    host_services_.flush_persistence = [this] {
        // 关机查询路径在返回前同步落盘：系统可能在结束会话后直接终止进程
        if (library_service_) {
            library_service_->Flush();
        }
    };
    host_services_.schedule_display_configuration_check = [this] {
        ScheduleDisplayConfigurationCheck();
    };
}

App::~App() {
    Shutdown();
}

int App::Run(HINSTANCE instance) {
    instance_ = instance;
    startup_phase_ = true;
    exiting_ = false;
    appearance_controller_ = std::make_unique<AppearanceController>(host_services_);
    catalog_monitor_ = std::make_unique<CatalogMonitor>(host_services_);
    tray_controller_ = std::make_unique<TrayController>(host_services_);
    icon_service_ = std::make_unique<IconService>(host_services_);
    library_service_ = std::make_unique<LibraryService>(host_services_);
    island_coordinator_ = std::make_unique<IslandCoordinator>(host_services_);
    dock_actions_ = std::make_unique<DockActions>(host_services_);
    lifecycle_coordinator_ = std::make_unique<LifecycleCoordinator>(host_services_);
    if (app_support::HasQuitArgument()) {
        // 安装器与卸载器按返回码判定本安装是否已完整退出
        return app_support::QuitMatchingInstances();
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // 日志先于 OLE 与单实例初始化：早期失败也必须在本地留下证据
    Log::Initialize(Log::DefaultPath());
    const HRESULT ole = OleInitialize(nullptr);
    ole_initialized_ = SUCCEEDED(ole);
    if (FAILED(ole) && ole != RPC_E_CHANGED_MODE) {
        Log::Error("OLE 初始化失败 hr=" + std::to_string(static_cast<long long>(ole)));
        return 1;
    }
    SetCurrentProcessExplicitAppUserModelID(L"Glasswing.Desktop");

    const SingleInstanceState instance_state = AcquireSingleInstance(&mutex_);
    if (instance_state == SingleInstanceState::AlreadyRunning) {
        const UINT message = RegisterWindowMessageW(msg::kSingleInstanceMessage);
        if (!NotifyExistingInstance(message)) {
            Log::Warn("已存在 Glasswing 实例，但通知其打开界面失败");
        }
        if (ole_initialized_) {
            OleUninitialize();
            ole_initialized_ = false;
        }
        return 0;
    }
    if (instance_state == SingleInstanceState::Failed ||
        instance_state == SingleInstanceState::Unavailable) {
        // 单实例保护不可用不阻断启动：以独立模式继续运行，日志保留证据
        Log::Warn("单实例保护不可用，本次以独立模式启动");
    }

    Log::Info("Glasswing 启动");
    library_service_->SetRoot(PathJoin(GetLocalAppDataDir(), kAppName));
    if (!EnsureDirectory(library_service_->root())) {
        Log::Warn("数据目录创建失败: " + WideToUtf8(library_service_->root()));
    }
    library_service_->Load();
    // 上次运行是否异常退出：标记存在即触发索引与资产修复，正常退出删除标记
    crash_marker_path_ = PathJoin(library_service_->root(), L"running.marker");
    CrashMarkerState crash_state{};
    ConsumeCrashMarker(crash_marker_path_, &crash_state);
    crash_recovered_ = crash_state.recovered_from_crash;
    if (crash_recovered_) {
        Log::Warn("检测到上次异常退出，执行索引与资产修复");
    }
    WriteCrashMarker(crash_marker_path_, GetCurrentProcessId());
    file_status_ = std::make_unique<FileStatusCache>();
    host_services_.file_status = file_status_.get();
    ThemeKind stored_appearance = ThemeKind::Glass;
    if (!ParseThemePreference(preferences_.appearance, &stored_appearance)) {
        // 损坏或未知主题键回退默认，不阻断启动。
        stored_appearance = ThemeKind::Glass;
        preferences_.appearance = ThemePreferenceValue(stored_appearance);
    }
    appearance_controller_->Initialize(stored_appearance);
    // 语言源：未知或损坏键回退跟随系统，词条表在任何界面创建前就位
    const i18n::LanguagePreference stored_language =
        i18n::ParseLanguagePreference(preferences_.language);
    preferences_.language = i18n::LanguagePreferenceValue(stored_language);
    i18n::SetCurrentLanguage(i18n::EffectiveLanguage(stored_language));
    single_instance_message_ = RegisterWindowMessageW(msg::kSingleInstanceMessage);
    taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");

    if (!CreateHostWindow()) {
        Log::Error("宿主窗口创建失败");
        Shutdown();
        return 1;
    }
    library_service_->InitializePinDrop(host_);
    if (!graphics_.Initialize()) {
        Log::Error("图形初始化失败");
        Shutdown();
        return 1;
    }

    icon_service_->CreateJob(host_);
    dock_actions_->CreateJob();
    library_service_->CreateJobs(host_);

    if (!CreateUi()) {
        Log::Error("界面创建失败");
        Shutdown();
        return 1;
    }
    environment_.Start(host_, msg::kEnvironmentChanged);

    island_coordinator_->Start(host_);

    media_.SetNotifyWindow(host_);
    if (file_status_) {
        file_status_->SetNotifyWindow(host_);
    }
    catalog_monitor_->InstallHooks();
    catalog_.Start(host_, icons_);
    // 两个存储服务的失败都在内部保留现场并降级；这里补充启动结论便于排查
    if (!screenshots_.Start(host_, library_service_->root())) {
        Log::Warn("截图库未启用：索引不可读或目录不可用，本次仅保留剪贴板通道");
    }
    // 观察者运行在剪贴板工作线程：把系统截屏同步固定进截图库，
    // 普通图片复制不会进入截图库，避免把用户复制的内容误当截图保存
    clipboard_.SetImageObserver([this](const ClipImageCapture& capture) {
        ClipboardImageObservation observation;
        observation.payload_path = capture.payload_path;
        observation.producer_exe = capture.producer_exe;
        observation.owner_class = capture.owner_class;
        observation.thumbnail = capture.thumbnail;
        observation.pixel_hash = capture.pixel_hash;
        observation.captured_ms = capture.captured_ms;
        observation.width = capture.width;
        observation.height = capture.height;
        observation.screenshot_candidate = capture.screenshot_candidate;
        observation.screenshot_generation = capture.screenshot_generation;
        return screenshots_.ObserveClipboardImage(observation);
    });
    clipboard_.SetScreenshotGenerationProvider(
        [this]() { return screenshots_.Generation(); });
    if (!clipboard_.Start(host_, library_service_->root())) {
        Log::Warn("剪贴板历史未启用：索引不可读或目录不可用，本次不影响其余功能");
    } else if (crash_recovered_) {
        // 上次异常退出：索引与负载可能不一致，启动即进入两阶段回收
        clipboard_.RepairAfterCrash();
    }
    island_->OnStagingChanged();
    media_.Refresh();
    RebuildDock();
    appearance_controller_->Apply(true, false);

    tray_controller_->Add();
    RegisterGlobalHotkey();
    // 入场编排在托盘注册之后执行：就绪等待期间的消息由内部消息泵消化
    lifecycle_coordinator_->PlayStartupEntrance();
    SetTimer(host_, kPollTimer, 1000, nullptr);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (!system_shutdown_) {
        lifecycle_coordinator_->PlayExitAndWait(kExitWaitBudgetMs, false);
    }
    Shutdown();
    return 0;
}

bool App::CreateHostWindow() {
    WNDCLASSEXW window_class{};
    window_class.cbSize = sizeof(window_class);
    window_class.lpfnWndProc = &App::HostProc;
    window_class.hInstance = instance_;
    window_class.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    window_class.lpszClassName = kHostClass;
    if (RegisterClassExW(&window_class) == 0) {
        const DWORD error = GetLastError();
        if (error != ERROR_CLASS_ALREADY_EXISTS) {
            Log::Error("宿主窗口类注册失败 error=" + std::to_string(error));
            return false;
        }
    }
    host_ = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, kAppName, WS_POPUP, 0, 0, 1, 1,
                            nullptr, nullptr, instance_, this);
    if (host_ == nullptr) {
        Log::Error("宿主窗口创建失败 error=" + std::to_string(GetLastError()));
        return false;
    }
    // 锁屏/解锁后桌面环境已不可信：注册会话通知，恢复时重新确认环境光
    WTSRegisterSessionNotification(host_, NOTIFY_FOR_THIS_SESSION);
    // 全局键盘：面板为 NOACTIVATE，只有低级钩子能保证 Esc 与导航键可达
    InstallKeyboardHook();
    return true;
}

bool App::CreateUi() {
    // 首帧主题：窗口在构造期就按当前主题与系统色调解析自己的表面角色，
    // 不存在先以默认光感绘制、再由 Apply 覆盖的中间状态。
    const ThemeKind theme = appearance_controller_->kind();
    const Tone system_tone = appearance_controller_->system_tone();
    menu_ = std::make_unique<MenuWindow>(graphics_, theme, system_tone);
    if (!menu_->CreateInstance()) {
        return false;
    }
    tooltip_ = std::make_unique<TooltipWindow>(graphics_, theme, system_tone);
    host_services_.tooltip = tooltip_.get();
    if (!tooltip_->CreateInstance()) {
        return false;
    }
    dock_ = std::make_unique<DockWindow>(graphics_, *this, *icons_, environment_, theme,
                                         system_tone);
    host_services_.dock = dock_.get();
    if (!dock_->CreateInstance()) {
        return false;
    }
    dock_->AttachMenu(menu_.get());
    dock_->AttachTooltip(tooltip_.get());

    host_services_.menu = menu_.get();
    island_ = std::make_unique<IslandWindow>(graphics_, media_, clipboard_, screenshots_,
                                             library_service_->staging(), *icons_, environment_,
                                             *file_status_, theme, system_tone);
    host_services_.island = island_.get();
    if (!island_->CreateInstance()) {
        return false;
    }
    island_->AttachMenu(menu_.get());
    IslandActions actions;
    LibraryService* library = library_service_.get();
    IconService* icons = icon_service_.get();
    IslandCoordinator* coordinator = island_coordinator_.get();
    actions.add_files = [library](const std::vector<std::wstring>& paths) {
        return library->AddStagedFiles(paths);
    };
    actions.remove_file = [library](const std::wstring& path) -> bool {
        return library->RemoveStagedFile(path);
    };
    actions.clear_files = [library]() { library->ClearStagedFiles(); };
    actions.open_path = [](const std::wstring& path) {
        // 直接投递到独立后台线程：点击立即返回，不占用共享动作队列
        if (!OpenPathAsync(path)) {
            Log::Warn("打开任务投递失败: " + WideToUtf8(path));
        }
    };
    actions.reveal_path = [](const std::wstring& path) {
        if (!RevealPathAsync(path)) {
            Log::Warn("定位任务投递失败: " + WideToUtf8(path));
        }
    };
    actions.ensure_file_icon = [icons](const std::wstring& path, int size) {
        icons->QueueFileIcon(path, size);
    };
    actions.finalize_move = [library](const std::wstring& path, bool source_delete_required) {
        library->FinalizeStagingMove(path, source_delete_required);
    };
    actions.drag_out_finished = [coordinator]() { coordinator->OnIslandDragOutFinished(); };
    actions.copy_path_clipboard = [](const std::wstring& path, bool cut) {
        if (!SetFileClipboard(nullptr, {path}, cut)) {
            Log::Warn("文件剪贴板写入失败: " + WideToUtf8(path));
        }
    };
    island_->SetActions(std::move(actions));
    return true;
}

void App::Shutdown() {
    if (shutting_down_) {
        return;
    }
    shutting_down_ = true;
    RemoveKeyboardHook();
    environment_.Stop();
    if (host_ != nullptr) {
        KillTimer(host_, kPollTimer);
        KillTimer(host_, kEntranceDockTimer);
        KillTimer(host_, kIslandExitTimer);
        KillTimer(host_, kDisplayChangeTimer);
        KillTimer(host_, kMediaEventTimer);
        KillTimer(host_, kMediaRecoverTimer);
        WTSUnRegisterSessionNotification(host_);
        if (lifecycle_coordinator_) {
            lifecycle_coordinator_->DisarmTimers();
        }
    }
    if (tray_controller_) {
        tray_controller_->Remove();
    }
    if (catalog_monitor_) {
        catalog_monitor_->DetachHooks();
    }

    // 先统一发出停止信号，让全部工作线程并行收尾，再在统一预算内等待。
    // 串行逐个等待 2 秒会把退出拖到十几秒，期间界面线程完全不响应。
    if (island_coordinator_) {
        island_coordinator_->RequestStop();
    }
    clipboard_.RequestStop();
    screenshots_.RequestStop();
    catalog_.RequestStop();
    media_.RequestStop();
    if (file_status_) {
        file_status_->RequestStop();
    }
    if (icon_service_) {
        icon_service_->RequestStop();
    }
    if (dock_actions_) {
        dock_actions_->RequestStop();
    }
    if (library_service_) {
        library_service_->RequestStop();
    }

    const uint64_t deadline = GetTickCount64() + 2000;
    clipboard_.WaitStopped(app_support::RemainingMs(deadline));
    // 剪贴板工作线程先完全停下，截图库才收尾：观察者不会在截图库停止后继续入库
    screenshots_.WaitStopped(app_support::RemainingMs(deadline));
    catalog_.WaitStopped(app_support::RemainingMs(deadline));
    media_.WaitStopped(app_support::RemainingMs(deadline));
    if (file_status_) {
        file_status_->WaitStopped(app_support::RemainingMs(deadline));
    }
    if (icon_service_) {
        icon_service_->JoinFor(app_support::RemainingMs(deadline));
    }
    if (dock_actions_) {
        dock_actions_->JoinFor(app_support::RemainingMs(deadline));
    }
    if (library_service_) {
        library_service_->JoinFor(deadline);
    }
    if (island_coordinator_) {
        island_coordinator_->JoinFor(app_support::RemainingMs(deadline));
    }
    if (library_service_) {
        library_service_->Flush();
    }
    // 落盘完成后才清除运行标记：退出期间崩溃仍会被下次启动识别并修复
    RemoveCrashMarker(crash_marker_path_);

    if (icon_service_) {
        icon_service_->Reset();
    }
    if (dock_actions_) {
        dock_actions_->Reset();
    }
    if (library_service_) {
        library_service_->ResetJobs();
        library_service_->InvalidatePinDrop();
    }
    if (island_coordinator_) {
        island_coordinator_->Reset();
    }
    dock_.reset();
    island_.reset();
    tooltip_.reset();
    menu_.reset();
    file_status_.reset();
    // 回调源与窗口均已停止，显式释放各模块
    appearance_controller_.reset();
    catalog_monitor_.reset();
    tray_controller_.reset();
    icon_service_.reset();
    library_service_.reset();
    island_coordinator_.reset();
    dock_actions_.reset();
    lifecycle_coordinator_.reset();
    UnregisterGlobalHotkey();
    if (host_ != nullptr) {
        DestroyWindow(host_);
        host_ = nullptr;
    }
    graphics_.Shutdown();
    Log::Info("Glasswing 退出");
    Log::Shutdown();
    if (mutex_ != nullptr) {
        CloseHandle(mutex_);
        mutex_ = nullptr;
    }
    if (ole_initialized_) {
        OleUninitialize();
        ole_initialized_ = false;
    }
}

LRESULT CALLBACK App::HostProc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto* create = reinterpret_cast<CREATESTRUCTW*>(lparam);
        auto* app = reinterpret_cast<App*>(create->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
    }
    auto* app = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (app == nullptr) {
        return DefWindowProcW(hwnd, message, wparam, lparam);
    }
    return app->HandleHostMessage(hwnd, message, wparam, lparam);
}

LRESULT App::HandleHostMessage(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == single_instance_message_ && single_instance_message_ != 0) {
        island_coordinator_->ShowIslandFromTray();
        return 0;
    }
    if (message == WM_HOTKEY && static_cast<int>(wparam) == kIslandHotkeyId) {
        ToggleIslandKeyboardEntry();
        return 0;
    }
    if (message == taskbar_created_message_ && taskbar_created_message_ != 0) {
        // Explorer 重启会销毁 OLE 拖放环境与外壳目录：先取消进行中的拖出会话，
        // 再重建托盘、重采环境快照并按新目录重建任务栏模型与图标。
        // 托盘菜单每次打开都按当前偏好重建，图标重新注册后命令仍然有效。
        if (island_) {
            island_->CancelDragOut();
        }
        tray_controller_->OnTaskbarCreated();
        environment_.Invalidate();
        if (catalog_monitor_ != nullptr) {
            catalog_monitor_->OnCatalogInvalidated();
        }
        RebuildDock();
        return 0;
    }
    switch (message) {
        case WM_CLIPBOARDUPDATE:
            clipboard_.OnClipboardUpdate();
            return 0;
        case WM_TIMER:
            if (wparam == kPollTimer) {
                OnPollTimer();
            } else if (wparam == kEntranceDockTimer) {
                lifecycle_coordinator_->OnEntranceDockTimer();
            } else if (wparam == kIslandExitTimer) {
                lifecycle_coordinator_->OnIslandExitTimer();
            } else if (wparam == kCatalogSettleTimer) {
                catalog_monitor_->OnSettleTimer();
            } else if (wparam == kDisplayChangeTimer) {
                lifecycle_coordinator_->OnDisplayChangeTimer();
            } else if (wparam == kMediaEventTimer) {
                KillTimer(host_, kMediaEventTimer);
                media_event_armed_ = false;
                const MediaEventKind kind = media_event_kind_;
                media_event_kind_ = MediaEventKind::Transport;
                // 合并窗口期间状态可能变化：到点按当前可见性与抑制重新裁决
                if (!exiting_ && !shutting_down_ && preferences_.island_visible &&
                    GuardAvailability() == IslandAvailability::Clear) {
                    if (kind == MediaEventKind::Full) {
                        media_.Refresh();
                    } else {
                        media_.RefreshTransport();
                    }
                }
            } else if (wparam == kMediaRecoverTimer) {
                KillTimer(host_, kMediaRecoverTimer);
                media_recover_armed_ = false;
                // 自愈重查：只在服务自报未就绪时布防，成功后不会再有请求
                if (!exiting_ && !shutting_down_ && preferences_.island_visible &&
                    GuardAvailability() == IslandAvailability::Clear) {
                    media_.Refresh();
                }
            } else if (wparam == kClipboardRetryTimer) {
                clipboard_.RetryPending();
            }
            return 0;
        case WM_SETTINGCHANGE: {
            // 任务栏自动隐藏、工作区与主题变化都通过该消息广播，环境快照必须失效重采
            environment_.Invalidate();
            const wchar_t* area = reinterpret_cast<const wchar_t*>(lparam);
            if (area != nullptr &&
                (lstrcmpiW(area, L"WorkArea") == 0 || lstrcmpiW(area, L"Display") == 0)) {
                lifecycle_coordinator_->ScheduleDisplayConfigurationCheck();
            }
            appearance_controller_->OnSystemSettingsChanged(area);
            return 0;
        }
        case WM_DISPLAYCHANGE:
            environment_.Invalidate();
            clipboard_.RefreshMonitorSizes();
            appearance_controller_->OnDisplayChanged();
            return 0;
        case WM_POWERBROADCAST:
            if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
                appearance_controller_->OnResume();
                OnSystemResume();
            }
            return TRUE;
        case WM_CANCELMODE:
            // 模态中断（锁屏、安全桌面、系统拖拽取消）必须收敛当前拖出会话
            if (island_) {
                island_->CancelDragOut();
            }
            return 0;
        case WM_WTSSESSION_CHANGE:
            if (wparam == WTS_SESSION_LOCK) {
                session_locked_ = true;
                SetSessionFrozen(true);
                appearance_controller_->OnSessionChanged();
            } else if (wparam == WTS_SESSION_UNLOCK) {
                session_locked_ = false;
                SetSessionFrozen(input::ShouldFreezeSession({session_locked_, desktop_accessible_}));
                appearance_controller_->OnSessionChanged();
            }
            return 0;
        case msg::kGlobalKey: {
            const bool shift = (lparam & 0x1) != 0;
            HandleGlobalKey(static_cast<UINT>(wparam), shift);
            return 0;
        }
        case msg::kImmersiveChanged:
            island_coordinator_->GuardOnProbeMessage();
            return 0;
        case msg::kEnvironmentChanged:
            // 主屏快照由采集线程更新后统一重算界面几何，界面线程不直接执行跨进程采集
            if (dock_) {
                dock_->ApplyEnvironmentGeometry();
            }
            if (island_) {
                island_->ApplyEnvironmentGeometry();
            }
            return 0;
        case msg::kTrayCallback: {
            const UINT event = static_cast<UINT>(lparam);
            if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
                island_coordinator_->ShowIslandFromTray();
            } else if (event == WM_RBUTTONUP) {
                ShowTrayMenu();
            }
            return 0;
        }
        case msg::kCatalogSnapshot:
            RebuildDock();
            return 0;
        case msg::kCatalogInvalidated:
            catalog_monitor_->OnCatalogInvalidated();
            return 0;
        case msg::kMediaSnapshot:
            if (island_) {
                island_->OnMediaChanged();
            }
            return 0;
        case msg::kMediaEvent:
            // 媒体会话事件只重置合并窗口：抑制与隐藏期不响应，恢复由既有仲裁触发刷新
            if (!exiting_ && !shutting_down_ && preferences_.island_visible &&
                GuardAvailability() == IslandAvailability::Clear) {
                // 完整事件优先：同一窗口内既有传输态又有完整事件时按完整采集处理
                media_event_kind_ = MergeMediaEventKind(
                    media_event_kind_, MediaEventKindFromWparam(static_cast<std::uintptr_t>(wparam)));
                // 已布防时不再推迟：密集事件下合并窗口也必须按最初截止时刻到期
                if (!media_event_armed_ &&
                    SetTimer(host_, kMediaEventTimer, kMediaEventCoalesceMs, nullptr) != 0) {
                    media_event_armed_ = true;
                }
            }
            return 0;
        case msg::kMediaRecover:
            // 服务自报未就绪：布防一次性重查，已在布防中则不推迟既有闹钟
            if (!exiting_ && !shutting_down_ && preferences_.island_visible &&
                GuardAvailability() == IslandAvailability::Clear && !media_recover_armed_) {
                const UINT delay = static_cast<UINT>(ClampRecoverDelayMs(
                    static_cast<std::uint64_t>(wparam), kMediaRecoverMinMs, kMediaRecoverMaxMs));
                if (SetTimer(host_, kMediaRecoverTimer, delay, nullptr) != 0) {
                    media_recover_armed_ = true;
                }
            }
            return 0;
        case msg::kClipboardChanged:
            clipboard_.ApplyPendingResults();
            if (island_) {
                island_->OnClipboardChanged();
            }
            return 0;
        case msg::kClipboardCopyDone:
            // 真实写回结果：只有工作线程确认写入成功才显示「已复制」
            if (island_) {
                island_->OnCopyCompleted();
            }
            return 0;
        case msg::kScreenshotsChanged:
            screenshots_.ApplyPendingResults();
            if (island_) {
                island_->OnScreenshotsChanged();
            }
            return 0;
        case msg::kImagesReady:
            icon_service_->OnImagesReady();
            return 0;
        case msg::kForegroundChanged: {
            // 前台切到其他进程即退出键盘接管：Alt+Tab 或点击其他应用后不得继续吞键。
            // 指针再次在岛上移动时由窗口层重新置真。
            const HWND foreground = GetForegroundWindow();
            DWORD owner_pid = 0;
            if (foreground != nullptr) {
                GetWindowThreadProcessId(foreground, &owner_pid);
            }
            if (owner_pid != GetCurrentProcessId()) {
                input::g_keyboard_capture.store(false, std::memory_order_relaxed);
                input::g_keyboard_entry.store(false, std::memory_order_relaxed);
            }
            if (dock_) {
                dock_->OnForegroundChanged();
            }
            island_coordinator_->GuardRequestProbe();
            return 0;
        }
        case msg::kFileStatusReady:
            if (island_) {
                island_->OnFileStatusChanged();
            }
            return 0;
        case msg::kPinDropReady:
            library_service_->OnPinDropReady();
            return 0;
        case msg::kStagingMoveDone:
            // 拖出移动收尾回投：条目移除与反馈只在真实结果上执行
            library_service_->TakeStagingMoveResults();
            return 0;
        case WM_QUERYENDSESSION:
            lifecycle_coordinator_->HandleSessionEnding();
            return TRUE;
        case WM_ENDSESSION:
            lifecycle_coordinator_->HandleSessionEnded(wparam);
            return 0;
        case WM_CLOSE:
            if (!shutting_down_) {
                BeginExit();
            }
            PostQuitMessage(0);
            return 0;
        case WM_DESTROY:
            host_ = nullptr;
            PostQuitMessage(0);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

void App::OnPollTimer() {
    // 只刷新仍在显示的服务，隐藏的界面不产生后台轮询开销。
    // 媒体状态不在这里刷新：它由系统会话事件与显示边沿驱动，没有周期采集。
    const IslandAvailability availability = GuardAvailability();
    if (preferences_.island_visible) {
        if (availability == IslandAvailability::Clear) {
            // 闲置看护每秒结算一次：纯时间判定，交互与否都由窗口自身状态裁决
            if (island_) {
                island_->TickIdleWatch();
            }
        }
    }
    catalog_monitor_->OnPollTick();
    // 输入桌面可访问性：锁屏、UAC 安全桌面与登录界面都会让该探测失败。
    // 每秒比对一次，只在状态变化时冻结或恢复，避免每次轮询重入界面状态。
    const bool accessible = InputDesktopAccessible();
    if (accessible != desktop_accessible_) {
        desktop_accessible_ = accessible;
        SetSessionFrozen(input::ShouldFreezeSession({session_locked_, desktop_accessible_}));
    }
    const uint64_t now = GetTickCount64();
    // 图标重试与轮询共用同一时钟：退避到期的需求在这里重新提交，不额外增加唤醒。
    if (icon_service_) {
        icon_service_->Tick(now);
    }
}

void App::SetSessionFrozen(bool frozen) {
    if (session_frozen_ == frozen) {
        return;
    }
    session_frozen_ = frozen;
    if (island_) {
        island_->SetSessionFrozen(frozen);
    }
    if (dock_) {
        dock_->SetSessionFrozen(frozen);
    }
    if (frozen) {
        // 冻结时刻的会话必须立即取消：锁屏后 OLE 键状态不再可信
        if (island_) {
            island_->CancelDragOut();
        }
        if (menu_ != nullptr && menu_->open()) {
            menu_->Close();
        }
        input::g_keyboard_capture.store(false, std::memory_order_relaxed);
        input::g_keyboard_entry.store(false, std::memory_order_relaxed);
    }
}

void App::OnSystemResume() {
    // 唤醒自愈：媒体重订阅、目录重采、任务栏与灵动岛瞬态收敛。
    // 睡眠期间不补帧，任何动画都从唤醒时刻重新起算，不按睡眠时长跳变。
    if (media_event_armed_) {
        KillTimer(host_, kMediaEventTimer);
        media_event_armed_ = false;
    }
    // 睡眠期间显示器拓扑、DPI 或工作区可能变化：先失效外壳环境快照，
    // 采集线程立即重采，任务栏与灵动岛在收到新快照后统一重算几何
    environment_.Invalidate();
    media_.Refresh();
    if (dock_ != nullptr) {
        dock_->OnSystemResume();
    }
    if (island_ != nullptr) {
        island_->OnSystemResume();
    }
    if (catalog_monitor_ != nullptr) {
        catalog_monitor_->OnCatalogInvalidated();
    }
    RebuildDock();
}

bool App::InputDesktopAccessible() const {
    HDESK desktop = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
    if (desktop == nullptr) {
        return false;
    }
    CloseDesktop(desktop);
    return true;
}

void App::HandleGlobalKey(UINT vk, bool shift) {
    if (shutting_down_ || exiting_ || session_frozen_) {
        return;
    }
    if (vk == VK_ESCAPE) {
        // 菜单自身持有焦点：交给菜单窗口处理，避免同一次 Esc 被消费两次
        if (menu_ != nullptr && menu_->open()) {
            return;
        }
        if (dock_ != nullptr && dock_->PreviewOpen()) {
            dock_->ClosePreview();
            return;
        }
        if (island_ != nullptr) {
            island_->HandleEscape();
        }
        return;
    }
    // 指针不在岛内且没有纯键盘入口，或键盘接管已退出（前台切走）时不路由导航键
    const bool keyboard_focus =
        input::g_pointer_on_island.load(std::memory_order_relaxed) ||
        input::g_keyboard_entry.load(std::memory_order_relaxed);
    if (!keyboard_focus || !input::g_keyboard_capture.load(std::memory_order_relaxed) ||
        (menu_ != nullptr && menu_->open())) {
        return;
    }
    if (island_ != nullptr) {
        island_->HandleKeyboardKey(vk, shift);
    }
}

void App::InstallKeyboardHook() {
    if (keyboard_hook_ != nullptr) {
        return;
    }
    g_keyboard_host.store(host_);
    keyboard_hook_ = SetWindowsHookExW(WH_KEYBOARD_LL, &App::LowLevelKeyboardProc,
                                       nullptr, 0);
    if (keyboard_hook_ == nullptr) {
        Log::Warn("全局键盘钩子安装失败，Esc 与面板导航不可用");
    }
}

void App::RemoveKeyboardHook() {
    g_keyboard_host.store(nullptr);
    if (keyboard_hook_ != nullptr) {
        UnhookWindowsHookEx(keyboard_hook_);
        keyboard_hook_ = nullptr;
    }
}

void App::RegisterGlobalHotkey() {
    if (host_ == nullptr || hotkey_registered_) {
        return;
    }
    if (RegisterHotKey(host_, kIslandHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT,
                       VK_SPACE) == FALSE) {
        Log::Warn("全局热键 Ctrl+Alt+Space 注册失败");
        MessageBoxW(host_, i18n::Text(i18n::StringId::HotkeyUnavailable), kAppName,
                    MB_OK | MB_ICONWARNING);
        return;
    }
    hotkey_registered_ = true;
}

void App::UnregisterGlobalHotkey() {
    if (!hotkey_registered_ || host_ == nullptr) {
        return;
    }
    UnregisterHotKey(host_, kIslandHotkeyId);
    hotkey_registered_ = false;
}

void App::ToggleIslandKeyboardEntry() {
    if (island_ == nullptr || exiting_ || shutting_down_ || session_frozen_) {
        return;
    }
    island_->ToggleKeyboardEntry();
}

LRESULT CALLBACK App::LowLevelKeyboardProc(int code, WPARAM wparam, LPARAM lparam) {
    if (code != HC_ACTION) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    const auto* key = reinterpret_cast<KBDLLHOOKSTRUCT*>(lparam);
    if (key == nullptr) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    const bool down = wparam == WM_KEYDOWN || wparam == WM_SYSKEYDOWN;
    if (!down) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    const UINT vk = key->vkCode;
    const bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    const bool nav_key = vk == VK_TAB || vk == VK_LEFT || vk == VK_RIGHT ||
                         vk == VK_UP || vk == VK_DOWN || vk == VK_RETURN;
    const bool escape = vk == VK_ESCAPE;
    if (!nav_key && !escape) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    HWND host = g_keyboard_host.load();
    if (host != nullptr) {
        PostMessageW(host, msg::kGlobalKey, vk, shift ? 0x1 : 0);
    }
    // 消费条件：仅岛展开、菜单未打开、指针位于岛内且无 Alt/Win 组合时接管导航键。
    // 指针离开即放行，避免面板展开后用户切到其他应用仍被吞键；复制/剪切只路由不消费。
    const bool alt_or_win = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0 ||
                            (GetAsyncKeyState(VK_LWIN) & 0x8000) != 0 ||
                            (GetAsyncKeyState(VK_RWIN) & 0x8000) != 0;
    if (alt_or_win) {
        return CallNextHookEx(nullptr, code, wparam, lparam);
    }
    if (nav_key && input::g_keyboard_capture.load(std::memory_order_relaxed) &&
        (input::g_pointer_on_island.load(std::memory_order_relaxed) ||
         input::g_keyboard_entry.load(std::memory_order_relaxed)) &&
        !input::g_menu_open.load(std::memory_order_relaxed) &&
        GetCapture() == nullptr) {
        return 1;
    }
    return CallNextHookEx(nullptr, code, wparam, lparam);
}

void App::SetDockVisible(bool visible) {
    if (exiting_ || preferences_.dock_visible == visible) {
        return;
    }
    preferences_.dock_visible = visible;
    library_service_->QueuePreferencesSave();
    if (!dock_) {
        return;
    }
    if (visible) {
        dock_->ShowAnimated();
        catalog_.Refresh(true);
    } else {
        dock_->HideAnimated();
    }
}

void App::SetAppearance(ThemeKind kind) {
    if (lifecycle_coordinator_->Exiting() || appearance_controller_->kind() == kind) {
        return;
    }
    appearance_controller_->SetThemeKind(kind);
    library_service_->QueuePreferencesSave();
}

void App::SetLanguage(i18n::LanguagePreference preference) {
    if (lifecycle_coordinator_->Exiting()) {
        return;
    }
    preferences_.language = i18n::LanguagePreferenceValue(preference);
    i18n::SetCurrentLanguage(i18n::EffectiveLanguage(preference));
    QueuePreferencesSave();
    BroadcastLanguageChanged();
    // 目录快照内含按语言解析的应用名回退：立即失效重采，避免旧语种保留到下一次轮询
    catalog_.Refresh(true);
    // 任务栏模型内含按语言解析的显示名回退：切换后按新语言重建一次
    RebuildDock();
}

void App::BroadcastLanguageChanged() {
    // 全局广播：本进程全部顶层窗口（含已打开菜单、提示与预览宿主）统一重绘；
    // 停帧窗口只登记待办，由收口后的首次刷新统一结算
    EnumWindows(
        [](HWND window, LPARAM) -> BOOL {
            DWORD process_id = 0;
            GetWindowThreadProcessId(window, &process_id);
            if (process_id == GetCurrentProcessId()) {
                PostMessageW(window, msg::kLanguageChanged, 0, 0);
            }
            return TRUE;
        },
        0);
}

void App::BeginExit() {
    lifecycle_coordinator_->SetExiting(true);
    island_coordinator_->OnExitBegin();
}

void App::RebuildDock() {
    if (!dock_) {
        return;
    }
    const auto snapshot = catalog_.Current();
    DockModel model =
        BuildDockModel(library_service_->pinned(), snapshot.get(), *icons_, kShellIconBitmapSize);
    // 视口是应用图标的唯一消费者：缺图标的条目在这里显式声明给图标服务，
    // 由其按退避重试补齐，不依赖固定项预载是否恰好覆盖到该身份形式。
    std::vector<IconNeed> needs;
    for (const auto& app : model.apps) {
        if (app.icon) {
            continue;
        }
        IconNeed need;
        need.source = DockIconSource(app);
        need.aumid = app.aumid;
        need.size = kShellIconBitmapSize;
        if (need.source.empty() && need.aumid.empty()) {
            continue;
        }
        needs.push_back(std::move(need));
    }
    icon_service_->SyncDockNeeds(needs);
    dock_->SetModel(std::move(model));
}

void App::ShowTrayMenu() {
    const int command = tray_controller_->BuildMenu();
    if (command == kTrayCommandIsland) {
        island_coordinator_->SetIslandVisible(!preferences_.island_visible);
    } else if (command == kTrayCommandDock) {
        SetDockVisible(!preferences_.dock_visible);
    } else if (command >= kThemeMenuCommandFirst && command <= kThemeMenuCommandLast) {
        SetAppearance(ThemeKindForCommand(command));
    } else if (command >= kLanguageMenuCommandFirst && command <= kLanguageMenuCommandLast) {
        SetLanguage(LanguagePreferenceForCommand(command));
    } else if (command == kTrayCommandAutostart) {
        if (!autostart::SetEnabled(!autostart::IsEnabled())) {
            MessageBoxW(host_, i18n::Text(i18n::StringId::AutostartWriteFailed), kAppName,
                        MB_OK | MB_ICONWARNING);
        }
    } else if (command == kTrayCommandExit) {
        BeginExit();
        PostQuitMessage(0);
    }
}

bool App::GuardPresent() const {
    return island_coordinator_ && island_coordinator_->GuardPresent();
}

bool App::GuardEnabled() const {
    return island_coordinator_ && island_coordinator_->GuardEnabled();
}

IslandAvailability App::GuardAvailability() const {
    return island_coordinator_ ? island_coordinator_->GuardAvailability()
                               : IslandAvailability::Clear;
}

ImmersiveSnapshot App::GuardSnapshot() const {
    return island_coordinator_ ? island_coordinator_->GuardSnapshot() : ImmersiveSnapshot{};
}

void App::GuardRequestProbe() {
    if (island_coordinator_) {
        island_coordinator_->GuardRequestProbe();
    }
}

void App::GuardNotifyDisplayConfigurationChanged() {
    if (island_coordinator_) {
        island_coordinator_->GuardNotifyDisplayConfigurationChanged();
    }
}

void App::OnIslandExitCancelled() {
    if (island_coordinator_) {
        island_coordinator_->OnExitCancelled();
    }
}

bool App::SettleStartupIsland() {
    return island_coordinator_ && island_coordinator_->SettleStartupPending();
}

void App::QueuePreferencesSave() {
    if (library_service_) {
        library_service_->QueuePreferencesSave();
    }
}

void App::ScheduleDisplayConfigurationCheck() {
    if (lifecycle_coordinator_) {
        lifecycle_coordinator_->ScheduleDisplayConfigurationCheck();
    }
}

ThemeKind App::Appearance() const {
    return appearance_controller_ ? appearance_controller_->kind() : ThemeKind::Glass;
}

const PinnedStore& App::Pinned() const {
    return library_service_->pinned();
}

void App::DockLaunch(const DockApp& app) {
    dock_actions_->DockLaunch(app);
}

void App::DockActivate(const DockApp& app) {
    dock_actions_->DockActivate(app);
}

void App::DockActivateWindow(HWND window) {
    dock_actions_->DockActivateWindow(window);
}

void App::DockCloseWindows(const std::vector<RunningWindow>& windows) {
    dock_actions_->DockCloseWindows(windows);
}

void App::DockReveal(const std::wstring& target) {
    dock_actions_->DockReveal(target);
}

void App::DockPin(const DockApp& app) {
    library_service_->DockPin(app);
}

void App::DockUnpin(const std::wstring& key) {
    library_service_->DockUnpin(key);
}

void App::DockMovePinned(int from, int to) {
    library_service_->DockMovePinned(from, to);
}

void App::DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index) {
    library_service_->DockAddDroppedPaths(paths, insert_index);
}

int RunApplication() {
    App app;
    return app.Run(GetModuleHandleW(nullptr));
}

}  // namespace gw
