#include "platform/immersive/immersive_probe.h"

#include "platform/immersive/immersive_classifier.h"
#include "base/log.h"
#include "platform/capture/screenshot_index.h"

#include <dwmapi.h>
#include <objbase.h>
#include <shellapi.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace gw {
namespace {

constexpr uint64_t kFallbackSampleMs = 1000;
constexpr uint64_t kGeometryCoalesceMs = 100;
constexpr uint64_t kQueryWarnIntervalMs = 30000;
constexpr size_t kOwnerLayers = 4;

// 系统通知状态数值：与纯判定模块保持一致，避免依赖窗口枚举的符号别名。
constexpr uint32_t kQunsNotPresent = 1;

struct WorkerEventContext {
    std::array<HWND, 1 + kOwnerLayers> candidates{};
    int candidate_count{0};
    uint64_t geo_serial{0};
    uint64_t last_geo_event_ms{0};
    bool foreground_event{false};

    void ResetCandidates() {
        candidates.fill(nullptr);
        candidate_count = 0;
    }

    void SetCandidates(const std::array<HWND, 1 + kOwnerLayers>& list, int count) {
        candidates = list;
        candidate_count = count;
    }

    bool Contains(HWND window) const {
        if (window == nullptr) {
            return false;
        }
        for (int i = 0; i < candidate_count; ++i) {
            if (candidates[static_cast<size_t>(i)] == window) {
                return true;
            }
        }
        return false;
    }
};

// WINEVENT_OUTOFCONTEXT 回调在安装钩子的工作线程分发，上下文无需跨线程共享。
thread_local WorkerEventContext* tls_event_context = nullptr;

void CALLBACK ImmersiveEventProc(HWINEVENTHOOK,
                                 DWORD event,
                                 HWND window,
                                 LONG object_id,
                                 LONG child_id,
                                 DWORD,
                                 DWORD) {
    WorkerEventContext* context = tls_event_context;
    if (context == nullptr) {
        return;
    }
    if (event == EVENT_SYSTEM_FOREGROUND) {
        context->foreground_event = true;
        return;
    }
    if (object_id != OBJID_WINDOW || child_id != 0 || !context->Contains(window)) {
        return;
    }
    if (event == EVENT_OBJECT_LOCATIONCHANGE || event == EVENT_OBJECT_SHOW ||
        event == EVENT_OBJECT_HIDE || event == EVENT_OBJECT_CLOAKED ||
        event == EVENT_OBJECT_UNCLOAKED) {
        context->last_geo_event_ms = GetTickCount64();
        ++context->geo_serial;
    }
}

ScreenRect ToScreenRect(const RECT& rect) {
    ScreenRect result;
    result.left = rect.left;
    result.top = rect.top;
    result.right = rect.right;
    result.bottom = rect.bottom;
    return result;
}

std::wstring ProcessImageName(DWORD process_id) {
    if (process_id == 0) {
        return {};
    }
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process_id);
    if (process == nullptr) {
        return {};
    }
    wchar_t buffer[MAX_PATH]{};
    DWORD size = MAX_PATH;
    const bool queried = QueryFullProcessImageNameW(process, 0, buffer, &size) != FALSE;
    CloseHandle(process);
    if (!queried) {
        return {};
    }
    const std::wstring full(buffer, size);
    const size_t slash = full.find_last_of(L"\\/");
    return slash == std::wstring::npos ? full : full.substr(slash + 1);
}

bool IsScreenshotToolProcess(DWORD process_id) {
    const std::wstring name = ProcessImageName(process_id);
    return !name.empty() && IsScreenshotProducerName(name);
}

struct ScreenshotChildSearch {
    bool found{false};
};

BOOL CALLBACK FindScreenshotChildProc(HWND child, LPARAM data) {
    auto* search = reinterpret_cast<ScreenshotChildSearch*>(data);
    if (search == nullptr || child == nullptr) {
        return TRUE;
    }
    DWORD process_id = 0;
    GetWindowThreadProcessId(child, &process_id);
    if (IsScreenshotToolProcess(process_id)) {
        search->found = true;
        return FALSE;
    }
    return TRUE;
}

