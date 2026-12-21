#include "app/app.h"

#include "app/messages.h"
#include "platform/app_identity.h"
#include "platform/autostart.h"
#include "platform/catalog_events.h"
#include "platform/drag_source.h"
#include "platform/log.h"
#include "platform/shell_icon.h"
#include "platform/shortcut.h"
#include "platform/store_format.h"
#include "platform/win_util.h"
#include "shell/single_instance.h"
#include "ui/island/island_window.h"
#include "ui/taskbar/menu_window.h"
#include "ui/taskbar/tooltip_window.h"

#include <gdiplus.h>
#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wtsapi32.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <memory>
#include <vector>

namespace gw {
namespace {

// 事件回调发生在系统线程：只经由原子窗口句柄把信号投递给宿主线程
std::atomic<HWND> g_foreground_host{nullptr};
// 窗口对象事件同样跨线程：合并为单次刷新请求后投递，事件风暴不放大枚举次数
std::atomic<HWND> g_catalog_host{nullptr};
std::atomic<bool> g_catalog_event_posted{false};
std::atomic<bool> g_catalog_lifecycle_event{false};

constexpr UINT kPollTimer = 1;
constexpr UINT kCatalogSettleTimer = 2;
constexpr UINT kEntranceDockTimer = 3;
constexpr UINT kIslandExitTimer = 4;
constexpr UINT kDisplayChangeTimer = 5;
constexpr UINT kDisplayChangeCoalesceMs = 100;
constexpr uint32_t kStartupImmersiveWaitMs = 150;
// 开机入场编排：灵动岛先出现，任务栏错峰跟进
constexpr UINT kEntranceDockDelayMs = 90;
// 退出编排：任务栏先收回，灵动岛错峰跟进
constexpr UINT kIslandExitDelayMs = 60;
// 退出与关机的有界等待预算：预算内泵消息推进动画，超出直接放行
// 退出退场为「任务栏 340ms + 灵动岛错峰 60ms 后 375ms」，预算取整加余量
constexpr uint32_t kExitWaitBudgetMs = 460;
constexpr uint32_t kShutdownWaitBudgetMs = 180;
constexpr uint32_t kBootSettleMs = 120;
constexpr uint32_t kBootSettleMaxMs = 1200;
// 事件后的复核延迟：窗口显示、标题与可见性通常在事件后数十毫秒内稳定
constexpr UINT kCatalogSettleDelayMs = 160;
// 事件驱动立即刷新的最短间隔：同批事件合并成一次全量枚举
constexpr uint64_t kCatalogRefreshMinGapMs = 80;
// 事件订阅可用时的兜底轮询周期（以秒级定时器计数换算）
constexpr int kCatalogFallbackTicks = 5;
constexpr UINT kTrayIconId = 1;
constexpr int kTrayCommandIsland = 1;
constexpr int kTrayCommandDock = 2;
constexpr int kTrayCommandAutostart = 3;
constexpr int kTrayCommandExit = 4;
constexpr int kTrayCommandThemeGlass = 5;
constexpr int kTrayCommandThemeFrost = 6;
constexpr int kTrayCommandThemeReflection = 7;
constexpr int kTrayCommandThemeAdaptive = 8;
// 环境光采样：事件统一置脏后合并一次请求，兜底周期按输入活跃度自适应
constexpr UINT kSceneTimer = 6;
constexpr UINT kSceneCoalesceMs = 100;
constexpr uint64_t kSceneActiveFallbackMs = 2000;
constexpr uint64_t kSceneIdleFallbackMs = 30000;
constexpr uint32_t kSceneIdleInputMs = 30000;
constexpr uint64_t kSceneReportIntervalMs = 60000;
constexpr uint32_t kSceneReportCommitThreshold = 4;
constexpr uint64_t kIconRetryCooldownMs = 30000;

unsigned RemainingMs(uint64_t deadline) {
    const uint64_t now = GetTickCount64();
    return now >= deadline ? 0u : static_cast<unsigned>(deadline - now);
}

// 环境光环带厚度按 DPI 换算：10dip 在 150% 缩放下仍保持同样的物理宽度。
int RingPixels(unsigned dpi) {
    const float scale = static_cast<float>(dpi > 0 ? dpi : 96) / 96.0f;
    return std::max(6, static_cast<int>(std::lround(10.0f * scale)));
}

// 自适应与浮影都需要环境光：前者决定材质遮盖，后者决定无背板任务栏的墨色。
bool UsesSceneSample(ThemeKind kind) {
    return kind == ThemeKind::Adaptive || kind == ThemeKind::Reflection;
}

// 输入空闲判定：手柄、远程桌面等无法通过 GetLastInputInfo 感知的来源
// 一律按活跃处理，宁可多采一次也不漏采。
bool SystemInputIdle(uint64_t now_ms) {
    LASTINPUTINFO info{};
    info.cbSize = sizeof(info);
    if (GetLastInputInfo(&info) == FALSE) {
        return false;
    }
    const uint32_t now32 = static_cast<uint32_t>(now_ms);
    return static_cast<uint32_t>(now32 - info.dwTime) >= kSceneIdleInputMs;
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

std::wstring CurrentModulePath() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return {};
        }
        if (length < buffer.size()) {
            return std::wstring(buffer.data(), length);
        }
        if (buffer.size() >= 32768) {
            return {};
        }
        buffer.resize(buffer.size() * 2);
    }
}

std::wstring ProcessImagePath(DWORD process_id) {
    if (process_id == 0) {
        return {};
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (process == nullptr) {
        return {};
    }
    std::vector<wchar_t> buffer(MAX_PATH);
    std::wstring path;
    for (;;) {
        DWORD size = static_cast<DWORD>(buffer.size());
        if (QueryFullProcessImageNameW(process, 0, buffer.data(), &size) != FALSE) {
            path.assign(buffer.data(), size);
            break;
        }
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || buffer.size() >= 32768) {
            break;
        }
        buffer.resize(buffer.size() * 2);
    }
    CloseHandle(process);
    return path;
}

struct HostWindowSearch {
    std::wstring target_exe;
    std::vector<HWND> windows;
    std::vector<DWORD> processes;
};

BOOL CALLBACK CollectOwnHostWindows(HWND window, LPARAM data) {
    auto* search = reinterpret_cast<HostWindowSearch*>(data);
    wchar_t class_name[64]{};
    if (GetClassNameW(window, class_name, static_cast<int>(_countof(class_name))) == 0 ||
        _wcsicmp(class_name, kHostClass) != 0) {
        return TRUE;
    }
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    if (!SameExecutablePath(ProcessImagePath(process_id), search->target_exe)) {
        return TRUE;
    }
    search->windows.push_back(window);
    if (std::find(search->processes.begin(), search->processes.end(), process_id) ==
        search->processes.end()) {
        search->processes.push_back(process_id);
    }
    return TRUE;
}

