#include "app/app.h"

#include "app/messages.h"
#include "platform/app_identity.h"
#include "platform/autostart.h"
#include "platform/log.h"
#include "platform/shell_icon.h"
#include "platform/shortcut.h"
#include "platform/win_util.h"
#include "shell/single_instance.h"
#include "ui/island/island_window.h"
#include "ui/taskbar/menu_window.h"
#include "ui/taskbar/tooltip_window.h"

#include <gdiplus.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <cstdio>
#include <memory>
#include <vector>

namespace gw {
namespace {

constexpr UINT kPollTimer = 1;
constexpr UINT kTrayIconId = 1;
constexpr int kTrayCommandIsland = 1;
constexpr int kTrayCommandDock = 2;
constexpr int kTrayCommandAutostart = 3;
constexpr int kTrayCommandExit = 4;
constexpr uint64_t kIconRetryCooldownMs = 30000;

unsigned RemainingMs(uint64_t deadline) {
    const uint64_t now = GetTickCount64();
    return now >= deadline ? 0u : static_cast<unsigned>(deadline - now);
}

// 无法解析的存储文件先备份再继续：宁可让用户恢复旧数据，也不能被后续保存静默覆盖
void PreserveUnreadableStore(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t suffix[64]{};
    swprintf_s(suffix, L".corrupt-%04u%02u%02u-%02u%02u%02u", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    const std::wstring backup = path + suffix;
    if (MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
        Log::Warn("存储文件无法解析，已备份: " + WideToUtf8(backup));
    } else {
        Log::Warn("存储文件无法解析且备份失败: " + WideToUtf8(path));
    }
}

HICON CreateBrandIcon(int size) {
    Gdiplus::GdiplusStartupInput input;
    ULONG_PTR token = 0;
    if (Gdiplus::GdiplusStartup(&token, &input, nullptr) != Gdiplus::Ok) {
        return nullptr;
    }
    HICON icon = nullptr;
    {
        Gdiplus::Bitmap bitmap(size, size, PixelFormat32bppARGB);
        Gdiplus::Graphics graphics(&bitmap);
        graphics.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        graphics.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHighQuality);
        graphics.Clear(Gdiplus::Color(0, 0, 0, 0));
        const float scale = static_cast<float>(size) / 128.0f;
        auto point = [scale](float x, float y) {
            return Gdiplus::PointF(x * scale, y * scale);
        };
        Gdiplus::GraphicsPath wings;
        wings.SetFillMode(Gdiplus::FillModeWinding);
        auto add_wing = [&](bool upper, bool mirrored) {
            const float mirror = mirrored ? -1.0f : 1.0f;
            const float shift = mirrored ? 128.0f : 0.0f;
            auto at = [&](float x, float y) { return point(shift + mirror * x, y); };
            wings.StartFigure();
            if (upper) {
                wings.AddBezier(at(61, 45), at(46, 34), at(28, 20), at(11, 11));
                wings.AddBezier(at(11, 11), at(8.5f, 9.5f), at(6.5f, 12), at(7.5f, 15));
                wings.AddBezier(at(7.5f, 15), at(10.5f, 26), at(15, 38), at(22, 48));
                wings.AddBezier(at(22, 48), at(30, 57), at(43, 61), at(53, 58));
                wings.AddBezier(at(53, 58), at(57.5f, 56.5f), at(59.5f, 51), at(60, 45));
            } else {
                wings.AddBezier(at(59, 61), at(48, 60.5f), at(37, 65), at(30, 72));
                wings.AddBezier(at(30, 72), at(23, 79), at(21, 90), at(27, 99));
                wings.AddBezier(at(27, 99), at(33, 107), at(45, 107), at(53, 100));
                wings.AddBezier(at(53, 100), at(58, 94), at(60, 86), at(60, 78));
                wings.AddBezier(at(60, 78), at(60.3f, 72), at(60.2f, 66), at(59, 61));
            }
            wings.CloseFigure();
        };
        add_wing(true, false);
        add_wing(false, false);
        add_wing(true, true);
        add_wing(false, true);

        Gdiplus::GraphicsPath body;
        body.StartFigure();
        body.AddBezier(point(60.4f, 40), point(60.4f, 35), point(61.8f, 32), point(64, 32));
        body.AddBezier(point(64, 32), point(66.2f, 32), point(67.6f, 35), point(67.6f, 40));
        body.AddBezier(point(67.6f, 40), point(67.6f, 52), point(66.4f, 76), point(64, 96));
        body.AddBezier(point(64, 96), point(61.6f, 76), point(60.4f, 52), point(60.4f, 40));
        body.CloseFigure();

        Gdiplus::LinearGradientBrush brush(point(64, 0), point(64, 128),
                                           Gdiplus::Color(255, 56, 214, 255),
                                           Gdiplus::Color(255, 255, 123, 200));
        Gdiplus::Color colors[4] = {
            Gdiplus::Color(255, 56, 214, 255),
            Gdiplus::Color(255, 108, 125, 255),
            Gdiplus::Color(255, 184, 108, 255),
            Gdiplus::Color(255, 255, 123, 200),
        };
        Gdiplus::REAL positions[4] = {0.0f, 0.35f, 0.68f, 1.0f};
        brush.SetInterpolationColors(colors, positions, 4);
        graphics.FillPath(&brush, &wings);
        graphics.FillPath(&brush, &body);
        bitmap.GetHICON(&icon);
    }
    Gdiplus::GdiplusShutdown(token);
    return icon;
}

// 安装器与卸载器以 --quit 请求常驻实例正常退出：
// 走窗口消息完成完整关闭流程，覆盖或删除文件前不会残留进程占用。
bool HasQuitArgument() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool quit = false;
    if (argv != nullptr) {
        for (int i = 1; i < argc; ++i) {
            if (_wcsicmp(argv[i], L"--quit") == 0) {
                quit = true;
                break;
            }
        }
        LocalFree(argv);
    }
    return quit;
}

void RequestRunningInstanceQuit() {
    if (FindWindowW(kHostClass, nullptr) == nullptr) {
        return;
    }
    PostMessageW(FindWindowW(kHostClass, nullptr), WM_CLOSE, 0, 0);
    // 有界等待：宿主窗口被销毁即代表关闭流程已走完，文件句柄全部释放
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (FindWindowW(kHostClass, nullptr) == nullptr) {
            return;
        }
        Sleep(50);
    }
}