// 截图工具的全屏选择层不是沉浸全屏应用：若把它判为全屏会先抑制灵动岛，
// 使紧随其后的截图提示被丢弃；UWP 壳窗口需检查子窗口所属的实际应用进程。
bool IsScreenshotToolWindow(HWND window, DWORD process_id, const std::wstring& class_name) {
    if (IsScreenshotToolProcess(process_id)) {
        return true;
    }
    if (class_name != L"ApplicationFrameWindow" &&
        class_name != L"ApplicationFrameInputSinkWindow") {
        return false;
    }
    ScreenshotChildSearch search;
    EnumChildWindows(window, FindScreenshotChildProc, reinterpret_cast<LPARAM>(&search));
    return search.found;
}

WindowSurfaceFacts ReadSurfaceFacts(HWND window) {
    WindowSurfaceFacts facts;
    if (window == nullptr || IsWindow(window) == FALSE) {
        return facts;
    }
    facts.valid = true;
    facts.visible = IsWindowVisible(window) != FALSE;
    facts.minimized = IsIconic(window) != FALSE;
    facts.maximized = IsZoomed(window) != FALSE;

    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked)))) {
        facts.cloaked = cloaked != 0;
    }

    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    facts.own_process = process_id != 0 && process_id == GetCurrentProcessId();

    wchar_t class_name[256]{};
    const int length = GetClassNameW(window, class_name, static_cast<int>(std::size(class_name)));
    if (length > 0) {
        const std::wstring class_text(class_name, static_cast<size_t>(length));
        facts.shell_window = IsImmersiveShellChromeClass(class_text) ||
                             IsScreenshotToolWindow(window, process_id, class_text);
        facts.task_switcher = IsTaskSwitcherChromeClass(class_text);
    }

    const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
    facts.has_caption = (style & WS_CAPTION) == WS_CAPTION;
    facts.resizable_frame = (style & WS_THICKFRAME) == WS_THICKFRAME;

    RECT bounds{};
    bool has_bounds = false;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds,
                                        sizeof(bounds)))) {
        has_bounds = true;
    } else if (GetWindowRect(window, &bounds) != FALSE) {
        has_bounds = true;
    }
    if (has_bounds) {
        facts.frame = ToScreenRect(bounds);
    }
    return facts;
}

struct CollectedEvidence {
    ImmersiveEvidence evidence;
    std::array<HWND, 1 + kOwnerLayers> candidates{};
    int candidate_count{0};
};

CollectedEvidence CollectEvidence() {
    CollectedEvidence collected;
    ImmersiveEvidence& evidence = collected.evidence;
    evidence.timestamp_ms = GetTickCount64();

    QUERY_USER_NOTIFICATION_STATE notification_state = QUNS_ACCEPTS_NOTIFICATIONS;
    const HRESULT query_result = SHQueryUserNotificationState(&notification_state);
    evidence.quns_query_ok = SUCCEEDED(query_result);
    evidence.notification_state =
        evidence.quns_query_ok ? static_cast<uint32_t>(notification_state) : 0;

    const HMONITOR primary_monitor = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO monitor_info{};
    monitor_info.cbSize = sizeof(monitor_info);
    if (primary_monitor != nullptr && GetMonitorInfoW(primary_monitor, &monitor_info) != FALSE) {
        evidence.target_monitor = ToScreenRect(monitor_info.rcMonitor);
        evidence.target_valid = evidence.target_monitor.right > evidence.target_monitor.left &&
                                evidence.target_monitor.bottom > evidence.target_monitor.top;
    }

    const HWND foreground = GetForegroundWindow();
    if (foreground != nullptr) {
        const HWND primary = GetAncestor(foreground, GA_ROOT);
        if (primary != nullptr) {
            ForegroundFacts& facts = evidence.foreground;
            facts.known = true;
            facts.primary = ReadSurfaceFacts(primary);
            collected.candidates[0] = primary;
            collected.candidate_count = 1;
            if (primary_monitor != nullptr) {
                facts.on_target_monitor =
                    MonitorFromWindow(primary, MONITOR_DEFAULTTONEAREST) == primary_monitor;
            }
            HWND current = primary;
            for (size_t i = 0; i < kOwnerLayers; ++i) {
                const HWND owner = GetWindow(current, GW_OWNER);
                if (owner == nullptr) {
                    break;
                }
                facts.owners[i] = ReadSurfaceFacts(owner);
                facts.owner_count = static_cast<int>(i) + 1;
                if (collected.candidate_count < static_cast<int>(collected.candidates.size())) {
                    collected.candidates[static_cast<size_t>(collected.candidate_count)] = owner;
                    ++collected.candidate_count;
                }
                current = owner;
            }
        }
    }
    return collected;
}

}  // namespace

