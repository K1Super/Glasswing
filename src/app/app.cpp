#include "app/app.h"

#include "app/app_constants.h"
#include "app/catalog_monitor.h"
#include "app/dock_actions.h"
#include "app/icon_service.h"
#include "app/island_coordinator.h"
#include "app/library_service.h"
#include "app/lifecycle_coordinator.h"
#include "app/scene_controller.h"
#include "app/support/lifecycle_support.h"
#include "app/theme_menu.h"
#include "app/tray_controller.h"

#include "base/log.h"
#include "base/messages.h"
#include "base/win_util.h"
#include "base/window_classes.h"
#include "platform/shell/autostart.h"
#include "platform/shell/shortcut.h"
#include "shell/single_instance.h"
#include "ui/island/island_window.h"
#include "ui/overlay/menu_window.h"
#include "ui/overlay/tooltip_window.h"

#include <objbase.h>
#include <shobjidl.h>
#include <wtsapi32.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace gw {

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
    host_services_.on_occlusion_changed = [this](bool value) { OnOcclusionChanged(value); };
    host_services_.sync_backdrop_probe = [this] { SyncBackdropProbe(); };
    host_services_.update_probe_state = [this] { UpdateProbeState(); };
    host_services_.request_scene_sample = [this] { RequestSceneSample(); };
    host_services_.reset_scene_baselines = [this] { ResetSceneBaselines(); };
    host_services_.reset_island_governor = [this] { ResetIslandGovernor(); };
    host_services_.clear_island_scene_for_suppression = [this] {
        ClearIslandSceneForSuppression();
    };
    host_services_.settle_deferred_scene_apply = [this] { SettleDeferredSceneApply(); };
    host_services_.queue_preferences_save = [this] { QueuePreferencesSave(); };
    host_services_.preload_pinned_icons = [this] { PreloadPinnedIcons(); };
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
    scene_controller_ = std::make_unique<SceneController>(host_services_);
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
    file_status_ = std::make_unique<FileStatusCache>();
    host_services_.file_status = file_status_.get();
    ThemeKind stored_appearance = ThemeKind::Adaptive;
    if (!ParseThemePreference(preferences_.appearance, &stored_appearance)) {
        // 损坏或未知主题键回退默认，不阻断启动。
        stored_appearance = ThemeKind::Adaptive;
        preferences_.appearance = ThemePreferenceValue(stored_appearance);
    }
    scene_controller_->InitializeAppearance(stored_appearance, DetectSystemTone());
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
    }
    island_->OnStagingChanged();
    media_.Refresh(true);
    RebuildDock();
    icon_service_->PreloadPinnedIcons();
    scene_controller_->ApplyAppearance(true, false);

    tray_controller_->Add();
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
    return true;
}

bool App::CreateUi() {
    menu_ = std::make_unique<MenuWindow>(graphics_);
    if (!menu_->CreateInstance()) {
        return false;
    }
    tooltip_ = std::make_unique<TooltipWindow>(graphics_);
    host_services_.tooltip = tooltip_.get();
    if (!tooltip_->CreateInstance()) {
        return false;
    }
    dock_ = std::make_unique<DockWindow>(graphics_, *this, *icons_, environment_);
    host_services_.dock = dock_.get();
    if (!dock_->CreateInstance()) {
        return false;
    }
    dock_->AttachMenu(menu_.get());
    dock_->AttachTooltip(tooltip_.get());

    host_services_.menu = menu_.get();
    island_ = std::make_unique<IslandWindow>(graphics_, media_, clipboard_, screenshots_,
                                             library_service_->staging(), *icons_, environment_,
                                             *file_status_);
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
        library->AddStagedFiles(paths);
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
    island_->SetActions(std::move(actions));
    return true;
}