void ActivateTopLevelWindow(HWND window) {
    if (window == nullptr || !IsWindow(window)) {
        return;
    }
    if (IsIconic(window) != FALSE) {
        ShowWindow(window, SW_RESTORE);
    } else {
        ShowWindow(window, SW_SHOW);
    }
    HWND foreground = GetForegroundWindow();
    const DWORD foreground_thread =
        foreground != nullptr ? GetWindowThreadProcessId(foreground, nullptr) : 0;
    const DWORD current_thread = GetCurrentThreadId();
    const bool attached = foreground_thread != 0 && foreground_thread != current_thread &&
                          AttachThreadInput(current_thread, foreground_thread, TRUE) != FALSE;
    SetForegroundWindow(window);
    BringWindowToTop(window);
    if (attached) {
        AttachThreadInput(current_thread, foreground_thread, FALSE);
    }
    if (GetForegroundWindow() != window) {
        SwitchToThisWindow(window, TRUE);
    }
}

}  // namespace

struct App::PinDropResult {
    std::vector<LaunchEntry> entries;
    int insert_index{0};
};

App::App() = default;

App::~App() {
    Shutdown();
}

int App::Run(HINSTANCE instance) {
    instance_ = instance;
    if (HasQuitArgument()) {
        RequestRunningInstanceQuit();
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const HRESULT ole = OleInitialize(nullptr);
    ole_initialized_ = SUCCEEDED(ole);
    if (FAILED(ole) && ole != RPC_E_CHANGED_MODE) {
        return 1;
    }
    SetCurrentProcessExplicitAppUserModelID(L"Glasswing.Desktop");

    Log::Initialize(Log::DefaultPath());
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
    if (instance_state == SingleInstanceState::Failed) {
        Log::Error("单实例互斥体创建失败 error=" + std::to_string(GetLastError()));
        if (ole_initialized_) {
            OleUninitialize();
            ole_initialized_ = false;
        }
        return 1;
    }

    Log::Info("Glasswing 启动");
    root_ = PathJoin(GetLocalAppDataDir(), kAppName);
    EnsureDirectory(root_);

    if (!preferences_.Load(SettingsPath())) {
        PreserveUnreadableStore(SettingsPath());
    }
    if (!pinned_.Load(PinnedPath())) {
        PreserveUnreadableStore(PinnedPath());
    }
    if (!staging_.Load(StagingPath())) {
        PreserveUnreadableStore(StagingPath());
    }
    persistence_ = std::make_unique<Persistence>();
    file_status_ = std::make_unique<FileStatusCache>();
    theme_ = DetectSystemTheme();
    palette_ = MakePalette(theme_);
    single_instance_message_ = RegisterWindowMessageW(msg::kSingleInstanceMessage);
    taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");

    if (!CreateHostWindow()) {
        Log::Error("宿主窗口创建失败");
        Shutdown();
        return 1;
    }
    if (!graphics_.Initialize()) {
        Log::Error("图形初始化失败");
        Shutdown();
        return 1;
    }

    const HWND host = host_;
    icon_job_ = std::make_unique<AsyncJob>(
        [host]() { PostMessageW(host, msg::kImagesReady, 0, 0); });
    action_job_ = std::make_unique<AsyncJob>();
    pin_job_ = std::make_unique<AsyncJob>();

    if (!CreateUi()) {
        Log::Error("界面创建失败");
        Shutdown();
        return 1;
    }

    media_.SetNotifyWindow(host_);
    if (file_status_) {
        file_status_->SetNotifyWindow(host_);
    }
    catalog_.Start(host_, icons_);
    clipboard_.Start(host_, root_);
    island_->OnStagingChanged();
    media_.Refresh(true);
    RebuildDock();
    PreloadPinnedIcons();
    ApplyTheme(true);

    if (preferences_.dock_visible) {
        dock_->ShowAnimated();
    }
    if (preferences_.island_visible) {
        island_->ShowIsland();
    }
    AddTrayIcon();
    SetTimer(host_, kPollTimer, 1000, nullptr);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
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
    return true;
}

bool App::CreateUi() {
    menu_ = std::make_unique<MenuWindow>(graphics_, palette_);
    if (!menu_->CreateInstance()) {
        return false;
    }
    tooltip_ = std::make_unique<TooltipWindow>(graphics_);
    if (!tooltip_->CreateInstance()) {
        return false;
    }
    dock_ = std::make_unique<DockWindow>(graphics_, *this, *icons_, theme_, environment_);
    if (!dock_->CreateInstance()) {
        return false;
    }
    dock_->AttachMenu(menu_.get());
    dock_->AttachTooltip(tooltip_.get());

    island_ = std::make_unique<IslandWindow>(graphics_, media_, clipboard_, staging_, *icons_,
                                             environment_, *file_status_, theme_);
    if (!island_->CreateInstance()) {
        return false;
    }
    IslandActions actions;
    actions.add_files = [this](const std::vector<std::wstring>& paths) {
        AddStagedFiles(paths);
    };
    actions.remove_file = [this](const std::wstring& path) {
        if (staging_.Remove(path)) {
            if (file_status_) {
                file_status_->Forget(path);
            }
            QueueStagingSave();
            island_->OnStagingChanged();
        }
    };
    actions.clear_files = [this]() {
        if (file_status_) {
            for (const auto& path : staging_.items()) {
                file_status_->Forget(path);
            }
        }
        staging_.Clear();
        QueueStagingSave();
        island_->OnStagingChanged();
    };
    actions.open_path = [this](const std::wstring& path) {
        if (action_job_ && !action_job_->SubmitCommand([path]() { OpenPath(path); })) {
            Log::Warn("打开文件任务被丢弃（队列已满）: " + WideToUtf8(path));
        }
    };
    actions.reveal_path = [this](const std::wstring& path) {
        if (action_job_ && !action_job_->SubmitCommand([path]() { RevealPath(path); })) {
            Log::Warn("定位文件任务被丢弃（队列已满）: " + WideToUtf8(path));
        }
    };
    actions.ensure_file_icon = [this](const std::wstring& path) { QueueFileIcon(path); };
    island_->SetActions(std::move(actions));
    return true;
}

void App::Shutdown() {
    if (shutting_down_) {
        return;
    }
    shutting_down_ = true;
    if (host_ != nullptr) {
        KillTimer(host_, kPollTimer);
    }
    RemoveTrayIcon();

    // 先统一发出停止信号，让全部工作线程并行收尾，再在统一预算内等待。
    // 串行逐个等待 2 秒会把退出拖到十几秒，期间界面线程完全不响应。
    clipboard_.RequestStop();
    catalog_.RequestStop();
    media_.RequestStop();
    if (file_status_) {
        file_status_->RequestStop();
    }
    if (icon_job_) {
        icon_job_->RequestStop();
    }
    if (action_job_) {
        action_job_->RequestStop();
    }
    if (pin_job_) {
        pin_job_->RequestStop();
    }

    const uint64_t deadline = GetTickCount64() + 2000;
    clipboard_.WaitStopped(RemainingMs(deadline));
    catalog_.WaitStopped(RemainingMs(deadline));
    media_.WaitStopped(RemainingMs(deadline));
    if (file_status_) {
        file_status_->WaitStopped(RemainingMs(deadline));
    }
    if (icon_job_) {
        icon_job_->JoinFor(RemainingMs(deadline));
    }
    if (action_job_) {
        action_job_->JoinFor(RemainingMs(deadline));
    }
    if (pin_job_) {
        pin_job_->JoinFor(RemainingMs(deadline));
    }
    if (persistence_) {
        persistence_->Flush();
    }

    icon_job_.reset();
    action_job_.reset();
    pin_job_.reset();
    {
        std::lock_guard<std::mutex> lock(pin_mutex_);
        pin_results_.clear();
    }
    dock_.reset();
    island_.reset();
    tooltip_.reset();
    menu_.reset();
    file_status_.reset();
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
        ShowIslandFromTray();
        return 0;
    }
    if (message == taskbar_created_message_ && taskbar_created_message_ != 0) {
        // 资源管理器重启后托盘图标会消失，需要重新注册。
        tray_added_ = false;
        AddTrayIcon();
        return 0;
    }
    switch (message) {
        case WM_CLIPBOARDUPDATE:
            clipboard_.OnClipboardUpdate();
            return 0;
        case WM_TIMER:
            if (wparam == kPollTimer) {
                OnPollTimer();
            } else if (wparam == kClipboardRetryTimer) {
                clipboard_.RetryPending();
            }
            return 0;
        case WM_SETTINGCHANGE: {
            // 任务栏自动隐藏、工作区与主题变化都通过该消息广播，环境快照必须失效重采
            environment_.Invalidate();
            const wchar_t* area = reinterpret_cast<const wchar_t*>(lparam);
            if (area == nullptr || lstrcmpiW(area, L"ImmersiveColorSet") == 0 ||
                lstrcmpiW(area, L"HighContrast") == 0 ||
                lstrcmpiW(area, L"Accessibility") == 0) {
                ApplyTheme(true);
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
            environment_.Invalidate();
            return 0;
        case msg::kTrayCallback: {
            const UINT event = static_cast<UINT>(lparam);
            if (event == WM_LBUTTONUP || event == WM_LBUTTONDBLCLK) {
                ShowIslandFromTray();
            } else if (event == WM_RBUTTONUP) {
                ShowTrayMenu();
            }
            return 0;
        }
        case msg::kCatalogSnapshot:
            RebuildDock();
            return 0;
        case msg::kMediaSnapshot:
            if (island_) {
                island_->OnMediaChanged();
            }
            return 0;
        case msg::kClipboardChanged:
            clipboard_.ApplyPendingResults();
            if (island_) {
                island_->OnClipboardChanged();
            }
            return 0;
        case msg::kImagesReady:
            pending_icons_.clear();
            PreloadPinnedIcons();
            RebuildDock();
            if (island_) {
                island_->OnImagesReady();
            }
            return 0;
        case msg::kFileStatusReady:
            if (island_) {
                island_->OnFileStatusChanged();
            }
            return 0;
        case msg::kPinDropReady: {
            std::vector<std::unique_ptr<PinDropResult>> results;
            {
                std::lock_guard<std::mutex> lock(pin_mutex_);
                results.swap(pin_results_);
            }
            for (auto& result : results) {
                if (result) {
                    ApplyPinDropResult(*result);
                }
            }
            return 0;
        }
        case WM_QUERYENDSESSION:
            return TRUE;
        case WM_ENDSESSION:
            if (wparam != 0) {
                PostQuitMessage(0);
            }
            return 0;
        case WM_CLOSE:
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
    if (preferences_.island_visible) {
        media_.Refresh();
        // 闲置看护每秒结算一次：纯时间判定，交互与否都由窗口自身状态裁决
        if (island_) {
            island_->TickIdleWatch();
        }
    }
    if (preferences_.dock_visible) {
        catalog_.Refresh();
    }
}

void App::ApplyTheme(bool force) {
    const Theme next = DetectSystemTheme();
    if (!force && theme_applied_ && next == theme_) {
        return;
    }
    theme_ = next;
    palette_ = MakePalette(theme_);
    theme_applied_ = true;
    if (dock_) {
        dock_->SetTheme(theme_);
    }
    if (menu_) {
        menu_->SetPalette(palette_);
    }
    if (tooltip_) {
        tooltip_->SetPalette(palette_);
    }
    if (island_) {
        island_->SetTheme(theme_);
    }
}

void App::RebuildDock() {
    if (!dock_) {
        return;
    }
    const auto snapshot = catalog_.Current();
    DockModel model = BuildDockModel(pinned_, snapshot.get(), *icons_, 96);
    dock_->SetModel(std::move(model));
}

bool App::ShouldAttemptIcon(const std::wstring& key) {
    const uint64_t now = GetTickCount64();
    const auto found = icon_attempts_.find(key);
    if (found != icon_attempts_.end() && now - found->second < kIconRetryCooldownMs) {
        return false;
    }
    icon_attempts_[key] = now;
    return true;
}

void App::PreloadPinnedIcons() {
    if (!icon_job_ || !host_) {
        return;
    }
    for (const auto& item : pinned_.items()) {
        const std::wstring key = IconKey(item.target, item.aumid, 96);
        if (icons_->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
            continue;
        }
        if (!ShouldAttemptIcon(key)) {
            continue;
        }
        pending_icons_.insert(key);
        const std::wstring source = item.target;
        const std::wstring aumid = item.aumid;
        auto icons = icons_;
        if (!icon_job_->SubmitCommand([icons, key, source, aumid]() {
                icons->Ensure(key, source, aumid, 96);
            })) {
            pending_icons_.erase(key);
        }
    }
}

void App::QueueFileIcon(const std::wstring& path) {
    if (!icon_job_) {
        return;
    }
    const std::wstring key = IconKey(path, L"", 48);
    if (icons_->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
        return;
    }
    if (!ShouldAttemptIcon(key)) {
        return;
    }
    pending_icons_.insert(key);
    auto icons = icons_;
    if (!icon_job_->SubmitCommand([icons, key, path]() {
            icons->Ensure(key, path, L"", 48);
        })) {
        pending_icons_.erase(key);
    }
}

void App::ApplyPinDropResult(PinDropResult& result) {
    // 目标应用可能正以另一种身份形式运行：采用运行中的身份键，杜绝同应用并存两个格子
    const auto snapshot = catalog_.Current();
    int index = result.insert_index;
    for (const auto& entry : result.entries) {
        PinnedItem item;
        item.key = entry.key;
        item.name = entry.name;
        item.target = entry.target;
        item.aumid = entry.aumid;
        item.exe = entry.exe;
        const RunningApp* running =
            snapshot ? FindRunningApp(*snapshot, entry.aumid, entry.exe) : nullptr;
        if (running != nullptr) {
            item.key = running->key;
            item.aumid = running->aumid;
            item.exe = running->exe_path;
        }
        pinned_.Insert(item, index);
        ++index;
    }
    QueuePinnedSave();
    RebuildDock();
    PreloadPinnedIcons();
}

void App::AddStagedFiles(const std::vector<std::wstring>& paths) {
    bool changed = false;
    for (const auto& path : paths) {
        if (staging_.Add(path)) {
            changed = true;
            QueueFileIcon(path);
        }
    }
    if (!changed) {
        return;
    }
    QueueStagingSave();
    if (island_) {
        island_->OnStagingChanged();
    }
}

void App::QueuePinnedSave() {
    if (persistence_) {
        persistence_->Queue(PinnedPath(), pinned_.Serialize());
    }
}

void App::QueueStagingSave() {
    if (persistence_) {
        persistence_->Queue(StagingPath(), staging_.Serialize());
    }
}

void App::QueuePreferencesSave() {
    if (persistence_) {
        persistence_->Queue(SettingsPath(), preferences_.Serialize());
    }
}

void App::SetDockVisible(bool visible) {
    if (preferences_.dock_visible == visible) {
        return;
    }
    preferences_.dock_visible = visible;
    QueuePreferencesSave();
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

void App::SetIslandVisible(bool visible) {
    if (preferences_.island_visible == visible) {
        return;
    }
    preferences_.island_visible = visible;
    QueuePreferencesSave();
    if (!island_) {
        return;
    }
    if (visible) {
        island_->ShowIsland();
        media_.Refresh(true);
    } else {
        island_->HideIsland();
    }
}

void App::ShowIslandFromTray() {
    SetIslandVisible(true);
    if (island_) {
        island_->Expand();
    }
}

void App::AddTrayIcon() {
    if (tray_added_ || host_ == nullptr) {
        return;
    }
    if (tray_icon_ == nullptr) {
        tray_icon_ = CreateBrandIcon(32);
        if (tray_icon_ == nullptr) {
            tray_icon_ = CopyIcon(LoadIconW(nullptr, IDI_APPLICATION));
        }
    }
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data);
    data.hWnd = host_;
    data.uID = kTrayIconId;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    data.uCallbackMessage = msg::kTrayCallback;
    data.hIcon = tray_icon_;
    wcscpy_s(data.szTip, kAppName);
    tray_added_ = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    if (!tray_added_) {
        Log::Warn("托盘图标添加失败");
    }
}

void App::RemoveTrayIcon() {
    if (tray_added_ && host_ != nullptr) {
        NOTIFYICONDATAW data{};
        data.cbSize = sizeof(data);
        data.hWnd = host_;
        data.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &data);
        tray_added_ = false;
    }
    if (tray_icon_ != nullptr) {
        DestroyIcon(tray_icon_);
        tray_icon_ = nullptr;
    }
}

void App::ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }
    AppendMenuW(menu, MF_STRING | (preferences_.island_visible ? MF_CHECKED : 0),
                kTrayCommandIsland, L"显示灵动岛");
    AppendMenuW(menu, MF_STRING | (preferences_.dock_visible ? MF_CHECKED : 0),
                kTrayCommandDock, L"显示任务栏");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (autostart::IsEnabled() ? MF_CHECKED : 0),
                kTrayCommandAutostart, L"开机自启");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kTrayCommandExit, L"退出 Glasswing");
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(host_);
    const int command = TrackPopupMenuEx(
        menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, cursor.x, cursor.y, host_,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(host_, WM_NULL, 0, 0);
    if (command == kTrayCommandIsland) {
        SetIslandVisible(!preferences_.island_visible);
    } else if (command == kTrayCommandDock) {
        SetDockVisible(!preferences_.dock_visible);
    } else if (command == kTrayCommandAutostart) {
        if (!autostart::SetEnabled(!autostart::IsEnabled())) {
            MessageBoxW(host_, L"开机自启设置未能写入，请检查当前用户权限后重试。", kAppName,
                        MB_OK | MB_ICONWARNING);
        }
    } else if (command == kTrayCommandExit) {
        PostQuitMessage(0);
    }
}