// 退出请求协议：0 没有同路径实例，1 已全部退出，2 超时仍有实例。
// 只关闭与本进程同一可执行文件的常驻实例：安装副本与其他副本同时运行时，
// 安装器与卸载器不会被无关实例干扰，返回码也能准确判定本安装是否已释放文件。
int QuitMatchingInstances() {
    HostWindowSearch search;
    search.target_exe = CurrentModulePath();
    if (search.target_exe.empty()) {
        return 0;
    }
    EnumWindows(&CollectOwnHostWindows, reinterpret_cast<LPARAM>(&search));
    if (search.windows.empty()) {
        return 0;
    }
    for (HWND window : search.windows) {
        PostMessageW(window, WM_CLOSE, 0, 0);
    }
    // 以进程退出为完成信号：宿主窗口销毁后日志与存储句柄还会短暂持有，
    // 进程真正结束才代表安装目录与数据目录可以安全覆盖或删除
    std::vector<HANDLE> waits;
    for (DWORD process_id : search.processes) {
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, process_id);
        if (process != nullptr) {
            waits.push_back(process);
        }
    }
    bool exited = false;
    if (!waits.empty() && waits.size() <= static_cast<size_t>(MAXIMUM_WAIT_OBJECTS)) {
        exited = WaitForMultipleObjects(static_cast<DWORD>(waits.size()), waits.data(), TRUE,
                                        5000) == WAIT_OBJECT_0;
    } else {
        // 权限受限无法等待进程时退回窗口存活判断
        for (int attempt = 0; attempt < 100; ++attempt) {
            bool alive = false;
            for (HWND window : search.windows) {
                if (IsWindow(window) != FALSE) {
                    alive = true;
                    break;
                }
            }
            if (!alive) {
                exited = true;
                break;
            }
            Sleep(50);
        }
    }
    for (HANDLE process : waits) {
        CloseHandle(process);
    }
    return exited ? 1 : 2;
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

// 事件层预过滤：工具窗口、带 owner 的辅助窗口不会成为任务栏条目，
// 其创建与销毁事件直接丢弃，避免鼠标提示这类高频窗口引发目录枚举
bool IsLikelyTaskbarWindow(HWND window) {
    const LONG_PTR ex_style = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if ((ex_style & WS_EX_APPWINDOW) != 0) {
        return true;
    }
    if ((ex_style & WS_EX_TOOLWINDOW) != 0) {
        return false;
    }
    return GetWindow(window, GW_OWNER) == nullptr;
}

}  // namespace

struct App::PinDropResult {
    std::vector<LaunchEntry> entries;
    int insert_index{0};
};

// 拖入固定任务的全部跨线程状态：请求、结果与唤醒目标都在这里，
// 工作线程只持有该状态的 shared_ptr，App 析构后也不会访问任何悬空对象。
struct App::PinDropState {
    std::mutex mutex;
    std::vector<std::unique_ptr<PinDropResult>> results;
    std::atomic<HWND> notify{nullptr};
    std::atomic<bool> alive{true};
};

App::App() = default;

App::~App() {
    Shutdown();
}