void App::Shutdown() {
    if (shutting_down_) {
        return;
    }
    shutting_down_ = true;
    environment_.Stop();
    if (host_ != nullptr) {
        KillTimer(host_, kPollTimer);
        KillTimer(host_, kEntranceDockTimer);
        KillTimer(host_, kIslandExitTimer);
        KillTimer(host_, kDisplayChangeTimer);
        KillTimer(host_, kSceneTimer);
        KillTimer(host_, kMediaEventTimer);
        WTSUnRegisterSessionNotification(host_);
        if (lifecycle_coordinator_) {
            lifecycle_coordinator_->DisarmTimers();
        }
        if (scene_controller_) {
            scene_controller_->DisarmRequest();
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
    if (scene_controller_) {
        scene_controller_->StopProbe();
    }
    dock_.reset();
    island_.reset();
    tooltip_.reset();
    menu_.reset();
    file_status_.reset();
    // 回调源与窗口均已停止，显式释放各模块
    scene_controller_.reset();
    catalog_monitor_.reset();
    tray_controller_.reset();
    icon_service_.reset();
    library_service_.reset();
    island_coordinator_.reset();
    dock_actions_.reset();
    lifecycle_coordinator_.reset();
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
    if (message == taskbar_created_message_ && taskbar_created_message_ != 0) {
        tray_controller_->OnTaskbarCreated();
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
            } else if (wparam == kSceneTimer) {
                scene_controller_->OnSceneTimer();
            } else if (wparam == kMediaEventTimer) {
                KillTimer(host_, kMediaEventTimer);
                // 合并窗口期间状态可能变化：到点按当前可见性与抑制重新裁决
                if (!exiting_ && !shutting_down_ && preferences_.island_visible &&
                    GuardAvailability() == IslandAvailability::Clear) {
                    media_.Refresh(true);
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
            scene_controller_->OnSystemSettingsChanged(area);
            return 0;
        }
        case WM_DISPLAYCHANGE:
            environment_.Invalidate();
            clipboard_.RefreshMonitorSizes();
            scene_controller_->OnDisplayChanged();
            return 0;
        case WM_POWERBROADCAST:
            if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
                scene_controller_->OnResume();
            }
            return TRUE;
        case WM_WTSSESSION_CHANGE:
            if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
                scene_controller_->OnSessionChanged();
            }
            return 0;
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
            scene_controller_->RequestSceneSample();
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
                SetTimer(host_, kMediaEventTimer, kMediaEventCoalesceMs, nullptr);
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
        case msg::kForegroundChanged:
            if (dock_) {
                dock_->OnForegroundChanged();
            }
            // 前台应用变化意味着窗口背后的场景变化，环境光需要立即复核。
            scene_controller_->RequestSceneSample();
            island_coordinator_->GuardRequestProbe();
            return 0;
        case msg::kSceneSampleReady:
            scene_controller_->ApplySceneSamples();
            return 0;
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
    const IslandAvailability availability = GuardAvailability();
    if (preferences_.island_visible) {
        if (availability == IslandAvailability::Clear) {
            media_.Refresh();
            // 闲置看护每秒结算一次：纯时间判定，交互与否都由窗口自身状态裁决
            if (island_) {
                island_->TickIdleWatch();
            }
        }
    }
    catalog_monitor_->OnPollTick();
    const uint64_t now = GetTickCount64();
    scene_controller_->OnPollTick(now);
}

void App::SetDockVisible(bool visible) {
    if (exiting_ || preferences_.dock_visible == visible) {
        return;
    }
    preferences_.dock_visible = visible;
    library_service_->QueuePreferencesSave();
    island_coordinator_->SyncImmersiveGuardEnabled();
    scene_controller_->SyncBackdropProbe();
    scene_controller_->UpdateProbeState();
    scene_controller_->RequestSceneSample();
    if (!dock_) {
        return;
    }
    if (visible) {
        dock_->ShowAnimated();
        catalog_.Refresh(true);
        scene_controller_->RequestSceneSample();
    } else {
        dock_->HideAnimated();
    }
}

void App::SetAppearance(ThemeKind kind) {
    if (lifecycle_coordinator_->Exiting() || scene_controller_->appearance() == kind) {
        return;
    }
    scene_controller_->SetThemeKind(kind);
    library_service_->QueuePreferencesSave();
    island_coordinator_->SyncImmersiveGuardEnabled();
    scene_controller_->ApplyAppearance(true, true);
    scene_controller_->SyncBackdropProbe();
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
    DockModel model = BuildDockModel(library_service_->pinned(), snapshot.get(), *icons_, 96);
    dock_->SetModel(std::move(model));
    // 任务栏宽度随模型变化，外沿环带需要按新矩形重新取样。
    scene_controller_->RequestSceneSample();
}

void App::ShowTrayMenu() {
    const int command = tray_controller_->BuildMenu();
    if (command == kTrayCommandIsland) {
        island_coordinator_->SetIslandVisible(!preferences_.island_visible);
    } else if (command == kTrayCommandDock) {
        SetDockVisible(!preferences_.dock_visible);
    } else if (command >= kThemeMenuCommandFirst && command <= kThemeMenuCommandLast) {
        SetAppearance(ThemeKindForCommand(command));
    } else if (command == kTrayCommandAutostart) {
        if (!autostart::SetEnabled(!autostart::IsEnabled())) {
            MessageBoxW(host_, L"开机自启设置未能写入，请检查当前用户权限后重试。", kAppName,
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

void App::OnOcclusionChanged(bool session_occluding) {
    if (scene_controller_) {
        scene_controller_->OnOcclusionChanged(session_occluding);
    }
}

void App::SyncBackdropProbe() {
    if (scene_controller_) {
        scene_controller_->SyncBackdropProbe();
    }
}

void App::UpdateProbeState() {
    if (scene_controller_) {
        scene_controller_->UpdateProbeState();
    }
}

void App::RequestSceneSample() {
    if (scene_controller_) {
        scene_controller_->RequestSceneSample();
    }
}

void App::ResetSceneBaselines() {
    if (scene_controller_) {
        scene_controller_->ResetSceneBaselines();
    }
}

void App::ResetIslandGovernor() {
    if (scene_controller_) {
        scene_controller_->ResetIslandGovernor();
    }
}

void App::ClearIslandSceneForSuppression() {
    if (scene_controller_) {
        scene_controller_->ClearIslandSceneForSuppression();
    }
}

void App::SettleDeferredSceneApply() {
    if (scene_controller_) {
        scene_controller_->SettleDeferredSceneApply();
    }
}

void App::QueuePreferencesSave() {
    if (library_service_) {
        library_service_->QueuePreferencesSave();
    }
}

void App::PreloadPinnedIcons() {
    if (icon_service_) {
        icon_service_->PreloadPinnedIcons();
    }
}

void App::ScheduleDisplayConfigurationCheck() {
    if (lifecycle_coordinator_) {
        lifecycle_coordinator_->ScheduleDisplayConfigurationCheck();
    }
}

ThemeKind App::Appearance() const {
    return scene_controller_ ? scene_controller_->appearance() : ThemeKind::Adaptive;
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