std::wstring App::SettingsPath() const {
    return PathJoin(root_, L"preferences.txt");
}

std::wstring App::PinnedPath() const {
    return PathJoin(root_, L"pinned.txt");
}

std::wstring App::StagingPath() const {
    return PathJoin(root_, L"staging.txt");
}

void App::DockLaunch(const DockApp& app) {
    if (!action_job_) {
        return;
    }
    const std::wstring target = app.target;
    const std::wstring aumid = app.aumid;
    if (!action_job_->SubmitCommand([target, aumid]() { LaunchPinnedTarget(target, aumid); })) {
        Log::Warn("启动任务被丢弃（队列已满）: " + WideToUtf8(app.name));
    }
}

void App::DockActivate(const DockApp& app) {
    if (app.windows.empty()) {
        DockLaunch(app);
        return;
    }
    HWND foreground = GetForegroundWindow();
    if (foreground != nullptr) {
        foreground = GetAncestor(foreground, GA_ROOT);
    }
    const bool active = std::any_of(app.windows.begin(), app.windows.end(),
                                    [&](const RunningWindow& window) {
                                        return window.hwnd == foreground;
                                    });
    if (active) {
        ShowWindow(foreground, SW_MINIMIZE);
        return;
    }
    ActivateTopLevelWindow(app.windows.front().hwnd);
}