int App::Run(HINSTANCE instance) {
    instance_ = instance;
    startup_phase_ = true;
    exiting_ = false;
    if (HasQuitArgument()) {
        // 安装器与卸载器按返回码判定本安装是否已完整退出
        return QuitMatchingInstances();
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
    if (instance_state == SingleInstanceState::Failed ||
        instance_state == SingleInstanceState::Unavailable) {
        // 单实例保护不可用不阻断启动：以独立模式继续运行，日志保留证据
        Log::Warn("单实例保护不可用，本次以独立模式启动");
    }

    Log::Info("Glasswing 启动");
    root_ = PathJoin(GetLocalAppDataDir(), kAppName);
    EnsureDirectory(root_);

    // 只有格式损坏才备份重建；文件缺失是首次运行，读取失败是环境问题
    const auto report_store = [](store::ReadStatus status, const std::wstring& path) {
        if (status == store::ReadStatus::Malformed) {
            PreserveUnreadableStore(path);
        } else if (status == store::ReadStatus::Unreadable) {
            Log::Warn("存储读取失败，暂以默认值运行: " + WideToUtf8(path));
        }
    };
    report_store(preferences_.Load(SettingsPath()), SettingsPath());
    report_store(pinned_.Load(PinnedPath()), PinnedPath());
    report_store(staging_.Load(StagingPath()), StagingPath());
    persistence_ = std::make_unique<Persistence>();
    file_status_ = std::make_unique<FileStatusCache>();
    ThemeKind stored_appearance = ThemeKind::Adaptive;
    if (!ParseThemePreference(preferences_.appearance, &stored_appearance)) {
        // 损坏或未知主题键回退默认，不阻断启动。
        stored_appearance = ThemeKind::Adaptive;
        preferences_.appearance = ThemePreferenceValue(stored_appearance);
    }
    appearance_ = stored_appearance;
    system_tone_ = DetectSystemTone();
    single_instance_message_ = RegisterWindowMessageW(msg::kSingleInstanceMessage);
    taskbar_created_message_ = RegisterWindowMessageW(L"TaskbarCreated");

    if (!CreateHostWindow()) {
        Log::Error("宿主窗口创建失败");
        Shutdown();
        return 1;
    }
    // 拖入固定的共享状态在窗口就绪后建立：工作线程只依赖它，不依赖 App 自身
    pin_drop_ = std::make_shared<PinDropState>();
    pin_drop_->notify = host_;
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
    // 拖出移动收尾独立成线：外壳删除可能落在网络路径上，
    // 与图标提取共用队列会让一次慢删除拖住全部图标管线
    drag_move_job_ = std::make_unique<AsyncJob>(
        [host]() { PostMessageW(host, msg::kStagingMoveDone, 0, 0); });

    if (!CreateUi()) {
        Log::Error("界面创建失败");
        Shutdown();
        return 1;
    }
    environment_.Start(host_, msg::kEnvironmentChanged);

    guard_ = std::make_unique<IslandImmersiveGuard>(*island_, host_, msg::kImmersiveChanged);
    guard_->SetChangeCallback([this](IslandAvailability from, IslandAvailability to) {
        ApplyIslandAvailability(from, to);
    });
    guard_->SetOcclusionCallback([this](bool occluding) { OnOcclusionChanged(occluding); });
    guard_->Start();
    SyncImmersiveGuardEnabled();

    media_.SetNotifyWindow(host_);
    if (file_status_) {
        file_status_->SetNotifyWindow(host_);
    }
    // 前台归属改为系统事件驱动：任务栏不再以固定周期轮询窗口状态
    g_foreground_host.store(host_);
    foreground_hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
                                       nullptr, &App::ForegroundEventProc, 0, 0,
                                       WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (foreground_hook_ == nullptr) {
        Log::Warn("前台窗口事件订阅失败，回退为低速轮询");
    }
    // 窗口生命周期改为系统事件驱动：应用启动、关闭、显示、隐藏与虚拟桌面切换
    // 不再等待轮询周期，任务栏条目与运行指示在事件到达后立即刷新
    g_catalog_host.store(host_);
    constexpr DWORD kCatalogEvents[] = {
        EVENT_OBJECT_CREATE,     EVENT_OBJECT_DESTROY, EVENT_OBJECT_SHOW,
        EVENT_OBJECT_HIDE,       EVENT_OBJECT_CLOAKED, EVENT_OBJECT_UNCLOAKED,
        EVENT_OBJECT_NAMECHANGE};
    for (const DWORD catalog_event : kCatalogEvents) {
        const HWINEVENTHOOK hook =
            SetWinEventHook(catalog_event, catalog_event, nullptr, &App::CatalogEventProc, 0, 0,
                            WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
        if (hook != nullptr) {
            catalog_hooks_.push_back(hook);
        }
    }
    if (catalog_hooks_.empty()) {
        Log::Warn("窗口生命周期事件订阅失败，任务栏回退为周期刷新");
    }
    catalog_.Start(host_, icons_);
    screenshots_.Start(host_, root_);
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
    clipboard_.Start(host_, root_);
    island_->OnStagingChanged();
    media_.Refresh(true);
    RebuildDock();
    PreloadPinnedIcons();
    ApplyAppearance(true, false);

    AddTrayIcon();
    // 入场编排在托盘注册之后执行：就绪等待期间的消息由内部消息泵消化
    PlayStartupEntrance();
    SetTimer(host_, kPollTimer, 1000, nullptr);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (!system_shutdown_) {
        PlayExitAndWait(kExitWaitBudgetMs, false);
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
    if (!tooltip_->CreateInstance()) {
        return false;
    }
    dock_ = std::make_unique<DockWindow>(graphics_, *this, *icons_, environment_);
    if (!dock_->CreateInstance()) {
        return false;
    }
    dock_->AttachMenu(menu_.get());
    dock_->AttachTooltip(tooltip_.get());

    island_ = std::make_unique<IslandWindow>(graphics_, media_, clipboard_, screenshots_,
                                             staging_, *icons_, environment_, *file_status_);
    if (!island_->CreateInstance()) {
        return false;
    }
    island_->AttachMenu(menu_.get());
    IslandActions actions;
    actions.add_files = [this](const std::vector<std::wstring>& paths) {
        AddStagedFiles(paths);
    };
    actions.remove_file = [this](const std::wstring& path) -> bool {
        if (staging_.Remove(path)) {
            if (file_status_) {
                file_status_->Forget(path);
            }
            QueueStagingSave();
            island_->OnStagingChanged();
            return true;
        }
        return false;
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
    actions.ensure_file_icon = [this](const std::wstring& path, int size) {
        QueueFileIcon(path, size);
    };
    actions.finalize_move = [this](const std::wstring& path, bool source_delete_required) {
        FinalizeStagingMove(path, source_delete_required);
    };
    actions.drag_out_finished = [this]() { OnIslandDragOutFinished(); };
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
        WTSUnRegisterSessionNotification(host_);
        island_exit_armed_ = false;
        display_change_armed_ = false;
        scene_request_armed_ = false;
    }
    RemoveTrayIcon();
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
    if (host_ != nullptr && catalog_settle_armed_) {
        KillTimer(host_, kCatalogSettleTimer);
        catalog_settle_armed_ = false;
    }

    // 先统一发出停止信号，让全部工作线程并行收尾，再在统一预算内等待。
    // 串行逐个等待 2 秒会把退出拖到十几秒，期间界面线程完全不响应。
    if (guard_) {
        guard_->RequestStop();
        guard_->DetachNotify();
    }
    clipboard_.RequestStop();
    screenshots_.RequestStop();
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
    if (drag_move_job_) {
        drag_move_job_->RequestStop();
    }

    const uint64_t deadline = GetTickCount64() + 2000;
    clipboard_.WaitStopped(RemainingMs(deadline));
    // 剪贴板工作线程先完全停下，截图库才收尾：观察者不会在截图库停止后继续入库
    screenshots_.WaitStopped(RemainingMs(deadline));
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
    if (drag_move_job_) {
        drag_move_job_->JoinFor(RemainingMs(deadline));
    }
    if (guard_) {
        guard_->JoinFor(RemainingMs(deadline));
    }
    if (persistence_) {
        persistence_->Flush();
    }

    icon_job_.reset();
    action_job_.reset();
    pin_job_.reset();
    drag_move_job_.reset();
    if (pin_drop_) {
        // 共享状态与 App 解耦：置为不可用后，被分离的线程不会再投递结果
        std::lock_guard<std::mutex> lock(pin_drop_->mutex);
        pin_drop_->alive = false;
        pin_drop_->notify = nullptr;
        pin_drop_->results.clear();
    }
    guard_.reset();
    if (probe_) {
        probe_->Stop();
        probe_.reset();
        probe_started_ = false;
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

void CALLBACK App::ForegroundEventProc(HWINEVENTHOOK hook,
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

void CALLBACK App::CatalogEventProc(HWINEVENTHOOK hook,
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
        !IsLikelyTaskbarWindow(window)) {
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

void App::OnCatalogInvalidated() {
    g_catalog_event_posted.store(false);
    const bool lifecycle = g_catalog_lifecycle_event.exchange(false);
    const uint64_t now = GetTickCount64();
    // 生命周期事件立即刷新，同批事件按最短间隔合并；
    // 仅标题变化时只做短延迟复核，避免浏览器切标签这类高频事件引发密集枚举
    if (lifecycle && guard_) {
        guard_->RequestProbe();
    }
    if (lifecycle && preferences_.dock_visible &&
        now - last_catalog_refresh_ms_ >= kCatalogRefreshMinGapMs) {
        last_catalog_refresh_ms_ = now;
        catalog_.Refresh(true);
    }
    // 事件到达时窗口状态可能尚未稳定（显示后设置标题、异步 cloak 等）：
    // 固定延迟后无条件复核一次，保证目录最终与桌面一致
    if (preferences_.dock_visible && !catalog_settle_armed_ && host_ != nullptr) {
        SetTimer(host_, kCatalogSettleTimer, kCatalogSettleDelayMs, nullptr);
        catalog_settle_armed_ = true;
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
            } else if (wparam == kEntranceDockTimer) {
                KillTimer(hwnd, kEntranceDockTimer);
                if (dock_ != nullptr && preferences_.dock_visible) {
                    dock_->ShowAnimated();
                }
            } else if (wparam == kIslandExitTimer) {
                KillTimer(hwnd, kIslandExitTimer);
                island_exit_armed_ = false;
                if (island_ != nullptr && preferences_.island_visible) {
                    island_->HideIsland();
                }
            } else if (wparam == kCatalogSettleTimer) {
                KillTimer(hwnd, kCatalogSettleTimer);
                catalog_settle_armed_ = false;
                if (preferences_.dock_visible) {
                    last_catalog_refresh_ms_ = GetTickCount64();
                    catalog_.Refresh(true);
                }
            } else if (wparam == kDisplayChangeTimer) {
                KillTimer(hwnd, kDisplayChangeTimer);
                display_change_armed_ = false;
                if (guard_) {
                    guard_->NotifyDisplayConfigurationChanged();
                }
                // 分辨率、缩放与显示拓扑都会改写环带几何：冻结样本必须重判
                ResetSceneBaselines();
            } else if (wparam == kSceneTimer) {
                KillTimer(hwnd, kSceneTimer);
                scene_request_armed_ = false;
                IssueSceneRequests();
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
                ScheduleDisplayConfigurationCheck();
            }
            if (area == nullptr) {
                // 通用设置广播不一定涉及颜色：只刷新外观并重采，不作废判定基线
                ApplyAppearance(true);
                RequestSceneSample();
            } else if (lstrcmpiW(area, L"ImmersiveColorSet") == 0 ||
                       lstrcmpiW(area, L"HighContrast") == 0 ||
                       lstrcmpiW(area, L"Accessibility") == 0 ||
                       lstrcmpiW(area, L"Wallpaper") == 0) {
                ApplyAppearance(true);
                ResetSceneBaselines();
            }
            return 0;
        }
        case WM_DISPLAYCHANGE:
            environment_.Invalidate();
            clipboard_.RefreshMonitorSizes();
            ResetSceneBaselines();
            ScheduleDisplayConfigurationCheck();
            return 0;
        case WM_POWERBROADCAST:
            if (wparam == PBT_APMRESUMEAUTOMATIC || wparam == PBT_APMRESUMESUSPEND) {
                // 睡眠唤醒后桌面内容已不可信：冻结样本必须重新确认
                ResetSceneBaselines();
            }
            return TRUE;
        case WM_WTSSESSION_CHANGE:
            // 锁屏与解锁都会让程序侧的时间线出现空洞：恢复后重新采样
            if (wparam == WTS_SESSION_LOCK || wparam == WTS_SESSION_UNLOCK) {
                ResetSceneBaselines();
            }
            return 0;
        case msg::kImmersiveChanged:
            if (guard_) {
                guard_->OnProbeMessage();
            }
            return 0;
        case msg::kEnvironmentChanged:
            // 主屏快照由采集线程更新后统一重算界面几何，界面线程不直接执行跨进程采集
            if (dock_) {
                dock_->ApplyEnvironmentGeometry();
            }
            if (island_) {
                island_->ApplyEnvironmentGeometry();
            }
            RequestSceneSample();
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
        case msg::kCatalogInvalidated:
            OnCatalogInvalidated();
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
            pending_icons_.clear();
            PreloadPinnedIcons();
            RebuildDock();
            if (island_) {
                island_->OnImagesReady();
            }
            return 0;
        case msg::kForegroundChanged:
            if (dock_) {
                dock_->OnForegroundChanged();
            }
            // 前台应用变化意味着窗口背后的场景变化，环境光需要立即复核。
            RequestSceneSample();
            if (guard_) {
                guard_->RequestProbe();
            }
            return 0;
        case msg::kSceneSampleReady:
            ApplySceneSamples();
            return 0;
        case msg::kFileStatusReady:
            if (island_) {
                island_->OnFileStatusChanged();
            }
            return 0;
        case msg::kPinDropReady: {
            if (!pin_drop_) {
                return 0;
            }
            std::vector<std::unique_ptr<PinDropResult>> results;
            {
                std::lock_guard<std::mutex> lock(pin_drop_->mutex);
                results.swap(pin_drop_->results);
            }
            for (auto& result : results) {
                if (result) {
                    ApplyPinDropResult(*result);
                }
            }
            return 0;
        }
        case msg::kStagingMoveDone:
            // 拖出移动收尾回投：条目移除与反馈只在真实结果上执行
            TakeStagingMoveResults();
            return 0;
        case WM_QUERYENDSESSION:
            // 关机/注销：普通情况压缩退场并在预算内泵消息；拖出模态内只置状态不触碰窗口
            if (!shutting_down_) {
                BeginExit();
                const bool drag_out = island_ != nullptr && island_->DragOutActive();
                if (!drag_out) {
                    PlayExitAndWait(kShutdownWaitBudgetMs, true);
                }
            }
            return TRUE;
        case WM_ENDSESSION:
            if (wparam != 0) {
                // 系统已进入关机流程：剩余动画直接收敛，不再占用关停时间
                system_shutdown_ = true;
                BeginExit();
                if (island_ != nullptr) {
                    island_->HardHide();
                }
                if (dock_ != nullptr) {
                    dock_->Hide();
                }
                PostQuitMessage(0);
            } else if (exiting_ || system_shutdown_) {
                // 关机取消：复位退出状态并恢复界面与探测，拖出模态内由窗口延迟收口结算
                system_shutdown_ = false;
                exiting_ = false;
                if (host_ != nullptr) {
                    KillTimer(host_, kIslandExitTimer);
                    KillTimer(host_, kEntranceDockTimer);
                }
                island_exit_armed_ = false;
                const bool drag_out = island_ != nullptr && island_->DragOutActive();
                if (dock_ != nullptr && preferences_.dock_visible) {
                    dock_->ShowAnimated();
                }
                if (drag_out) {
                    // 拖出模态内只登记恢复边沿与待同步状态，不在模态中重新启用探测产生延迟隐藏。
                    sync_guard_after_drag_out_ = true;
                    if (island_ != nullptr) {
                        island_->RegisterDeferredRestore();
                    }
                } else {
                    SyncImmersiveGuardEnabled();
                    if (island_ != nullptr && preferences_.island_visible && guard_ &&
                        guard_->availability() == IslandAvailability::Clear) {
                        island_->ShowIsland();
                        media_.Refresh(true);
                        RequestSceneSample();
                    }
                }
                SyncBackdropProbe();
            }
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

void App::PlayStartupEntrance() {
    WaitForDesktopReady();
    // 灵动岛显示偏好可见且探测尚未给出首帧时，追加短暂消息泵等待首帧，避免启动闪现
    if (preferences_.island_visible && guard_ && guard_->enabled() &&
        guard_->availability() == IslandAvailability::Pending) {
        const uint64_t deadline = GetTickCount64() + kStartupImmersiveWaitMs;
        while (guard_->availability() == IslandAvailability::Pending &&
               GetTickCount64() < deadline) {
            PumpFor(4);
        }
    }
    startup_phase_ = false;

    bool island_shown = false;
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Clear;
    if (preferences_.island_visible && availability == IslandAvailability::Clear &&
        !exiting_ && island_ != nullptr) {
        island_->ShowIsland();
        island_shown = true;
    }
    if (pending_open_) {
        const IslandOpenDecision decision =
            DecideIslandOpenRequest(availability, preferences_.island_visible, exiting_);
        if (decision.action == IslandOpenAction::ShowAndExpand && !exiting_ && island_ != nullptr) {
            if (decision.persist_preference && !preferences_.island_visible) {
                preferences_.island_visible = true;
                QueuePreferencesSave();
            }
            const bool drag_out = island_->DragOutActive();
            if (!drag_out) {
                if (!island_shown) {
                    island_->ShowIsland();
                    island_shown = true;
                }
                island_->Expand();
                media_.Refresh(true);
                RequestSceneSample();
            }
            pending_open_ = false;
        } else if (decision.action == IslandOpenAction::BeginProbe) {
            SyncImmersiveGuardEnabled();
        } else if (decision.action == IslandOpenAction::Ignore) {
            pending_open_ = false;
        }
    }
    if (!preferences_.dock_visible || dock_ == nullptr) {
        return;
    }
    // 开机编排：灵动岛先自顶部进入，任务栏错峰 90ms 自底部进入；
    // 只显示一个界面、灵动岛未展示或动画禁用时不预留空档
    if (island_shown && AnimationsEnabled() && host_ != nullptr) {
        SetTimer(host_, kEntranceDockTimer, kEntranceDockDelayMs, nullptr);
    } else {
        dock_->ShowAnimated();
    }
}

void App::WaitForDesktopReady() {
    const uint64_t start = GetTickCount64();
    for (;;) {
        BOOL composition = FALSE;
        if (SUCCEEDED(DwmIsCompositionEnabled(&composition)) && composition) {
            break;
        }
        if (GetTickCount64() - start >= kBootSettleMaxMs) {
            break;
        }
        PumpFor(4);
    }
    // 系统刚启动（就绪探测耗时明显）时追加稳定窗，吸收登录界面收尾；
    // 手动启动通常立即满足，不额外推迟入场
    if (GetTickCount64() - start > 200) {
        PumpFor(kBootSettleMs);
    }
}

void App::PlayExitAndWait(uint32_t budget_ms, bool shutdown) {
    BeginExit();
    if (island_ != nullptr) {
        island_->SetQuitting();
    }
    if (dock_ != nullptr && preferences_.dock_visible) {
        dock_->HideAnimated(shutdown ? 0.47f : 1.0f);
    }
    if (island_ != nullptr && preferences_.island_visible) {
        // 关机与禁用动画时同步收回；正常退出时灵动岛错峰 60ms
        if (shutdown || !AnimationsEnabled() || host_ == nullptr) {
            island_->HideIsland(shutdown ? 0.35f : 1.0f);
        } else if (!island_exit_armed_) {
            SetTimer(host_, kIslandExitTimer, kIslandExitDelayMs, nullptr);
            island_exit_armed_ = true;
        }
    }
    PumpFor(budget_ms);
}

void App::PumpFor(uint32_t duration_ms) {
    const uint64_t deadline = GetTickCount64() + duration_ms;
    for (;;) {
        MSG message{};
        bool quit = false;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) {
                quit = true;
                break;
            }
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (quit || GetTickCount64() >= deadline) {
            return;
        }
        Sleep(1);
    }
}

void App::OnPollTimer() {
    // 只刷新仍在显示的服务，隐藏的界面不产生后台轮询开销。
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Clear;
    if (preferences_.island_visible) {
        if (availability == IslandAvailability::Clear) {
            media_.Refresh();
            // 闲置看护每秒结算一次：纯时间判定，交互与否都由窗口自身状态裁决
            if (island_) {
                island_->TickIdleWatch();
            }
        }
    }
    if (preferences_.dock_visible) {
        // 窗口事件订阅可用时只做低频兜底，事件丢失也能在数秒内自愈；
        // 订阅失败时恢复每秒刷新，保证任务栏不会永久停在旧状态
        if (catalog_hooks_.empty() || ++catalog_poll_ticks_ >= kCatalogFallbackTicks) {
            catalog_poll_ticks_ = 0;
            catalog_.Refresh();
        }
        // 事件订阅不可用时以低频轮询兜底，保证激活指示不会永久停在旧状态
        if (foreground_hook_ == nullptr && dock_) {
            dock_->OnForegroundChanged();
        }
    }
    // 环境光采样：事件驱动为主，兜底周期按输入活跃度自适应。
    // 稳态器保证“采样频繁”不等于“提交频繁”，因此兜底可以保持较高频率。
    const uint64_t now = GetTickCount64();
    if (UsesSceneSample(appearance_)) {
        const uint64_t interval =
            SystemInputIdle(now) ? kSceneIdleFallbackMs : kSceneActiveFallbackMs;
        if (last_scene_request_ms_ == 0 || now - last_scene_request_ms_ >= interval) {
            RequestSceneSample();
        }
    } else {
        last_scene_request_ms_ = 0;
    }
    // 提交频率自检：静止桌面应当接近零提交，异常频繁说明判定失效而非环境在变
    if (now - last_scene_report_ms_ >= kSceneReportIntervalMs) {
        last_scene_report_ms_ = now;
        if (scene_commit_count_ >= kSceneReportCommitThreshold) {
            Log::Warn("环境光提交异常频繁 commits=" + std::to_string(scene_commit_count_) +
                      " noops=" + std::to_string(scene_noop_count_) +
                      " timeouts=" + std::to_string(scene_timeout_count_) +
                      " unavailable=" + std::to_string(scene_unavailable_count_));
        }
        scene_commit_count_ = 0;
        scene_noop_count_ = 0;
        scene_timeout_count_ = 0;
        scene_unavailable_count_ = 0;
    }
}

void App::ConfigureSceneGovernors() {
    dock_scene_governor_.Configure(appearance_, SurfaceRole::Dock, system_tone_);
    island_scene_governor_.Configure(appearance_, SurfaceRole::IslandCapsule, system_tone_);
}

void App::ResetSceneBaselines() {
    dock_scene_governor_.Reset();
    island_scene_governor_.Reset();
    scene_availability_.Reset();
    RequestSceneSample();
}

void App::EnterSceneFallback() {
    // 采集长期不可用：按系统色调与保守遮盖渲染，直到重新采到有效样本。
    // 保留"日常不回退"的语义，只有持续失败超过阈值才走到这里。
    dock_scene_ = SceneSample{};
    island_scene_ = SceneSample{};
    dock_scene_governor_.Reset();
    island_scene_governor_.Reset();
    if (scene_apply_deferred_) {
        // 拖出模态内只更新冻结样本，收口后统一下发
        return;
    }
    if (dock_ != nullptr) {
        dock_->SetSceneSample(SceneSample{}, true);
    }
    if (island_ != nullptr) {
        island_->SetSceneSample(SceneSample{}, SceneSample{}, true);
    }
}

void App::ApplyAppearance(bool force, bool animate) {
    const Tone next = DetectSystemTone();
    if (!force && appearance_applied_ && next == system_tone_) {
        return;
    }
    const bool tone_changed = appearance_applied_ && next != system_tone_;
    system_tone_ = next;
    appearance_applied_ = true;
    ConfigureSceneGovernors();
    if (tone_changed) {
        // 系统色调改变会让所有墨色重新求解：冻结样本必须作废重判
        dock_scene_governor_.Reset();
        island_scene_governor_.Reset();
    }
    UpdateProbeState();
    // 交给窗口的永远只有已提交样本：raw 样本不得从任何旁路进入令牌解析。
    const bool island_clear = !guard_ || guard_->availability() == IslandAvailability::Clear;
    const SceneSample island_sample = island_clear ? island_scene_ : SceneSample{};
    if (dock_) {
        dock_->SetAppearance(appearance_, system_tone_, dock_scene_, animate);
    }
    if (island_) {
        island_->SetAppearance(appearance_, system_tone_, island_scene_, island_sample,
                               animate);
    }
    RequestSceneSample();
}

void App::SetAppearance(ThemeKind kind) {
    if (exiting_ || appearance_ == kind) {
        return;
    }
    appearance_ = kind;
    preferences_.appearance = ThemePreferenceValue(kind);
    QueuePreferencesSave();
    dock_scene_governor_.Reset();
    island_scene_governor_.Reset();
    scene_availability_.Reset();
    ConfigureSceneGovernors();
    SyncImmersiveGuardEnabled();
    ApplyAppearance(true, true);
    SyncBackdropProbe();
}

bool App::IslandMonitorNeeded() const {
    return preferences_.island_visible ||
           (preferences_.dock_visible && UsesSceneSample(appearance_));
}

void App::SyncImmersiveGuardEnabled() {
    if (!guard_) {
        return;
    }
    const bool needed = IslandMonitorNeeded() || pending_open_;
    guard_->SetEnabled(needed);
}

void App::UpdateProbeState() {
    const bool surfaces_visible =
        (dock_ != nullptr && preferences_.dock_visible) ||
        (island_ != nullptr && preferences_.island_visible);
    const bool needed = UsesSceneSample(appearance_) && surfaces_visible;
    if (needed && guard_ && guard_->enabled()) {
        const ImmersiveSnapshot snapshot = guard_->snapshot();
        if (!snapshot.settled || session_occluding_ || snapshot.session_occluding ||
            backdrop_paused_) {
            // 抑制确认或主屏占用期间不启动新探针；已运行探针由 SyncBackdropProbe 暂停释放资源。
            return;
        }
    }
    if (needed) {
        if (!probe_) {
            probe_ = std::make_unique<BackdropProbe>();
        }
        if (!probe_started_) {
            probe_->Start(host_, msg::kSceneSampleReady);
            probe_started_ = true;
        }
        return;
    }
    if (probe_started_) {
        probe_->Stop();
        probe_started_ = false;
    }
}

void App::RequestSceneSample() {
    if (!probe_ || !probe_started_ || !UsesSceneSample(appearance_) || backdrop_paused_ ||
        host_ == nullptr) {
        return;
    }
    if (scene_request_armed_) {
        return;
    }
    // 事件只置脏：同一批窗口/主题/显示事件合并成一次采样，避免事件风暴打爆采集线程。
    if (SetTimer(host_, kSceneTimer, kSceneCoalesceMs, nullptr) != 0) {
        scene_request_armed_ = true;
    } else {
        // 定时器不可用时退化为立即采样：宁可多采一次也不能丢掉这次环境变化
        IssueSceneRequests();
    }
}

void App::IssueSceneRequests() {
    if (!probe_ || !probe_started_ || !UsesSceneSample(appearance_) || backdrop_paused_) {
        return;
    }
    std::vector<ProbeRequest> requests;
    if (dock_ != nullptr && preferences_.dock_visible && !dock_->ProbePaused()) {
        const RECT rect = dock_->final_rect();
        if (rect.right > rect.left && rect.bottom > rect.top) {
            requests.push_back(
                ProbeRequest{ProbeSurface::Dock, rect, RingPixels(dock_->dpi())});
        }
    }
    const bool island_request_allowed =
        !guard_ || guard_->availability() == IslandAvailability::Clear;
    if (island_ != nullptr && preferences_.island_visible && island_request_allowed &&
        !session_occluding_) {
        const RECT rect = island_->final_rect();
        if (rect.right > rect.left && rect.bottom > rect.top) {
            requests.push_back(
                ProbeRequest{ProbeSurface::Island, rect, RingPixels(island_->dpi())});
        }
    }
    if (!requests.empty()) {
        // 只有真正投递了请求才推进兜底基准：空请求不会重置兜底周期
        last_scene_request_ms_ = GetTickCount64();
        probe_->Request(std::move(requests));
    }
}

void App::ApplySceneSamples() {
    if (!probe_) {
        return;
    }
    if (!UsesSceneSample(appearance_)) {
        // 切回其它主题后迟到的样本直接丢弃，不能反向覆盖当前材质。
        probe_->TakeResults();
        return;
    }
    if (island_ != nullptr && island_->DragOutActive()) {
        // OLE 模态循环内禁止重入绘制：提交只更新冻结样本，收口后统一下发
        scene_apply_deferred_ = true;
    }
    const bool island_clear = !guard_ || guard_->availability() == IslandAvailability::Clear;
    const uint64_t now = GetTickCount64();
    const std::vector<ProbeResult> results = probe_->TakeResults();
    for (const ProbeResult& result : results) {
        if (result.status == ProbeStatus::Timeout) {
            // 静态桌面没有新帧：良性状态，冻结样本继续有效，不得计入失败
            ++scene_timeout_count_;
            continue;
        }
        const bool sampled = result.status == ProbeStatus::Ok && result.stats.valid;
        if (!sampled) {
            ++scene_unavailable_count_;
            if (scene_availability_.Update(false, now)) {
                // 连续失败且持续超过阈值：回退保守材质，避免旧环境令牌永久冻结
                EnterSceneFallback();
            }
            if (++scene_unavailable_streak_ >= 2) {
                // 连续不可用说明环境已不可信：作废判定基线，但保留当前令牌冻结显示
                scene_unavailable_streak_ = 0;
                dock_scene_governor_.Reset();
                island_scene_governor_.Reset();
            }
            continue;
        }
        scene_unavailable_streak_ = 0;
        scene_availability_.Update(true, now);
        SceneSample sample;
        sample.p10 = result.stats.p10;
        sample.p50 = result.stats.p50;
        sample.p90 = result.stats.p90;
        sample.spread = result.stats.spread;
        sample.valid = true;
        sample.stamp_ms = now;
        if (result.surface == ProbeSurface::Island && !island_clear) {
            continue;
        }
        SceneGovernor& governor = result.surface == ProbeSurface::Dock
                                      ? dock_scene_governor_
                                      : island_scene_governor_;
        SceneGovernor::Decision decision;
        if (!governor.Offer(sample, now, &decision)) {
            // 死区内或节流中：采样很频繁但可见结果没变，这是零刷新的正常路径
            ++scene_noop_count_;
            if (governor.pending()) {
                // 判定器在等确认样本：主动补采，否则空闲态要等到下一个兜底周期
                RequestSceneSample();
            }
            continue;
        }
        ++scene_commit_count_;
        if (governor.pending()) {
            RequestSceneSample();
        }
        if (scene_apply_deferred_) {
            if (result.surface == ProbeSurface::Dock) {
                dock_scene_ = decision.sample;
            } else {
                island_scene_ = decision.sample;
            }
            continue;
        }
        if (result.surface == ProbeSurface::Dock) {
            dock_scene_ = decision.sample;
            if (dock_) {
                dock_->SetSceneSample(dock_scene_, decision.animate);
            }
        } else {
            island_scene_ = decision.sample;
            if (island_) {
                island_->SetSceneSample(island_scene_, island_scene_, decision.animate);
            }
        }
    }
}

void App::SettleDeferredSceneApply() {
    if (!scene_apply_deferred_) {
        return;
    }
    scene_apply_deferred_ = false;
    // 模态结束后的首次下发直接落值：拖出期间环境可能已经变过多次，重播过渡只会显得抖动。
    // 采集已进入保守回退时没有已提交样本，仍必须把空样本下发，否则窗口一直停在旧环境材质上。
    const bool fallback = scene_availability_.fallback();
    if (dock_ != nullptr && (dock_scene_governor_.has_committed() || fallback)) {
        dock_->SetSceneSample(dock_scene_, false);
    }
    if (island_ != nullptr && (island_scene_governor_.has_committed() || fallback)) {
        island_->SetSceneSample(island_scene_, island_scene_, false);
    }
}

void App::RebuildDock() {
    if (!dock_) {
        return;
    }
    const auto snapshot = catalog_.Current();
    DockModel model = BuildDockModel(pinned_, snapshot.get(), *icons_, 96);
    dock_->SetModel(std::move(model));
    // 任务栏宽度随模型变化，外沿环带需要按新矩形重新取样。
    RequestSceneSample();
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

void App::QueueFileIcon(const std::wstring& path, int size) {
    if (!icon_job_) {
        return;
    }
    const std::wstring key = IconKey(path, L"", size);
    if (icons_->Peek(key) || pending_icons_.find(key) != pending_icons_.end()) {
        return;
    }
    if (!ShouldAttemptIcon(key)) {
        return;
    }
    pending_icons_.insert(key);
    auto icons = icons_;
    if (!icon_job_->SubmitCommand([icons, key, path, size]() {
            icons->Ensure(key, path, L"", size);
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
        }
    }
    if (!changed) {
        return;
    }
    QueueStagingSave();
    if (island_) {
        // 图标请求由灵动岛按当前 DPI 发起：暂存页可见时立即提取新条目
        island_->OnStagingChanged();
    }
}

void App::FinalizeStagingMove(const std::wstring& path, bool source_delete_required) {
    if (!drag_move_job_ || !drag_move_queue_ || path.empty()) {
        return;
    }
    // 提交前复核条目仍存在：拖出与收尾之间用户可能已通过菜单移除
    if (!staging_.items().empty() &&
        std::find_if(staging_.items().begin(), staging_.items().end(),
                     [&path](const std::wstring& item) {
                         return item.size() == path.size() &&
                                _wcsicmp(item.c_str(), path.c_str()) == 0;
                     }) == staging_.items().end()) {
        return;
    }
    const std::wstring target = path;
    const bool delete_required = source_delete_required;
    const HWND host = host_;
    std::shared_ptr<StagingMoveQueue> queue = drag_move_queue_;
    if (!drag_move_job_->SubmitCommand([queue, host, target, delete_required]() {
            // 跨进程确认与外壳删除全部在工作线程执行：
            // 存在性查询与 SHFileOperation 在网络路径上都可能是秒级阻塞
            SourceMoveOps ops;
            ops.presence = [](const std::wstring& item) {
                return QueryPathPresence(item);
            };
            ops.remove = [](const std::wstring& item) {
                return RemovePathViaShell(item);
            };
            const bool moved = ConfirmSourceMoved({target}, delete_required, ops);
            {
                std::lock_guard<std::mutex> lock(queue->mutex);
                queue->results.emplace_back(target, moved);
            }
            PostMessageW(host, msg::kStagingMoveDone, 0, 0);
        })) {
        // 队列已满：保留条目并给出真实反馈，绝不静默吞掉失败
        if (island_) {
            island_->NotifyMoveFinalized(false);
        }
    }
}

void App::TakeStagingMoveResults() {
    if (!drag_move_queue_) {
        return;
    }
    std::vector<std::pair<std::wstring, bool>> results;
    {
        std::lock_guard<std::mutex> lock(drag_move_queue_->mutex);
        results.swap(drag_move_queue_->results);
    }
    for (const auto& [path, moved] : results) {
        if (!moved) {
            // 未能确认原数据已移走：保留条目与持久化，只反馈失败
            if (island_) {
                island_->NotifyMoveFinalized(false);
            }
            continue;
        }
        if (!staging_.Remove(path)) {
            // 条目已被用户提前移除或清空：数据一致，无需反馈
            continue;
        }
        if (file_status_) {
            file_status_->Forget(path);
        }
        QueueStagingSave();
        if (island_) {
            island_->NotifyMoveFinalized(true);
        }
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
    if (exiting_ || preferences_.dock_visible == visible) {
        return;
    }
    preferences_.dock_visible = visible;
    QueuePreferencesSave();
    SyncImmersiveGuardEnabled();
    SyncBackdropProbe();
    UpdateProbeState();
    RequestSceneSample();
    if (!dock_) {
        return;
    }
    if (visible) {
        dock_->ShowAnimated();
        catalog_.Refresh(true);
        RequestSceneSample();
    } else {
        dock_->HideAnimated();
    }
}

void App::SetIslandVisible(bool visible) {
    if (exiting_ || preferences_.island_visible == visible) {
        return;
    }
    preferences_.island_visible = visible;
    QueuePreferencesSave();
    pending_open_ = false;
    if (visible) {
        SyncImmersiveGuardEnabled();
        const bool drag_out = island_ != nullptr && island_->DragOutActive();
        const IslandAvailability availability =
            guard_ ? guard_->availability() : IslandAvailability::Disabled;
        if (island_ != nullptr && availability == IslandAvailability::Clear && !exiting_ &&
            !drag_out &&
            IslandPresentationAllowed(true, exiting_, drag_out, availability)) {
            island_->ShowIsland();
            media_.Refresh(true);
            RequestSceneSample();
        }
        SyncBackdropProbe();
    } else {
        SyncImmersiveGuardEnabled();
        if (island_ != nullptr) {
            island_->HideIsland();
        }
        SyncBackdropProbe();
        UpdateProbeState();
        RequestSceneSample();
    }
}

void App::ShowIslandFromTray() {
    if (exiting_) {
        return;
    }
    if (startup_phase_) {
        // 启动编排期间只登记待打开请求，不改偏好、不展示、不展开。
        pending_open_ = true;
        SyncImmersiveGuardEnabled();
        return;
    }
    const IslandAvailability availability =
        guard_ ? guard_->availability() : IslandAvailability::Disabled;
    const IslandOpenDecision decision =
        DecideIslandOpenRequest(availability, preferences_.island_visible, exiting_);
    switch (decision.action) {
        case IslandOpenAction::Ignore:
            return;
        case IslandOpenAction::AwaitPending:
        case IslandOpenAction::BeginProbe:
            pending_open_ = true;
            if (guard_) {
                guard_->CancelPendingDisable();
            }
            SyncImmersiveGuardEnabled();
            return;
        case IslandOpenAction::ShowAndExpand:
            if (decision.persist_preference && !preferences_.island_visible) {
                preferences_.island_visible = true;
                QueuePreferencesSave();
            }
            if (island_ != nullptr) {
                island_->ShowIsland();
                island_->Expand();
            }
            media_.Refresh(true);
            RequestSceneSample();
            SyncImmersiveGuardEnabled();
            return;
    }
}

void App::ClearIslandSceneForSuppression() {
    island_scene_ = SceneSample{};
    // 抑制期整段没有采样：恢复后必须重新确认，不能把抑制前的旧结论直接当成当前环境
    island_scene_governor_.Reset();
    if (island_ != nullptr) {
        island_->SetSceneSample(SceneSample{}, SceneSample{}, false);
    }
}

void App::SyncBackdropProbe() {
    if (!guard_) {
        UpdateProbeState();
        return;
    }
    const bool guard_enabled = guard_->enabled();
    const ImmersiveSnapshot snapshot = guard_->snapshot();
    const bool snapshot_occluding =
        guard_enabled && snapshot.settled && snapshot.session_occluding;
    if (session_occluding_ || snapshot_occluding) {
        // 屏幕被实际占用：立即暂停并释放 DDA 会话，演示模式不走到此分支。
        if (!backdrop_paused_) {
            backdrop_paused_ = true;
            if (probe_ && probe_started_) {
                probe_->SetPaused(true);
            }
        }
        return;
    }
    if (!guard_enabled) {
        if (backdrop_paused_) {
            backdrop_paused_ = false;
            if (probe_) {
                probe_->SetPaused(false);
            }
            // 暂停期间不积累样本：恢复后必须主动补采一次，否则材质会一直停在冻结值
            RequestSceneSample();
        }
        UpdateProbeState();
        return;
    }
    if (!CanResumeIslandProbe(snapshot.settled, snapshot.suppressed,
                              snapshot.session_occluding)) {
        // 抑制保持期与瞬时负向不解除暂停；若从未暂停（仅演示模式抑制），
        // UpdateProbeState 会避开被遮挡主屏并继续为 Dock 采样。
        UpdateProbeState();
        return;
    }
    if (backdrop_paused_) {
        backdrop_paused_ = false;
        if (probe_) {
            probe_->SetPaused(false);
        }
        RequestSceneSample();
    }
    UpdateProbeState();
}

void App::OnOcclusionChanged(bool session_occluding) {
    session_occluding_ = session_occluding;
    SyncBackdropProbe();
}

void App::ApplyIslandAvailability(IslandAvailability from, IslandAvailability to) {
    (void)from;
    const bool drag_out = island_ != nullptr && island_->DragOutActive();
    switch (to) {
        case IslandAvailability::Pending:
            ClearIslandSceneForSuppression();
            SyncBackdropProbe();
            break;
        case IslandAvailability::Clear: {
            SyncBackdropProbe();
            UpdateProbeState();
            // 抑制期间没有任何采样：恢复后必须重新确认环境，而不是沿用抑制前的结论
            island_scene_governor_.Reset();
            RequestSceneSample();
            if (startup_phase_) {
                // 启动展示与待打开请求由 PlayStartupEntrance 统一结算。
                break;
            }
            if (pending_open_) {
                const IslandAvailability availability =
                    guard_ ? guard_->availability() : IslandAvailability::Clear;
                const IslandOpenDecision decision = DecideIslandOpenRequest(
                    availability, preferences_.island_visible, exiting_);
                if (decision.action == IslandOpenAction::ShowAndExpand && !exiting_) {
                    if (decision.persist_preference && !preferences_.island_visible) {
                        preferences_.island_visible = true;
                        QueuePreferencesSave();
                    }
                    if (!drag_out && island_ != nullptr) {
                        island_->ShowIsland();
                        island_->Expand();
                        RequestSceneSample();
                    }
                }
                pending_open_ = false;
            } else if (preferences_.island_visible && !exiting_ && !drag_out &&
                       island_ != nullptr &&
                       IslandPresentationAllowed(preferences_.island_visible, exiting_,
                                                 drag_out, IslandAvailability::Clear)) {
                island_->ShowIsland();
                RequestSceneSample();
            }
            if (!IslandMonitorNeeded() && !pending_open_) {
                SyncImmersiveGuardEnabled();
            }
            media_.Refresh(true);
            break;
        }
        case IslandAvailability::Suppressed:
            ClearIslandSceneForSuppression();
            pending_open_ = false;
            SyncBackdropProbe();
            if (!IslandMonitorNeeded() && !pending_open_) {
                SyncImmersiveGuardEnabled();
            }
            break;
        case IslandAvailability::Disabled:
            pending_open_ = false;
            if (island_ != nullptr && !exiting_) {
                island_->HideIsland();
            }
            SyncBackdropProbe();
            UpdateProbeState();
            break;
    }
}

void App::BeginExit() {
    exiting_ = true;
    pending_open_ = false;
    // 拖出模态内的退出只置状态；停用探测延后到模态收口，避免关机取消时重新进入 Pending 产生延迟抑制隐藏。
    if (guard_) {
        if (island_ != nullptr && island_->DragOutActive()) {
            sync_guard_after_drag_out_ = true;
        } else {
            guard_->SetEnabled(false);
        }
    }
}

void App::OnIslandDragOutFinished() {
    SettleDeferredSceneApply();
    if (!sync_guard_after_drag_out_) {
        return;
    }
    sync_guard_after_drag_out_ = false;
    // 普通退出由 PlayExitAndWait 在模态结束后统一停用探测，实际关停由 Shutdown 收尾；
    // 这里仅在退出已取消时恢复协调器同步，避免取消前提前停用导致重新启用进入 Pending。
    if (exiting_ || !guard_) {
        return;
    }
    SyncImmersiveGuardEnabled();
    SyncBackdropProbe();
}

void App::ScheduleDisplayConfigurationCheck() {
    if (host_ == nullptr || display_change_armed_) {
        return;
    }
    if (SetTimer(host_, kDisplayChangeTimer, kDisplayChangeCoalesceMs, nullptr) != 0) {
        display_change_armed_ = true;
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
    // 主题入口只保留托盘一层：用户右键托盘即可在四套主题间切换。
    HMENU themes = CreatePopupMenu();
    if (themes != nullptr) {
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeGlass, L"光感");
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeFrost, L"磨砂");
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeReflection, L"浮影");
        AppendMenuW(themes, MF_STRING, kTrayCommandThemeAdaptive, L"自适应");
        int selected = kTrayCommandThemeAdaptive;
        if (appearance_ == ThemeKind::Glass) {
            selected = kTrayCommandThemeGlass;
        } else if (appearance_ == ThemeKind::Frost) {
            selected = kTrayCommandThemeFrost;
        } else if (appearance_ == ThemeKind::Reflection) {
            selected = kTrayCommandThemeReflection;
        }
        CheckMenuRadioItem(themes, kTrayCommandThemeGlass, kTrayCommandThemeAdaptive,
                           selected, MF_BYCOMMAND);
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(themes), L"切换主题");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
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
    } else if (command == kTrayCommandThemeGlass) {
        SetAppearance(ThemeKind::Glass);
    } else if (command == kTrayCommandThemeFrost) {
        SetAppearance(ThemeKind::Frost);
    } else if (command == kTrayCommandThemeAdaptive) {
        SetAppearance(ThemeKind::Adaptive);
    } else if (command == kTrayCommandThemeReflection) {
        SetAppearance(ThemeKind::Reflection);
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
    if (window == nullptr || !IsWindow(window)) {
        return;
    }
    // 预览卡片点击已是前台窗口时不重复抢焦点：置顶浮层刚撤下，
    // 再次 SetForegroundWindow 只会带来一次无意义的 z 序抖动
    HWND foreground = GetForegroundWindow();
    if (foreground != nullptr &&
        GetAncestor(foreground, GA_ROOT) == GetAncestor(window, GA_ROOT)) {
        return;
    }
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
    // 与文件页、截图页共用即时投递：不与任何串行任务排队
    if (!RevealPathAsync(target)) {
        Log::Warn("定位任务投递失败: " + WideToUtf8(target));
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
    if (!pin_job_ || !pin_drop_ || paths.empty()) {
        return;
    }
    const std::vector<std::wstring> copy = paths;
    const int index = std::max(0, insert_index);
    const std::shared_ptr<PinDropState> state = pin_drop_;
    if (!pin_job_->SubmitCommand([state, copy, index]() {
            if (!state->alive.load()) {
                return;
            }
            auto result = std::make_unique<PinDropResult>();
            result->insert_index = index;
            if (!DescribeLaunchPaths(copy, &result->entries) || result->entries.empty()) {
                Log::Warn("拖入内容没有可固定的目标");
                return;
            }
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                if (!state->alive.load()) {
                    return;
                }
                state->results.push_back(std::move(result));
            }
            const HWND host = state->notify.load();
            if (host == nullptr || !PostMessageW(host, msg::kPinDropReady, 0, 0)) {
                // 通知无法送达：结果永远不会被消费，立即回收避免泄漏
                std::lock_guard<std::mutex> lock(state->mutex);
                state->results.clear();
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
