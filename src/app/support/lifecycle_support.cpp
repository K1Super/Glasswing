#include "app/support/lifecycle_support.h"

#include "base/window_classes.h"
#include "platform/shell/app_identity.h"

#include <shellapi.h>

#include <algorithm>
#include <cstdlib>
#include <wchar.h>

namespace gw::app_support {

unsigned RemainingMs(uint64_t deadline) {
    const uint64_t now = GetTickCount64();
    return now >= deadline ? 0u : static_cast<unsigned>(deadline - now);
}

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

}  // namespace gw::app_support
