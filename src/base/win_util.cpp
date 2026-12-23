#include "base/win_util.h"

#include <shellscalingapi.h>
#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>
#include <filesystem>
#include <format>
#include <iterator>

namespace gw {
namespace {

struct EnumClassContext {
    std::wstring_view class_name;
    std::vector<HWND> windows;
};

BOOL CALLBACK EnumMonitorProc(HMONITOR monitor, HDC, LPRECT, LPARAM lparam) {
    auto* monitors = reinterpret_cast<std::vector<HMONITOR>*>(lparam);
    if (monitors != nullptr && monitor != nullptr) {
        monitors->push_back(monitor);
    }
    return TRUE;
}

BOOL CALLBACK EnumClassProc(HWND hwnd, LPARAM lparam) {
    auto* context = reinterpret_cast<EnumClassContext*>(lparam);
    wchar_t buffer[256]{};
    const int length = GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)));
    if (length > 0) {
        const std::wstring_view name(buffer, static_cast<size_t>(length));
        if (_wcsicmp(name.data(), std::wstring(context->class_name).c_str()) == 0) {
            context->windows.push_back(hwnd);
        }
    }
    return TRUE;
}

}  // namespace

std::wstring GetModuleDirectory() {
    std::vector<wchar_t> buffer(MAX_PATH);
    for (;;) {
        const DWORD length =
            GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) {
            return L".";
        }
        if (length < buffer.size() - 1) {
            std::wstring path(buffer.data(), length);
            const size_t pos = path.find_last_of(L"\\/");
            return pos == std::wstring::npos ? L"." : path.substr(0, pos);
        }
        buffer.resize(buffer.size() * 2);
    }
}

bool IsShellUiWindowClass(const std::wstring& class_name) {
    return class_name == L"Shell_TrayWnd" || class_name == L"Shell_SecondaryTrayWnd" ||
           class_name == L"Progman" || class_name == L"WorkerW" ||
           class_name == L"Windows.UI.Core.CoreWindow" || class_name == L"MSCTFIME UI" ||
           class_name == L"IME" || class_name == L"Default IME" ||
           class_name == L"tooltips_class32" || class_name == L"#32768" ||
           class_name == L"TaskListThumbnailWnd" || class_name == L"TaskListOverlayWnd" ||
           class_name == L"ForegroundStaging" || class_name == L"MultitaskingViewFrame" ||
           class_name == L"XamlExplorerHostIslandWindow" ||
           class_name == L"TopLevelWindowForOverflowXamlIsland" ||
           class_name == L"Shell_InputSwitchTopLevelWindow";
}

std::wstring GetLocalAppDataDir() {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw)) &&
        raw != nullptr) {
        std::wstring result(raw);
        CoTaskMemFree(raw);
        return result;
    }
    wchar_t buffer[MAX_PATH]{};
    const DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer, MAX_PATH);
    if (length > 0) {
        return std::wstring(buffer, length);
    }
    return L".";
}

std::wstring PathJoin(const std::wstring& base, const std::wstring& name) {
    if (base.empty()) {
        return name;
    }
    if (name.empty()) {
        return base;
    }
    const wchar_t last = base.back();
    if (last == L'\\' || last == L'/') {
        return base + name;
    }
    return base + L"\\" + name;
}

std::vector<HWND> FindTopLevelWindowsByClass(std::wstring_view class_name) {
    EnumClassContext context{class_name, {}};
    EnumWindows(EnumClassProc, reinterpret_cast<LPARAM>(&context));
    return context.windows;
}

std::wstring GetWindowClassName(HWND hwnd) {
    wchar_t buffer[256]{};
    const int length = GetClassNameW(hwnd, buffer, static_cast<int>(std::size(buffer)));
    return length > 0 ? std::wstring(buffer, static_cast<size_t>(length)) : std::wstring();
}

HWND FindWindowByClass(const wchar_t* class_name) {
    return FindWindowW(class_name, nullptr);
}

