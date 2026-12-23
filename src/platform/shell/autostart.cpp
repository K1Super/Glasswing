#include "platform/shell/autostart.h"

#include "base/log.h"

#include <windows.h>

#include <cwchar>
#include <string>
#include <vector>

namespace gw {
namespace autostart {
namespace {

constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupApprovedKey[] =
    L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
constexpr wchar_t kValueName[] = L"Glasswing";

std::wstring ExecutablePath() {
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
        buffer.resize(buffer.size() * 2);
    }
}

// 启动项命令一律写入带引号的完整路径；读取旧记录时兼容未加引号的写法。
std::wstring CommandPath(const std::wstring& command) {
    const size_t first = command.find_first_not_of(L" \t");
    if (first == std::wstring::npos) {
        return {};
    }
    if (command[first] == L'"') {
        const size_t closing = command.find(L'"', first + 1);
        if (closing == std::wstring::npos) {
            return {};
        }
        return command.substr(first + 1, closing - first - 1);
    }
    const size_t end = command.find_first_of(L" \t", first);
    return command.substr(first, end == std::wstring::npos ? std::wstring::npos : end - first);
}

bool ReadRunCommand(std::wstring* command) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD bytes = 0;
    LONG status = RegQueryValueExW(key, kValueName, nullptr, &type, nullptr, &bytes);
    if (status != ERROR_SUCCESS || (type != REG_SZ && type != REG_EXPAND_SZ) ||
        bytes < sizeof(wchar_t)) {
        RegCloseKey(key);
        return false;
    }
    std::wstring value(bytes / sizeof(wchar_t), L'\0');
    status = RegQueryValueExW(key, kValueName, nullptr, &type,
                              reinterpret_cast<BYTE*>(value.data()), &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        return false;
    }
    value.resize(wcsnlen(value.c_str(), value.size()));
    *command = value;
    return true;
}

// 任务管理器的“启动”页把禁用记录独立保存在 StartupApproved 下：
// 只写 Run 项而不清掉这条记录，开关看似打开却不会真正随登录启动。
void ClearStartupApproved() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStartupApprovedKey, 0, KEY_SET_VALUE, &key) !=
        ERROR_SUCCESS) {
        return;
    }
    RegDeleteValueW(key, kValueName);
    RegCloseKey(key);
}

bool StartupApprovedDisabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kStartupApprovedKey, 0, KEY_QUERY_VALUE, &key) !=
        ERROR_SUCCESS) {
        return false;
    }
    BYTE data[64]{};
    DWORD bytes = static_cast<DWORD>(sizeof(data));
    const LONG status = RegQueryValueExW(key, kValueName, nullptr, nullptr, data, &bytes);
    RegCloseKey(key);
    if (status != ERROR_SUCCESS || bytes == 0) {
        return false;
    }
    // 记录首字节的最低位标记禁用；启用与禁用两种长度格式都遵循该位。
    return (data[0] & 1) != 0;
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return CompareStringOrdinal(left.c_str(), -1, right.c_str(), -1, TRUE) == CSTR_EQUAL;
}

}  // namespace

bool IsEnabled() {
    std::wstring command;
    if (!ReadRunCommand(&command)) {
        return false;
    }
    const std::wstring registered = CommandPath(command);
    const std::wstring self = ExecutablePath();
    if (registered.empty() || self.empty() || !SamePath(registered, self)) {
        return false;
    }
    return !StartupApprovedDisabled();
}

bool SetEnabled(bool enabled) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRunKey, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        Log::Error("开机自启注册表不可写");
        return false;
    }
    LONG status = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring path = ExecutablePath();
        if (path.empty()) {
            RegCloseKey(key);
            Log::Error("开机自启无法解析可执行文件路径");
            return false;
        }
        const std::wstring command = L"\"" + path + L"\"";
        status = RegSetValueExW(key, kValueName, 0, REG_SZ,
                                reinterpret_cast<const BYTE*>(command.c_str()),
                                static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        status = RegDeleteValueW(key, kValueName);
        if (status == ERROR_FILE_NOT_FOUND) {
            status = ERROR_SUCCESS;
        }
    }
    RegCloseKey(key);
    if (status != ERROR_SUCCESS) {
        Log::Error("开机自启写入失败 error=" + std::to_string(status));
        return false;
    }
    ClearStartupApproved();
    Log::Info(enabled ? "已开启开机自启" : "已关闭开机自启");
    return true;
}

}  // namespace autostart
}  // namespace gw
