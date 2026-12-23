#include "platform/immersive/immersive_probe.h"

#include "base/log.h"
#include "platform/immersive/immersive_classifier.h"
#include "platform/immersive/immersive_facts.h"
#include "platform/immersive/immersive_schedule.h"
#include "platform/runtime/notify_target.h"

#include <objbase.h>
#include <windows.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <vector>

namespace gw {
namespace {

constexpr uint64_t kGeometryCoalesceMs = 100;
constexpr uint64_t kQueryWarnIntervalMs = 30000;
constexpr ImmersiveTiming kImmersiveTiming{};

struct WorkerEventContext {
    std::array<HWND, kEvidenceCandidateCount> candidates{};
    int candidate_count{0};
    uint64_t geo_serial{0};
    uint64_t last_geo_event_ms{0};
    bool foreground_event{false};

    void ResetCandidates() {
        candidates.fill(nullptr);
        candidate_count = 0;
    }

    void SetCandidates(const std::array<HWND, kEvidenceCandidateCount>& list, int count) {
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
    // 后台只持有通知目标：停止或窗口重建后不再向旧句柄投递
    std::shared_ptr<NotifyTarget> target{std::make_shared<NotifyTarget>()};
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
    state_->target->Bind(notify, NotifyTarget::NextGeneration());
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

void ImmersiveProbe::PublishTerminal(std::shared_ptr<State> state, bool failed,
                                    const std::shared_ptr<WorkerToken>& token) {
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
    if (state->message != 0 && (!token || !token->readonly.load())) {
        state->target->Post(state->message, 0, 0, state->target->generation());
    }
}

void ImmersiveProbe::Start() {
    if (!state_ || worker_.started() || state_->failed) {
        return;
    }
    auto state = state_;
    if (!worker_.Start([state](std::shared_ptr<WorkerToken> token) {
            RunWorker(state, std::move(token));
        })) {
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
    state_->machine.RestartExitHold(GetTickCount64(), ImmersiveTiming{});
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
    state_->target->Revoke();
    state_->message = 0;
    state_->alive = false;
    state_->sample_requested = false;
}

void ImmersiveProbe::RequestStop() {
    if (!state_) {
        return;
    }
    {
        std::lock_guard<std::mutex> lock(state_->mutex);
        state_->stop = true;
        if (state_->stop_event != nullptr) {
            SetEvent(state_->stop_event);
        }
        if (state_->wake_event != nullptr) {
            SetEvent(state_->wake_event);
        }
    }
    worker_.RequestStop();
}

bool ImmersiveProbe::JoinFor(unsigned timeout_ms) {
    return worker_.JoinFor(timeout_ms) == WorkerThread::JoinResult::Joined;
}

void ImmersiveProbe::RunWorker(std::shared_ptr<State> state,
                               std::shared_ptr<WorkerToken> token) {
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
    // 会话记忆与覆盖层缓存只由探测线程访问，不进入跨线程共享状态。
    HWND session_window = nullptr;
    uint32_t session_process_id = 0;
    SwitchOverlayTracker overlays;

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
    // 连续稳定样本数：驱动纯兜底轮询退避，事件路径不受影响。
    uint64_t stable_samples = 0;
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
                    stable_samples = 0;
                    next_wake_ms = 0;
                    want_immediate = true;
                    session_window = nullptr;
                    session_process_id = 0;
                    overlays.Reset();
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
                    stable_samples = 0;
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
            // 兜底间隔随稳定样本退避；事件与几何变化仍按原节奏即时采样。
            const uint64_t fallback_ms = immersive::NextFallbackIntervalMs(stable_samples);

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
            if (!due && (last_sample_ms == 0 || now - last_sample_ms >= fallback_ms)) {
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

                CollectedEvidence collected = CollectImmersiveEvidence();
                collected.evidence.timestamp_ms = sample_time;
                if (!collected.evidence.quns_query_ok) {
                    if (last_query_warn_ms == 0 ||
                        sample_time - last_query_warn_ms >= kQueryWarnIntervalMs) {
                        last_query_warn_ms = sample_time;
                        Log::Warn("系统通知状态查询失败，沉浸判定仅依据前台几何");
                    }
                }

                // 会话窗口句柄被回收或进程变化时立即清除，避免误认其他窗口。
                if (session_window != nullptr) {
                    DWORD process_id = 0;
                    GetWindowThreadProcessId(session_window, &process_id);
                    if (IsWindow(session_window) == FALSE ||
                        (session_process_id != 0 && process_id != session_process_id)) {
                        session_window = nullptr;
                        session_process_id = 0;
                    }
                }
                if (session_window != nullptr) {
                    const WindowSurfaceFacts facts = ReadSurfaceFacts(session_window);
                    // 记忆窗口已退出全屏（可见且未收起但不再覆盖主屏）时清除；
                    // 否则它随后被最小化时会被误判为会话还原，推迟恢复。
                    const bool windowed_exit =
                        collected.evidence.target_valid && facts.valid && facts.visible &&
                        !facts.minimized && !facts.cloaked &&
                        !ImmersiveSurfaceCoversMonitor(facts, collected.evidence.target_monitor);
                    if (!facts.valid || windowed_exit) {
                        session_window = nullptr;
                        session_process_id = 0;
                    } else {
                        collected.evidence.session_known = true;
                        collected.evidence.session_window = facts;
                        for (int i = 0; i < collected.candidate_count; ++i) {
                            if (collected.candidates[static_cast<size_t>(i)] == session_window) {
                                collected.evidence.session_in_foreground_chain = true;
                                break;
                            }
                        }
                    }
                }

                // 先按无覆盖层求值：仅当前台本身不构成正向时才允许覆盖层条件重扫。
                const ImmersiveVerdict provisional = EvaluateImmersive(collected.evidence);
                const HWND foreground_root =
                    collected.evidence.foreground.known ? collected.candidates[0] : nullptr;
                collected.evidence.switch_overlay_visible = overlays.Refresh(
                    foreground_root,
                    provisional.evidence == ImmersiveEvidenceKind::Positive);
                const ImmersiveVerdict verdict = EvaluateImmersive(collected.evidence);

                // 正向时记忆提供全屏的窗口，供切换与还原判定复用。
                if (verdict.evidence == ImmersiveEvidenceKind::Positive &&
                    verdict.session_index >= 0 &&
                    verdict.session_index < kForegroundLayerCount) {
                    const HWND candidate =
                        collected.candidates[static_cast<size_t>(verdict.session_index)];
                    if (candidate != nullptr && candidate != session_window) {
                        DWORD process_id = 0;
                        GetWindowThreadProcessId(candidate, &process_id);
                        session_window = candidate;
                        session_process_id = process_id;
                    }
                }

                // 覆盖层句柄加入事件过滤集合，其显隐与 cloak 变化可直接触发重采样。
                std::array<HWND, kSwitchOverlayClassCount> overlay_handles{};
                const int overlay_count = overlays.handles(&overlay_handles);
                for (int i = 0;
                     i < overlay_count && collected.candidate_count < kEvidenceCandidateCount; ++i) {
                    collected.candidates[static_cast<size_t>(collected.candidate_count)] =
                        overlay_handles[static_cast<size_t>(i)];
                    ++collected.candidate_count;
                }
                context.SetCandidates(collected.candidates, collected.candidate_count);

                uint64_t computed_wake = 0;
                bool published = false;
                bool snapshot_changed = false;
                {
                    std::lock_guard<std::mutex> lock(state->mutex);
                    if (state->alive && state->active && !state->failed &&
                        state->generation == generation &&
                        state->hold_epoch == hold_epoch) {
                        if (verdict.evidence != ImmersiveEvidenceKind::Neutral) {
                            state->last_occlusion = verdict.session_occluding;
                            state->have_occlusion = true;
                        }
                        const bool suppressed = state->machine.Update(
                            verdict, sample_time, kImmersiveTiming, &computed_wake);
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
                        next.switch_session =
                            (verdict.neutral_reasons &
                             NeutralReasonBit(ImmersiveNeutralReason::SwitchSession)) != 0;
                        next.session_restore =
                            (verdict.neutral_reasons &
                             NeutralReasonBit(ImmersiveNeutralReason::SessionRestore)) != 0;
                        next.generation = generation;
                        const ImmersiveSnapshot& previous = state->snapshot;
                        const bool changed =
                            !previous.settled || previous.suppressed != next.suppressed ||
                            previous.reasons != next.reasons ||
                            previous.session_occluding != next.session_occluding ||
                            previous.switch_session != next.switch_session ||
                            previous.session_restore != next.session_restore;
                        if (changed) {
                            snapshot_changed = true;
                            next.revision = ++state->revision;
                            state->snapshot = next;
                            if (state->message != 0 && !token->readonly.load()) {
                                state->target->Post(state->message, 0, 0,
                                                    state->target->generation());
                            }
                        } else {
                            next.revision = previous.revision;
                            state->snapshot = next;
                        }
                        published = true;
                    }
                }
                next_wake_ms = published ? computed_wake : 0;
                // 一次采样有变化就重置退避；连续无变化才逐步拉长兜底间隔。
                stable_samples = snapshot_changed ? 0 : stable_samples + 1;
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
            consider(last_sample_ms == 0 ? now_wait : last_sample_ms + fallback_ms);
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
        PublishTerminal(state, true, token);
        Log::Error("沉浸场景探测线程异常退出");
        tls_event_context = nullptr;
        return;
    }
    uninstall_hooks();
    tls_event_context = nullptr;
}

}  // namespace gw