void App::DockActivateWindow(HWND window) {
    ActivateTopLevelWindow(window);
}

void App::DockCloseWindows(const std::vector<RunningWindow>& windows) {
    for (const auto& window : windows) {
        if (IsWindow(window.hwnd)) {
            PostMessageW(window.hwnd, WM_CLOSE, 0, 0);
        }
    }
}

void App::DockReveal(const std::wstring& target) {
    if (!action_job_) {
        return;
    }
    const std::wstring path = target;
    if (!action_job_->SubmitCommand([path]() { RevealPath(path); })) {
        Log::Warn("定位任务被丢弃（队列已满）: " + WideToUtf8(target));
    }
}

void App::DockPin(const DockApp& app) {
    PinnedItem item;
    item.key = app.key;
    item.name = app.name;
    item.target = app.target;
    item.aumid = app.aumid;
    item.exe = app.exe;
    if (item.key.empty()) {
        return;
    }
    pinned_.Add(item);
    QueuePinnedSave();
    RebuildDock();
    PreloadPinnedIcons();
}

void App::DockUnpin(const std::wstring& key) {
    if (!pinned_.Remove(key)) {
        return;
    }
    QueuePinnedSave();
    RebuildDock();
}

void App::DockMovePinned(int from, int to) {
    if (!pinned_.Move(from, to)) {
        return;
    }
    QueuePinnedSave();
    RebuildDock();
}

void App::DockAddDroppedPaths(const std::vector<std::wstring>& paths, int insert_index) {
    if (!pin_job_ || paths.empty()) {
        return;
    }
    const std::vector<std::wstring> copy = paths;
    const int index = std::max(0, insert_index);
    const HWND host = host_;
    if (!pin_job_->SubmitCommand([this, host, copy, index]() {
            auto result = std::make_unique<PinDropResult>();
            result->insert_index = index;
            if (!DescribeLaunchPaths(copy, &result->entries) || result->entries.empty()) {
                Log::Warn("拖入内容没有可固定的目标");
                return;
            }
            {
                std::lock_guard<std::mutex> lock(pin_mutex_);
                pin_results_.push_back(std::move(result));
            }
            if (host == nullptr || !PostMessageW(host, msg::kPinDropReady, 0, 0)) {
                // 通知无法送达：结果永远不会被消费，立即回收避免泄漏
                std::lock_guard<std::mutex> lock(pin_mutex_);
                pin_results_.clear();
            }
        })) {
        Log::Warn("拖入固定任务被丢弃（队列已满）");
    }
}

int RunApplication() {
    App app;
    return app.Run(GetModuleHandleW(nullptr));
}

}  // namespace gw
