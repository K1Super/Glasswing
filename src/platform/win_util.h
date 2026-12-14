#pragma once

#include <windows.h>

#include <string>
#include <string_view>
#include <vector>

namespace gw {

std::wstring GetModuleDirectory();
std::wstring GetLocalAppDataDir();
std::wstring PathJoin(const std::wstring& base, const std::wstring& name);

std::vector<HWND> FindTopLevelWindowsByClass(std::wstring_view class_name);
std::wstring GetWindowClassName(HWND hwnd);
// 外壳辅助窗口类名：托盘提示气泡、弹出菜单、输入法、桌面与任务切换器等。
// 这些窗口不代表任务栏条目，窗口枚举与全局事件订阅必须统一忽略
bool IsShellUiWindowClass(const std::wstring& class_name);
HWND FindWindowByClass(const wchar_t* class_name);

unsigned GetSystemDpi();
RECT GetPrimaryMonitorRect();
HMONITOR MonitorAtPoint(POINT point);
RECT GetMonitorRect(HMONITOR monitor);
unsigned GetMonitorDpi(HMONITOR monitor);
std::vector<HMONITOR> EnumerateMonitors();
std::wstring FormatHResult(HRESULT hr);

std::string WideToUtf8(const std::wstring& value);
std::wstring Utf8ToWide(const std::string& value);

bool EnsureDirectory(const std::wstring& path);

// 自动隐藏任务栏仍会从屏幕边缘浮出；悬浮界面需要预留该边缘厚度。
struct AutoHideTaskbar {
    bool enabled{false};
    UINT edge{0};
    int thickness{0};
    RECT rect{};
};
AutoHideTaskbar GetAutoHideTaskbar();

// 系统辅助功能状态：动效开关、透明效果、高对比度。
bool AnimationsEnabled();
bool TransparencyEnabled();
bool HighContrastEnabled();

}  // namespace gw
