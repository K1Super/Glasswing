#include "platform/immersive/immersive_facts.h"

#include "base/win_util.h"
#include "platform/capture/screenshot_index.h"
#include "platform/desktop/window_state.h"
#include "platform/immersive/immersive_classifier.h"

#include <dwmapi.h>
#include <shellapi.h>
#include <windows.h>

#include <array>
#include <string>
#include <vector>

namespace gw {
namespace {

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

bool IsSwitchModifierHeld() {
    const auto pressed = [](int key) { return (GetAsyncKeyState(key) & 0x8000) != 0; };
    return pressed(VK_MENU) || pressed(VK_LWIN) || pressed(VK_RWIN);
}

bool HasVisibleFrame(HWND window) {
    RECT bounds{};
    bool has_bounds = false;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds,
                                        sizeof(bounds)))) {
        has_bounds = true;
    } else if (GetWindowRect(window, &bounds) != FALSE) {
        has_bounds = true;
    }
    return has_bounds && bounds.right > bounds.left && bounds.bottom > bounds.top &&
           MonitorFromWindow(window, MONITOR_DEFAULTTONULL) != nullptr;
}

// 覆盖层必须真实可见、未 cloak、具有有效外框，并且取得前台归属或切换修饰键按下：
// 仅按类名判断会被长期存在的同类宿主（系统浮层）误判为切换会话。
bool IsOverlayCandidate(HWND window, HWND foreground, bool switch_modifier_held) {
    SwitchOverlayFacts facts;
    facts.valid = window != nullptr && IsWindow(window) != FALSE;
    if (!facts.valid) {
        return false;
    }
    facts.visible = IsWindowVisible(window) != FALSE;
    facts.cloaked = IsWindowCloaked(window);
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    facts.own_process = process_id != 0 && process_id == GetCurrentProcessId();
    facts.has_frame = HasVisibleFrame(window);
    facts.is_foreground = window == foreground;
    return AcceptSwitchOverlay(facts, switch_modifier_held);
}

}  // namespace

WindowSurfaceFacts ReadSurfaceFacts(HWND window) {
    WindowSurfaceFacts facts;
    if (window == nullptr || IsWindow(window) == FALSE) {
        return facts;
    }
    facts.valid = true;
    facts.visible = IsWindowVisible(window) != FALSE;
    facts.minimized = IsIconic(window) != FALSE;
    facts.maximized = IsZoomed(window) != FALSE;
    facts.cloaked = IsWindowCloaked(window);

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

CollectedEvidence CollectImmersiveEvidence() {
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
            for (int i = 1; i < kForegroundLayerCount; ++i) {
                const HWND owner = GetWindow(current, GW_OWNER);
                if (owner == nullptr) {
                    break;
                }
                facts.owners[static_cast<size_t>(i - 1)] = ReadSurfaceFacts(owner);
                facts.owner_count = i;
                collected.candidates[static_cast<size_t>(collected.candidate_count)] = owner;
                ++collected.candidate_count;
                current = owner;
            }
        }
    }
    return collected;
}

bool SwitchOverlayTracker::Refresh(HWND foreground, bool evidence_would_be_positive) {
    const bool modifier = IsSwitchModifierHeld();
    bool visible = false;
    for (Entry& entry : entries_) {
        if (entry.hwnd == nullptr) {
            continue;
        }
        const bool window_alive = IsWindow(entry.hwnd) != FALSE;
        DWORD process_id = 0;
        if (window_alive) {
            GetWindowThreadProcessId(entry.hwnd, &process_id);
        }
        // 句柄回收后可能指向其他进程窗口，进程标识变化即丢弃缓存。
        if (!SwitchOverlayCacheUsable(window_alive, entry.process_id, process_id)) {
            entry.hwnd = nullptr;
            entry.process_id = 0;
            continue;
        }
        if (IsOverlayCandidate(entry.hwnd, foreground, modifier)) {
            visible = true;
        }
    }
    if (visible) {
        return true;
    }

    // 同类宿主可能长期存在但不可见，会遮蔽后出现的切换器；
    // 仅在存在风险时重扫，正常全屏会话保持零枚举。
    if (!ShouldRescanSwitchOverlay(modifier, evidence_would_be_positive)) {
        return false;
    }
    const std::span<const std::wstring_view> classes = SwitchOverlayClasses();
    for (size_t i = 0; i < entries_.size() && i < classes.size(); ++i) {
        const std::vector<HWND> candidates = FindTopLevelWindowsByClass(classes[i]);
        for (const HWND candidate : candidates) {
            if (!IsOverlayCandidate(candidate, foreground, modifier)) {
                continue;
            }
            DWORD process_id = 0;
            GetWindowThreadProcessId(candidate, &process_id);
            entries_[i].hwnd = candidate;
            entries_[i].process_id = process_id;
            visible = true;
            break;
        }
    }
    return visible;
}

int SwitchOverlayTracker::handles(std::array<HWND, kSwitchOverlayClassCount>* out) const {
    if (out == nullptr) {
        return 0;
    }
    out->fill(nullptr);
    int count = 0;
    for (const Entry& entry : entries_) {
        if (entry.hwnd != nullptr && IsWindow(entry.hwnd) != FALSE) {
            (*out)[static_cast<size_t>(count)] = entry.hwnd;
            ++count;
        }
    }
    return count;
}

void SwitchOverlayTracker::Reset() {
    entries_.fill(Entry{});
}

}  // namespace gw