struct ImmersiveProbe::State {
    State() {
        stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        wake_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    }
    ~State() {
        if (stop_event != nullptr) {
            CloseHandle(stop_event);
        }
        if (wake_event != nullptr) {
            CloseHandle(wake_event);
        }
    }

    std::mutex mutex;
    HANDLE stop_event{nullptr};
    HANDLE wake_event{nullptr};
    bool stop{false};
    bool active{false};
    bool alive{true};
    bool failed{false};
    HWND notify{nullptr};
    UINT message{0};
    uint64_t generation{0};
    uint64_t revision{0};
    // 退出保持重启代际：重启前开始的在途采样结果丢弃，避免旧时间戳回退计时起点。
    uint64_t hold_epoch{0};
    bool sample_requested{false};
    ImmersiveSnapshot snapshot{};
    ImmersiveStateMachine machine;
    // NOT_PRESENT 沿用上次实时遮挡值；跨启用代际保留，直到新快照明确更新。
    bool have_occlusion{false};
    bool last_occlusion{false};
};

ImmersiveProbe::ImmersiveProbe(HWND notify, UINT changed_message)
    : state_(std::make_shared<State>()) {
    state_->notify = notify;
    state_->message = changed_message;
    if (state_->stop_event == nullptr || state_->wake_event == nullptr) {
        state_->failed = true;
        ImmersiveSnapshot terminal;
        terminal.settled = true;
        terminal.generation = state_->generation;
        terminal.revision = ++state_->revision;
        state_->snapshot = terminal;
    }
}

ImmersiveProbe::~ImmersiveProbe() {
    RequestStop();
    DetachNotify();
    JoinFor(2000);
}

void ImmersiveProbe::PublishTerminal(std::shared_ptr<State> state, bool failed) {
    if (!state) {
        return;
    }
    std::lock_guard<std::mutex> lock(state->mutex);
    if (failed) {
        state->failed = true;
    }
    ImmersiveSnapshot terminal;
    terminal.settled = true;
    terminal.suppressed = false;
    terminal.reasons = 0;
    terminal.quns_raw = 0;
    terminal.foreground_fullscreen = false;
    terminal.session_occluding = false;
    terminal.generation = state->generation;
    terminal.revision = ++state->revision;
    state->snapshot = terminal;
    if (state->notify != nullptr && state->message != 0) {
        PostMessageW(state->notify, state->message, 0, 0);
    }
}

void ImmersiveProbe::Start() {
    if (!state_ || thread_.joinable() || state_->failed) {
        return;
    }
    try {
        thread_ = std::thread(&ImmersiveProbe::RunWorker, state_);
    } catch (...) {
        PublishTerminal(state_, true);
    }
}

void ImmersiveProbe::SetActive(bool active) {
    if (!state_) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->alive) {
        return;
    }
    if (state_->failed) {
        // 异常终态保持 settled 快照，交由上层直接收敛，不复活已退出线程。
        return;
    }
    if (state_->active == active) {
        return;
    }
    state_->active = active;
    ++state_->generation;
    // 启用时立即请求首帧采样：工作线程可能尚未观察到停用边沿，不能只依赖激活转换。
    state_->sample_requested = active;
    state_->machine.Reset();
    ImmersiveSnapshot reset;
    reset.generation = state_->generation;
    reset.revision = ++state_->revision;
    state_->snapshot = reset;
    if (state_->wake_event != nullptr) {
        SetEvent(state_->wake_event);
    }
}