unsigned GetSystemDpi() {
    const UINT dpi = GetDpiForSystem();
    if (dpi != 0) {
        return dpi;
    }
    HDC dc = GetDC(nullptr);
    const int fallback = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc) {
        ReleaseDC(nullptr, dc);
    }
    return fallback > 0 ? static_cast<unsigned>(fallback) : 96u;
}

RECT GetPrimaryMonitorRect() {
    const POINT origin{0, 0};
    HMONITOR monitor = MonitorFromPoint(origin, MONITOR_DEFAULTTOPRIMARY);
    return GetMonitorRect(monitor);
}

HMONITOR MonitorAtPoint(POINT point) {
    return MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
}

RECT GetMonitorRect(HMONITOR monitor) {
    MONITORINFO info{};
    info.cbSize = sizeof(info);
    if (monitor != nullptr && GetMonitorInfoW(monitor, &info)) {
        return info.rcMonitor;
    }
    RECT fallback{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &fallback, 0);
    return fallback;
}

unsigned GetMonitorDpi(HMONITOR monitor) {
    if (monitor != nullptr) {
        UINT dpi_x = 96;
        UINT dpi_y = 96;
        if (SUCCEEDED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y)) &&
            dpi_x != 0) {
            return dpi_x;
        }
    }
    return GetSystemDpi();
}

std::vector<HMONITOR> EnumerateMonitors() {
    std::vector<HMONITOR> monitors;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorProc, reinterpret_cast<LPARAM>(&monitors));
    return monitors;
}

std::wstring FormatHResult(HRESULT hr) {
    return std::format(L"0x{:08X}", static_cast<unsigned>(hr));
}

std::string WideToUtf8(const std::wstring& value) {
    if (value.empty()) {
        return {};
    }
    const int length = WideCharToMultiByte(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    if (length <= 0) {
        return {};
    }
    std::string result(static_cast<size_t>(length), '\0');
    WideCharToMultiByte(CP_UTF8,
                        0,
                        value.data(),
                        static_cast<int>(value.size()),
                        result.data(),
                        length,
                        nullptr,
                        nullptr);
    return result;
}

std::wstring Utf8ToWide(const std::string& value) {
    if (value.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(
        CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8,
                        0,
                        value.data(),
                        static_cast<int>(value.size()),
                        result.data(),
                        length);
    return result;
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    std::error_code ec;
    const bool created = std::filesystem::create_directories(path, ec);
    return created || std::filesystem::exists(path);
}

AutoHideTaskbar GetAutoHideTaskbar() {
    AutoHideTaskbar result;
    APPBARDATA state{};
    state.cbSize = sizeof(state);
    if (SHAppBarMessage(ABM_GETSTATE, &state) == 0 ||
        (state.lParam & ABS_AUTOHIDE) == 0) {
        return result;
    }
    APPBARDATA position{};
    position.cbSize = sizeof(position);
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &position) == 0) {
        return result;
    }
    result.enabled = true;
    result.edge = position.uEdge;
    result.rect = position.rc;
    if (position.uEdge == ABE_TOP || position.uEdge == ABE_BOTTOM) {
        result.thickness = position.rc.bottom - position.rc.top;
    } else {
        result.thickness = position.rc.right - position.rc.left;
    }
    return result;
}

bool AnimationsEnabled() {    BOOL enabled = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0)) {
        return enabled != FALSE;
    }
    return true;
}

bool TransparencyEnabled() {
    DWORD enabled = 1;
    DWORD size = sizeof(enabled);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
        L"EnableTransparency",
        RRF_RT_REG_DWORD,
        nullptr,
        &enabled,
        &size);
    return status != ERROR_SUCCESS || enabled != 0;
}

bool HighContrastEnabled() {
    HIGHCONTRASTW contrast{};
    contrast.cbSize = sizeof(contrast);
    if (SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0)) {
        return (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
    }
    return false;
}

}  // namespace gw
