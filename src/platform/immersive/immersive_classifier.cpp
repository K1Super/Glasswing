#include "platform/immersive/immersive_classifier.h"

#include <algorithm>
#include <string_view>

namespace gw {
namespace {

// 系统通知状态数值：纯逻辑层不引用窗口头文件，保持与系统枚举一致。
constexpr uint32_t kQunsNotPresent = 1;
constexpr uint32_t kQunsRunningD3dFullScreen = 3;
constexpr uint32_t kQunsPresentationMode = 4;

constexpr int kMonitorCoverTolerancePx = 2;

uint64_t Deadline(uint64_t now_ms, uint64_t delta_ms) {
    return delta_ms > UINT64_MAX - now_ms ? UINT64_MAX : now_ms + delta_ms;
}

bool IntersectionContainsFraction(const ScreenRect& frame,
                                  const ScreenRect& monitor,
                                  double fraction) {
    const int64_t monitor_width = static_cast<int64_t>(monitor.right) - monitor.left;
    const int64_t monitor_height = static_cast<int64_t>(monitor.bottom) - monitor.top;
    if (monitor_width <= 0 || monitor_height <= 0) {
        return false;
    }
    const int64_t frame_width = static_cast<int64_t>(frame.right) - frame.left;
    const int64_t frame_height = static_cast<int64_t>(frame.bottom) - frame.top;
    if (frame_width <= 0 || frame_height <= 0) {
        return false;
    }
    const int64_t left = std::max<int64_t>(frame.left, monitor.left);
    const int64_t top = std::max<int64_t>(frame.top, monitor.top);
    const int64_t right = std::min<int64_t>(frame.right, monitor.right);
    const int64_t bottom = std::min<int64_t>(frame.bottom, monitor.bottom);
    if (right <= left || bottom <= top) {
        return false;
    }
    const double cover_width = static_cast<double>(right - left) / static_cast<double>(monitor_width);
    const double cover_height = static_cast<double>(bottom - top) / static_cast<double>(monitor_height);
    return cover_width >= fraction && cover_height >= fraction;
}

bool SurfaceEligible(const WindowSurfaceFacts& surface) {
    if (!surface.valid || !surface.visible || surface.minimized || surface.cloaked ||
        surface.shell_window || surface.own_process) {
        return false;
    }
    // 普通可调整最大化窗口不算全屏：不要求系统标题栏，覆盖自定义标题栏最大化窗口。
    return !(surface.maximized && surface.resizable_frame);
}

bool SurfaceCoversMonitor(const WindowSurfaceFacts& surface, const ScreenRect& monitor) {
    const int64_t width = static_cast<int64_t>(surface.frame.right) - surface.frame.left;
    const int64_t height = static_cast<int64_t>(surface.frame.bottom) - surface.frame.top;
    if (width <= 0 || height <= 0) {
        return false;
    }
    return surface.frame.left <= monitor.left + kMonitorCoverTolerancePx &&
           surface.frame.top <= monitor.top + kMonitorCoverTolerancePx &&
           surface.frame.right >= monitor.right - kMonitorCoverTolerancePx &&
           surface.frame.bottom >= monitor.bottom - kMonitorCoverTolerancePx;
}

bool CoversAtLeastThreshold(const ScreenRect& frame, const ScreenRect& monitor) {
    return IntersectionContainsFraction(frame, monitor, 0.90);
}

bool TargetUsable(const ImmersiveEvidence& evidence) {
    return evidence.target_valid &&
           evidence.target_monitor.right > evidence.target_monitor.left &&
           evidence.target_monitor.bottom > evidence.target_monitor.top;
}

bool ForegroundChainHasTaskSwitcher(const ForegroundFacts& foreground) {
    if (!foreground.known) {
        return false;
    }
    if (foreground.primary.task_switcher) {
        return true;
    }
    const int count = std::clamp(foreground.owner_count, 0, 4);
    for (int i = 0; i < count; ++i) {
        if (foreground.owners[static_cast<size_t>(i)].task_switcher) {
            return true;
        }
    }
    return false;
}

struct PositiveOutcome {
    bool positive{false};
    uint32_t reasons{0};
    bool foreground_fullscreen{false};
    bool session_occluding{false};
    int session_index{-1};
};

PositiveOutcome EvaluatePositive(const ImmersiveEvidence& evidence) {
    PositiveOutcome outcome;
    const bool target_usable = TargetUsable(evidence);

    bool foreground_fullscreen = false;
    int session_index = -1;
    if (target_usable && evidence.foreground.known) {
        const ForegroundFacts& foreground = evidence.foreground;
        if (SurfaceEligible(foreground.primary) &&
            SurfaceCoversMonitor(foreground.primary, evidence.target_monitor)) {
            foreground_fullscreen = true;
            session_index = 0;
        } else {
            const int count = std::clamp(foreground.owner_count, 0, 4);
            for (int i = 0; i < count; ++i) {
                const WindowSurfaceFacts& owner = foreground.owners[static_cast<size_t>(i)];
                if (SurfaceEligible(owner) &&
                    SurfaceCoversMonitor(owner, evidence.target_monitor)) {
                    foreground_fullscreen = true;
                    session_index = i + 1;
                    break;
                }
            }
        }
    }

    const bool presentation =
        evidence.quns_query_ok && evidence.notification_state == kQunsPresentationMode;

    bool d3d = false;
    if (evidence.quns_query_ok && evidence.notification_state == kQunsRunningD3dFullScreen &&
        target_usable && evidence.foreground.known && evidence.foreground.on_target_monitor) {
        const WindowSurfaceFacts& primary = evidence.foreground.primary;
        const bool standard_decorated = primary.has_caption && primary.resizable_frame;
        d3d = SurfaceEligible(primary) && !standard_decorated &&
              !(primary.maximized && primary.resizable_frame) &&
              CoversAtLeastThreshold(primary.frame, evidence.target_monitor);
    }

    // 前台移到其他显示器时，主屏仍被会话窗口实际占用：保持沉浸会话。
    bool session_occupation = false;
    if (!foreground_fullscreen && !d3d && target_usable && evidence.foreground.known &&
        !evidence.foreground.on_target_monitor && evidence.session_known &&
        SurfaceEligible(evidence.session_window) &&
        SurfaceCoversMonitor(evidence.session_window, evidence.target_monitor)) {
        session_occupation = true;
    }

    uint32_t reasons = 0;
    if (foreground_fullscreen) {
        reasons |= static_cast<uint32_t>(ImmersiveReason::GeometricFullscreen);
    }
    if (presentation) {
        reasons |= static_cast<uint32_t>(ImmersiveReason::PresentationMode);
    }
    if (d3d) {
        reasons |= static_cast<uint32_t>(ImmersiveReason::D3dFullscreen);
    }
    if (session_occupation) {
        reasons |= static_cast<uint32_t>(ImmersiveReason::SessionOccupation);
    }

    outcome.positive = foreground_fullscreen || presentation || d3d || session_occupation;
    outcome.reasons = reasons;
    outcome.foreground_fullscreen = foreground_fullscreen;
    outcome.session_occluding = foreground_fullscreen || d3d || session_occupation;
    outcome.session_index = foreground_fullscreen ? session_index : (d3d ? 0 : -1);
    return outcome;
}

bool SessionRestoreActive(const ImmersiveEvidence& evidence) {
    if (!evidence.session_known || !evidence.session_window.valid) {
        return false;
    }
    if (!evidence.session_window.minimized && !evidence.session_window.cloaked) {
        return false;
    }
    return evidence.session_in_foreground_chain || !evidence.foreground.known;
}

constexpr std::wstring_view kSwitchOverlayClasses[] = {
    L"XamlExplorerHostIslandWindow",
    L"MultitaskingViewFrame",
    L"#32771",
};

static_assert(sizeof(kSwitchOverlayClasses) / sizeof(kSwitchOverlayClasses[0]) ==
                  static_cast<size_t>(kSwitchOverlayClassCount),
              "覆盖层类目数量必须与 kSwitchOverlayClassCount 一致");

}  // namespace

bool IsImmersiveShellChromeClass(std::wstring_view class_name) {
    // 精确匹配，避免把名称相近的应用窗口误归类为系统外壳。
    static constexpr std::wstring_view kClasses[] = {
        L"Progman",
        L"WorkerW",
        L"Shell_TrayWnd",
        L"Shell_SecondaryTrayWnd",
        L"MultitaskingViewFrame",
        L"ForegroundStaging",
        L"TaskListThumbnailWnd",
        L"TaskListOverlayWnd",
        L"XamlExplorerHostIslandWindow",
        L"Shell_InputSwitchTopLevelWindow",
        L"MSCTFIME UI",
        L"IME",
        L"Default IME",
        L"tooltips_class32",
        L"#32768",
    };
    for (const std::wstring_view known : kClasses) {
        if (class_name == known) {
            return true;
        }
    }
    return false;
}

bool IsTaskSwitcherChromeClass(std::wstring_view class_name) {
    // Alt+Tab 与任务视图在会话期接管前台：它们与桌面、任务栏不同，
    // 只是全屏会话之上的一次视图切换，不能作为“已退出全屏”的证据。
    static constexpr std::wstring_view kClasses[] = {
        L"MultitaskingViewFrame",
        L"XamlExplorerHostIslandWindow",
        L"TaskListThumbnailWnd",
        L"TaskListOverlayWnd",
        L"ForegroundStaging",
    };
    for (const std::wstring_view known : kClasses) {
        if (class_name == known) {
            return true;
        }
    }
    return false;
}

bool IsSwitchOverlayClass(std::wstring_view class_name) {
    for (const std::wstring_view known : kSwitchOverlayClasses) {
        if (class_name == known) {
            return true;
        }
    }
    return false;
}

std::span<const std::wstring_view> SwitchOverlayClasses() {
    return kSwitchOverlayClasses;
}

bool CoversAtLeast(const ScreenRect& frame, const ScreenRect& monitor, double fraction) {
    if (fraction < 0.0 || fraction > 1.0) {
        return false;
    }
    return IntersectionContainsFraction(frame, monitor, fraction);
}

bool ImmersiveSurfaceCoversMonitor(const WindowSurfaceFacts& surface,
                                   const ScreenRect& monitor) {
    return SurfaceCoversMonitor(surface, monitor);
}

bool AcceptSwitchOverlay(const SwitchOverlayFacts& facts, bool switch_modifier_held) {
    if (!facts.valid || !facts.visible || facts.cloaked || facts.own_process ||
        !facts.has_frame) {
        return false;
    }
    return facts.is_foreground || switch_modifier_held;
}

bool ShouldRescanSwitchOverlay(bool switch_modifier_held, bool evidence_would_be_positive) {
    return switch_modifier_held || !evidence_would_be_positive;
}

bool SwitchOverlayCacheUsable(bool window_alive,
                              uint32_t cached_process_id,
                              uint32_t current_process_id) {
    return window_alive &&
           (cached_process_id == 0 || cached_process_id == current_process_id);
}

ImmersiveVerdict EvaluateImmersive(const ImmersiveEvidence& evidence) {
    ImmersiveVerdict verdict;
    const bool quns_ok = evidence.quns_query_ok;
    const uint32_t quns = evidence.notification_state;
    if (quns_ok && quns == kQunsNotPresent) {
        // 锁屏/屏保/会话切换期间事实不可信：中性，不改写抑制态。
        verdict.evidence = ImmersiveEvidenceKind::Neutral;
        verdict.neutral_reasons = NeutralReasonBit(ImmersiveNeutralReason::PlatformUnavailable);
        return verdict;
    }

    if (evidence.switch_overlay_visible ||
        ForegroundChainHasTaskSwitcher(evidence.foreground)) {
        // 切换视图期间前台可能已落到最小化窗口、桌面或空窗口：
        // 只要切换会话成立就按中性处理，不产生负向证据。
        verdict.evidence = ImmersiveEvidenceKind::Neutral;
        verdict.neutral_reasons = NeutralReasonBit(ImmersiveNeutralReason::SwitchSession);
        return verdict;
    }

    const PositiveOutcome positive = EvaluatePositive(evidence);
    verdict.reasons = positive.reasons;
    verdict.foreground_fullscreen = positive.foreground_fullscreen;
    verdict.session_occluding = positive.session_occluding;
    verdict.session_index = positive.session_index;
    if (positive.positive) {
        verdict.evidence = ImmersiveEvidenceKind::Positive;
        return verdict;
    }

    if (SessionRestoreActive(evidence)) {
        // 会话窗口被系统收起且仍在前台链路：属于还原过程，不是真实退出。
        verdict.evidence = ImmersiveEvidenceKind::Neutral;
        verdict.neutral_reasons = NeutralReasonBit(ImmersiveNeutralReason::SessionRestore);
        return verdict;
    }

    verdict.evidence = ImmersiveEvidenceKind::Negative;
    return verdict;
}

bool ImmersiveStateMachine::Update(const ImmersiveVerdict& verdict,
                                   uint64_t now_ms,
                                   const ImmersiveTiming& timing,
                                   uint64_t* next_wake_ms) {
    if (next_wake_ms != nullptr) {
        *next_wake_ms = 0;
    }
    ClampSettleDeadline(now_ms, timing);

    bool neutral = verdict.evidence == ImmersiveEvidenceKind::Neutral;
    const bool restore = ResolveRestoreNeutral(verdict, now_ms, timing, &neutral);
    if (neutral) {
        return ApplyNeutral(verdict.neutral_reasons, now_ms, timing, restore, next_wake_ms);
    }
    if (verdict.evidence == ImmersiveEvidenceKind::Positive) {
        return ApplyPositive(verdict.reasons);
    }
    return ApplyNegative(now_ms, timing, next_wake_ms);
}

void ImmersiveStateMachine::ClampSettleDeadline(uint64_t now_ms,
                                                const ImmersiveTiming& timing) {
    // 结算截止比一整段结算期还远，说明时间倒退：从当前时刻重新起算。
    if (settle_until_ms_ != 0 && now_ms < settle_until_ms_ &&
        settle_until_ms_ - now_ms > timing.switch_settle_ms) {
        settle_until_ms_ = Deadline(now_ms, timing.switch_settle_ms);
    }
}

bool ImmersiveStateMachine::ResolveRestoreNeutral(const ImmersiveVerdict& verdict,
                                                  uint64_t now_ms,
                                                  const ImmersiveTiming& timing,
                                                  bool* neutral) {
    const bool restore =
        *neutral && (verdict.neutral_reasons &
                     NeutralReasonBit(ImmersiveNeutralReason::SessionRestore)) != 0;
    if (!restore) {
        restore_pending_ = false;
        restore_since_ms_ = 0;
        restore_exhausted_ = false;
        return false;
    }
    if (restore_exhausted_) {
        // 上限已耗尽：证据类型未改变前持续按负向处理，避免同一证据重新获得完整上限。
        *neutral = false;
        return false;
    }
    if (!restore_pending_ || now_ms < restore_since_ms_) {
        restore_pending_ = true;
        restore_since_ms_ = now_ms;
    }
    if (now_ms - restore_since_ms_ >= timing.session_restore_max_ms) {
        // 超过上限按负向处理：中性必须有界，避免永久抑制。
        restore_pending_ = false;
        restore_since_ms_ = 0;
        restore_exhausted_ = true;
        *neutral = false;
        return false;
    }
    return true;
}

bool ImmersiveStateMachine::ApplyNeutral(uint32_t neutral_reasons,
                                         uint64_t now_ms,
                                         const ImmersiveTiming& timing,
                                         bool restore,
                                         uint64_t* next_wake_ms) {
    if ((neutral_reasons & NeutralReasonBit(ImmersiveNeutralReason::SwitchSession)) != 0 &&
        timing.switch_settle_ms > 0) {
        settle_until_ms_ = Deadline(now_ms, timing.switch_settle_ms);
    }
    exit_pending_ = false;
    exit_since_ms_ = 0;
    last_evidence_ = ImmersiveEvidenceKind::Neutral;
    if (suppressed_ && next_wake_ms != nullptr) {
        const bool switch_session =
            (neutral_reasons & NeutralReasonBit(ImmersiveNeutralReason::SwitchSession)) != 0;
        uint64_t wake = 0;
        if ((switch_session || restore) && settle_until_ms_ > now_ms) {
            wake = settle_until_ms_;
        }
        if (restore) {
            const uint64_t restore_deadline =
                Deadline(restore_since_ms_, timing.session_restore_max_ms);
            if (wake == 0 || restore_deadline < wake) {
                wake = restore_deadline;
            }
        }
        *next_wake_ms = wake;
    }
    return suppressed_;
}

bool ImmersiveStateMachine::ApplyPositive(uint32_t reasons) {
    if (!suppressed_) {
        suppressed_ = true;
        reasons_ = reasons;
    }
    exit_pending_ = false;
    exit_since_ms_ = 0;
    settle_until_ms_ = 0;
    restore_pending_ = false;
    restore_since_ms_ = 0;
    restore_exhausted_ = false;
    last_evidence_ = ImmersiveEvidenceKind::Positive;
    return true;
}

bool ImmersiveStateMachine::ApplyNegative(uint64_t now_ms,
                                          const ImmersiveTiming& timing,
                                          uint64_t* next_wake_ms) {
    const bool was_negative = last_evidence_ == ImmersiveEvidenceKind::Negative;
    last_evidence_ = ImmersiveEvidenceKind::Negative;
    if (!suppressed_) {
        reasons_ = 0;
        exit_pending_ = false;
        exit_since_ms_ = 0;
        settle_until_ms_ = 0;
        return false;
    }
    if (!was_negative && timing.switch_settle_ms > 0) {
        // 正向或中性之后的首个负向：先走完整结算期，切换落点不立即计时。
        settle_until_ms_ = Deadline(now_ms, timing.switch_settle_ms);
    }
    if (timing.switch_settle_ms > 0 && settle_until_ms_ > now_ms) {
        exit_pending_ = false;
        exit_since_ms_ = 0;
        if (next_wake_ms != nullptr) {
            *next_wake_ms = settle_until_ms_;
        }
        return true;
    }
    settle_until_ms_ = 0;
    if (timing.exit_hold_ms == 0) {
        suppressed_ = false;
        reasons_ = 0;
        exit_pending_ = false;
        exit_since_ms_ = 0;
        return false;
    }
    if (!exit_pending_ || now_ms < exit_since_ms_) {
        // 首次负向或时间倒退都从当前时刻重新起算，避免无符号下溢与提前退出。
        exit_pending_ = true;
        exit_since_ms_ = now_ms;
    }
    const uint64_t elapsed = now_ms - exit_since_ms_;
    if (elapsed >= timing.exit_hold_ms) {
        suppressed_ = false;
        reasons_ = 0;
        exit_pending_ = false;
        exit_since_ms_ = 0;
        return false;
    }
    if (next_wake_ms != nullptr) {
        *next_wake_ms = Deadline(exit_since_ms_, timing.exit_hold_ms);
    }
    return true;
}

void ImmersiveStateMachine::RestartExitHold(uint64_t now_ms,
                                            const ImmersiveTiming& timing) {
    if (!suppressed_) {
        return;
    }
    if (timing.switch_settle_ms > 0) {
        settle_until_ms_ = Deadline(now_ms, timing.switch_settle_ms);
    }
    if (exit_pending_) {
        exit_since_ms_ = now_ms;
    }
    if (restore_pending_) {
        restore_since_ms_ = now_ms;
    }
}

void ImmersiveStateMachine::Reset() {
    suppressed_ = false;
    reasons_ = 0;
    last_evidence_ = ImmersiveEvidenceKind::Negative;
    exit_pending_ = false;
    exit_since_ms_ = 0;
    settle_until_ms_ = 0;
    restore_pending_ = false;
    restore_since_ms_ = 0;
    restore_exhausted_ = false;
}

}  // namespace gw