void ImmersiveProbe::Request() {
    if (!state_) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->alive || state_->failed || !state_->active) {
        return;
    }
    state_->sample_requested = true;
    if (state_->wake_event != nullptr) {
        SetEvent(state_->wake_event);
    }
}

void ImmersiveProbe::RequestRestartHold() {
    if (!state_) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->alive || state_->failed) {
        return;
    }
    state_->machine.RestartExitHold(GetTickCount64());
    if (state_->active) {
        ++state_->hold_epoch;
        state_->sample_requested = true;
        if (state_->wake_event != nullptr) {
            SetEvent(state_->wake_event);
        }
    }
}

ImmersiveSnapshot ImmersiveProbe::Current() const {
    if (!state_) {
        return {};
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    return state_->snapshot;
}

void ImmersiveProbe::DetachNotify() {
    if (!state_) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->notify = nullptr;
    state_->message = 0;
    state_->alive = false;
    state_->sample_requested = false;
}

void ImmersiveProbe::RequestStop() {
    if (!state_) {
        return;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->stop = true;
    if (state_->stop_event != nullptr) {
        SetEvent(state_->stop_event);
    }
    if (state_->wake_event != nullptr) {
        SetEvent(state_->wake_event);
    }
}

bool ImmersiveProbe::JoinFor(unsigned timeout_ms) {
    if (!thread_.joinable()) {
        return true;
    }
    const HANDLE handle = static_cast<HANDLE>(thread_.native_handle());
    const DWORD wait = WaitForSingleObject(handle, timeout_ms);
    if (wait == WAIT_OBJECT_0) {
        thread_.join();
        return true;
    }
    // 超时分离：线程只持有共享状态，停止事件就绪后会自行收尾释放状态。
    thread_.detach();
    return false;
}

void ImmersiveProbe::RunWorker(std::shared_ptr<State> state) {
    // 工作线程独立初始化 COM 与 DPI 感知，避免继承界面线程状态并保证物理像素坐标一致。
    struct ComScope {
        HRESULT result;
        ComScope() : result(CoInitializeEx(nullptr, COINIT_MULTITHREADED)) {}
        ~ComScope() {
            if (SUCCEEDED(result)) {
                CoUninitialize();
            }
        }
    };
    const ComScope com_scope;
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);

    WorkerEventContext context;
    tls_event_context = &context;
    std::vector<HWINEVENTHOOK> hooks;
    bool warned_hooks = false;

    const auto uninstall_hooks = [&]() {
        for (HWINEVENTHOOK hook : hooks) {
            if (hook != nullptr) {
                UnhookWinEvent(hook);
            }
        }
        hooks.clear();
        context.ResetCandidates();
        context.foreground_event = false;
        context.geo_serial = 0;
        context.last_geo_event_ms = 0;
    };
    const auto install_hooks = [&]() {
        if (!hooks.empty()) {
            return;
        }
        constexpr DWORD kEvents[] = {EVENT_SYSTEM_FOREGROUND, EVENT_OBJECT_LOCATIONCHANGE,
                                     EVENT_OBJECT_SHOW,       EVENT_OBJECT_HIDE,
                                     EVENT_OBJECT_CLOAKED,    EVENT_OBJECT_UNCLOAKED};
        for (const DWORD event : kEvents) {
            const HWINEVENTHOOK hook =
                SetWinEventHook(event, event, nullptr, &ImmersiveEventProc, 0, 0,
                                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
            if (hook != nullptr) {
                hooks.push_back(hook);
            }
        }
        if (hooks.size() < std::size(kEvents) && !warned_hooks) {
            warned_hooks = true;
            Log::Warn("沉浸场景事件订阅不完整，退化为前台事件与周期兜底");
        }
    };

    bool local_active = false;
    bool want_immediate = false;
    bool geo_pending = false;
    uint64_t geo_next_ms = 0;
    uint64_t geo_recheck_ms = 0;
    uint64_t geo_seen_serial = 0;
    uint64_t last_sample_ms = 0;
    uint64_t next_wake_ms = 0;
    uint64_t last_query_warn_ms = 0;

    try {
        for (;;) {
            bool stop = false;
            bool active = false;
            bool requested = false;
            {
                std::lock_guard<std::mutex> lock(state->mutex);
                stop = state->stop;
                active = state->active;
                if (state->sample_requested) {
                    requested = active;
                    state->sample_requested = false;
                }
            }
            if (stop) {
                break;
            }
            if (active != local_active) {
                if (active) {
                    local_active = true;
                    context.ResetCandidates();
                    context.foreground_event = false;
                    context.geo_serial = 0;
                    context.last_geo_event_ms = 0;
                    geo_seen_serial = 0;
                    geo_pending = false;
                    geo_next_ms = 0;
                    geo_recheck_ms = 0;
                    last_sample_ms = 0;
                    next_wake_ms = 0;
                    want_immediate = true;
                    install_hooks();
                } else {
                    uninstall_hooks();
                    local_active = false;
                    want_immediate = false;
                    geo_pending = false;
                    geo_next_ms = 0;
                    geo_recheck_ms = 0;
                    geo_seen_serial = 0;
                    last_sample_ms = 0;
                    next_wake_ms = 0;
                    hooks.clear();
                }
            }
            if (!local_active) {
                HANDLE handles[2] = {state->stop_event, state->wake_event};
                const DWORD wait = WaitForMultipleObjects(2, handles, FALSE, INFINITE);
                if (wait == WAIT_FAILED) {
                    break;
                }
                continue;
            }
            if (requested) {
                want_immediate = true;
            }

            // 先处理队列中的系统事件再裁决是否采样，合并同一批事件风暴。
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (context.foreground_event) {
                context.foreground_event = false;
                want_immediate = true;
            }
            if (context.geo_serial != geo_seen_serial) {
                geo_seen_serial = context.geo_serial;
                const uint64_t event_time = context.last_geo_event_ms;
                if (!geo_pending) {
                    const uint64_t now_event = GetTickCount64();
                    geo_pending = true;
                    geo_next_ms = last_sample_ms == 0
                                      ? now_event
                                      : std::max(now_event, last_sample_ms + kGeometryCoalesceMs);
                }
                geo_recheck_ms = event_time + kGeometryCoalesceMs;
            }

            const uint64_t now = GetTickCount64();
            const uint64_t throttle_floor =
                last_sample_ms == 0 ? now : last_sample_ms + kGeometryCoalesceMs;
            bool due = false;
            if (want_immediate) {
                due = true;
            } else if (geo_pending) {
                due = now >= std::max(geo_next_ms, throttle_floor);
            } else if (geo_recheck_ms != 0) {
                due = now >= geo_recheck_ms && now >= throttle_floor;
            }
            if (!due && next_wake_ms != 0 && now >= next_wake_ms) {
                due = true;
            }
            if (!due && (last_sample_ms == 0 || now - last_sample_ms >= kFallbackSampleMs)) {
                due = true;
            }

            if (due) {
                want_immediate = false;
                const uint64_t sample_time = GetTickCount64();
                last_sample_ms = sample_time;
                if (geo_pending) {
                    geo_pending = false;
                }
                if (geo_recheck_ms != 0 && sample_time >= geo_recheck_ms) {
                    geo_recheck_ms = 0;
                }
                uint64_t generation = 0;
                uint64_t hold_epoch = 0;
                bool can_publish = false;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->alive && state->active && !state->failed) {
                        generation = state->generation;
                        hold_epoch = state->hold_epoch;
                        can_publish = true;
                    }
                }
                if (!can_publish) {
                    next_wake_ms = 0;
                    continue;
                }

                CollectedEvidence collected = CollectEvidence();
                collected.evidence.timestamp_ms = sample_time;
                if (!collected.evidence.quns_query_ok) {
                    if (last_query_warn_ms == 0 ||
                        sample_time - last_query_warn_ms >= kQueryWarnIntervalMs) {
                        last_query_warn_ms = sample_time;
                        Log::Warn("系统通知状态查询失败，沉浸判定仅依据前台几何");
                    }
                }
                context.SetCandidates(collected.candidates, collected.candidate_count);
                const ImmersiveVerdict verdict = EvaluateImmersive(collected.evidence);

                uint64_t computed_wake = 0;
                bool published = false;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->alive && state->active && !state->failed &&
                        state->generation == generation &&
                        state->hold_epoch == hold_epoch) {
                        ImmersiveVerdict effective = verdict;
                        if (!verdict.session_unavailable && !verdict.transient_shell_session) {
                            state->last_occlusion = verdict.session_occluding;
                            state->have_occlusion = true;
                        } else {
                            effective.session_occluding = state->last_occlusion;
                        }
                        const bool suppressed = state->machine.Update(
                            effective, collected.evidence.timestamp_ms, kImmersiveExitHoldMs,
                            &computed_wake);
                        ImmersiveSnapshot next;
                        next.settled = true;
                        next.suppressed = suppressed;
                        next.reasons = state->machine.reasons();
                        next.quns_raw = collected.evidence.quns_query_ok
                                            ? collected.evidence.notification_state
                                            : 0;
                        next.foreground_fullscreen = verdict.foreground_fullscreen;
                        next.session_occluding =
                            state->have_occlusion ? state->last_occlusion : false;
                        next.generation = generation;
                        const ImmersiveSnapshot& previous = state->snapshot;
                        const bool changed =
                            !previous.settled || previous.suppressed != next.suppressed ||
                            previous.reasons != next.reasons ||
                            previous.session_occluding != next.session_occluding;
                        if (changed) {
                            next.revision = ++state->revision;
                            state->snapshot = next;
                            if (state->notify != nullptr && state->message != 0) {
                                PostMessageW(state->notify, state->message, 0, 0);
                            }
                        } else {
                            next.revision = previous.revision;
                            state->snapshot = next;
                        }
                        published = true;
                    }
                }
                next_wake_ms = published ? computed_wake : 0;
                continue;
            }

            uint64_t next_due = 0;
            const auto consider = [&next_due](uint64_t due_ms) {
                if (due_ms == 0) {
                    return;
                }
                if (next_due == 0 || due_ms < next_due) {
                    next_due = due_ms;
                }
            };
            const uint64_t now_wait = GetTickCount64();
            const uint64_t wait_floor =
                last_sample_ms == 0 ? now_wait : last_sample_ms + kGeometryCoalesceMs;
            if (geo_pending) {
                consider(std::max(geo_next_ms, wait_floor));
            }
            if (geo_recheck_ms != 0) {
                consider(std::max(geo_recheck_ms, wait_floor));
            }
            if (next_wake_ms != 0) {
                consider(next_wake_ms);
            }
            consider(last_sample_ms == 0 ? now_wait : last_sample_ms + kFallbackSampleMs);
            DWORD timeout = 0;
            if (next_due > now_wait) {
                const uint64_t remaining = next_due - now_wait;
                timeout = static_cast<DWORD>(std::min<uint64_t>(remaining, 0xFFFFFFFFull));
            }
            HANDLE handles[2] = {state->stop_event, state->wake_event};
            const DWORD wait =
                MsgWaitForMultipleObjects(2, handles, FALSE, timeout, QS_ALLINPUT);
            if (wait == WAIT_FAILED) {
                break;
            }
        }
    } catch (...) {
        uninstall_hooks();
        PublishTerminal(state, true);
        Log::Error("沉浸场景探测线程异常退出");
        tls_event_context = nullptr;
        return;
    }
    uninstall_hooks();
    tls_event_context = nullptr;
}

}  // namespace gw
