#include "platform/immersive/immersive_classifier.h"

#include <algorithm>
#include <cmath>
#include <string_view>

namespace gw {
namespace {

// 系统通知状态数值：纯逻辑层不引用窗口头文件，保持与系统枚举一致。
constexpr uint32_t kQunsNotPresent = 1;
constexpr uint32_t kQunsRunningD3dFullScreen = 3;
constexpr uint32_t kQunsPresentationMode = 4;

constexpr int kMonitorCoverTolerancePx = 2;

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

bool CoversAtLeast(const ScreenRect& frame, const ScreenRect& monitor, double fraction) {
    if (fraction < 0.0 || fraction > 1.0) {
        return false;
    }
    return IntersectionContainsFraction(frame, monitor, fraction);
}

ImmersiveVerdict EvaluateImmersive(const ImmersiveEvidence& evidence) {
    ImmersiveVerdict verdict;
    const bool quns_ok = evidence.quns_query_ok;
    const uint32_t quns = evidence.notification_state;
    const bool session_unavailable = quns_ok && quns == kQunsNotPresent;
    verdict.session_unavailable = session_unavailable;
    if (session_unavailable) {
        // 锁屏/屏保/会话切换期间事实不可信，不产生正向或负向判定。
        return verdict;
    }

    bool task_switcher = false;
    if (evidence.foreground.known) {
        task_switcher = evidence.foreground.primary.task_switcher;
        const int count = std::clamp(evidence.foreground.owner_count, 0, 4);
        for (int i = 0; i < count && !task_switcher; ++i) {
            task_switcher = evidence.foreground.owners[static_cast<size_t>(i)].task_switcher;
        }
    }
    verdict.transient_shell_session = task_switcher;
    if (task_switcher) {
        // 切换器只改变视图，全屏会话本身没有结束：交给状态机保持原态。
        return verdict;
    }

    const bool target_valid =
        evidence.target_valid && evidence.target_monitor.right > evidence.target_monitor.left &&
        evidence.target_monitor.bottom > evidence.target_monitor.top;
    bool foreground_fullscreen = false;
    if (target_valid && evidence.foreground.known) {
        const ForegroundFacts& foreground = evidence.foreground;
        if (SurfaceEligible(foreground.primary) &&
            SurfaceCoversMonitor(foreground.primary, evidence.target_monitor)) {
            foreground_fullscreen = true;
        }
        if (!foreground_fullscreen) {
            const int count = std::clamp(foreground.owner_count, 0, 4);
            for (int i = 0; i < count; ++i) {
                const WindowSurfaceFacts& owner = foreground.owners[static_cast<size_t>(i)];
                if (SurfaceEligible(owner) &&
                    SurfaceCoversMonitor(owner, evidence.target_monitor)) {
                    foreground_fullscreen = true;
                    break;
                }
            }
        }
    }
    verdict.foreground_fullscreen = foreground_fullscreen;

    const bool presentation = quns_ok && quns == kQunsPresentationMode;
    bool d3d = false;
    if (quns_ok && quns == kQunsRunningD3dFullScreen && target_valid &&
        evidence.foreground.known && evidence.foreground.on_target_monitor) {
        const WindowSurfaceFacts& primary = evidence.foreground.primary;
        const bool standard_decorated = primary.has_caption && primary.resizable_frame;
        d3d = SurfaceEligible(primary) && !standard_decorated &&
              !(primary.maximized && primary.resizable_frame) &&
              CoversAtLeastThreshold(primary.frame, evidence.target_monitor);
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
    verdict.reasons = reasons;
    verdict.raw_suppressed = foreground_fullscreen || presentation || d3d;
    verdict.session_occluding = foreground_fullscreen || d3d;
    return verdict;
}

bool ImmersiveStateMachine::Update(const ImmersiveVerdict& verdict,
                                   uint64_t now_ms,
                                   uint64_t exit_hold_ms,
                                   uint64_t* next_wake_ms) {
    if (next_wake_ms != nullptr) {
        *next_wake_ms = 0;
    }
    if (verdict.session_unavailable || verdict.transient_shell_session) {
        // 不可判定期间不改变抑制态与原因位，但清除退出保持，等待下一次有效证据重新起算。
        exit_pending_ = false;
        exit_since_ms_ = 0;
        return suppressed_;
    }
    if (verdict.raw_suppressed) {
        if (!suppressed_) {
            suppressed_ = true;
            reasons_ = verdict.reasons;
        }
        exit_pending_ = false;
        exit_since_ms_ = 0;
        return true;
    }
    if (!suppressed_) {
        reasons_ = 0;
        exit_pending_ = false;
        exit_since_ms_ = 0;
        return false;
    }
    if (exit_hold_ms == 0) {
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
    if (elapsed >= exit_hold_ms) {
        suppressed_ = false;
        reasons_ = 0;
        exit_pending_ = false;
        exit_since_ms_ = 0;
        return false;
    }
    if (next_wake_ms != nullptr) {
        *next_wake_ms = exit_since_ms_ + exit_hold_ms;
    }
    return true;
}

void ImmersiveStateMachine::RestartExitHold(uint64_t now_ms) {
    if (!suppressed_ || !exit_pending_) {
        return;
    }
    exit_since_ms_ = now_ms;
}

void ImmersiveStateMachine::Reset() {
    suppressed_ = false;
    reasons_ = 0;
    exit_pending_ = false;
    exit_since_ms_ = 0;
}

}  // namespace gw
