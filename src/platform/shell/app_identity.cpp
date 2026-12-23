#include "platform/shell/app_identity.h"

#include "base/win_util.h"

#include <windows.h>

#include <vector>

namespace gw {

const PROPERTYKEY& AppUserModelIdPropertyKey() {
    static const PROPERTYKEY key = {
        {0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
    return key;
}

std::wstring LowerInvariant(std::wstring value) {
    if (!value.empty()) {
        CharLowerBuffW(value.data(), static_cast<DWORD>(value.size()));
    }
    return value;
}

std::wstring CanonicalPath(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    wchar_t buffer[MAX_PATH * 4]{};
    DWORD length = GetFullPathNameW(path.c_str(), static_cast<DWORD>(std::size(buffer)),
                                    buffer, nullptr);
    std::wstring full = (length > 0 && length < std::size(buffer)) ? std::wstring(buffer, length)
                                                                   : path;
    wchar_t long_path[MAX_PATH * 4]{};
    length = GetLongPathNameW(full.c_str(), long_path, static_cast<DWORD>(std::size(long_path)));
    if (length > 0 && length < std::size(long_path)) {
        full.assign(long_path, length);
    }
    return full;
}

bool SameExecutablePath(const std::wstring& left, const std::wstring& right) {
    if (left.empty() || right.empty()) {
        return false;
    }
    return _wcsicmp(CanonicalPath(left).c_str(), CanonicalPath(right).c_str()) == 0;
}

std::wstring NormalizeAppKey(const std::wstring& aumid, const std::wstring& exe_path) {
    if (!aumid.empty()) {
        return L"aumid:" + LowerInvariant(aumid);
    }
    const std::wstring canonical = CanonicalPath(exe_path);
    if (canonical.empty()) {
        return {};
    }
    return L"path:" + LowerInvariant(canonical);
}

bool IsSharedHostExecutable(const std::wstring& exe_path) {
    if (exe_path.empty()) {
        return false;
    }
    const std::wstring stem = LowerInvariant(FileStem(exe_path));
    // 系统级多应用宿主：同一进程内运行多个彼此独立的界面
    static constexpr const wchar_t* kHosts[] = {
        L"applicationframehost", L"wwahost", L"runtimebroker", L"svchost"};
    for (const wchar_t* host : kHosts) {
        if (stem == host) {
            return true;
        }
    }
    return false;
}

bool SameAppIdentity(const std::wstring& left_aumid,
                     const std::wstring& left_exe,
                     const std::wstring& right_aumid,
                     const std::wstring& right_exe) {
    const bool has_left_exe = !left_exe.empty();
    const bool has_right_exe = !right_exe.empty();
    const bool exe_equal = has_left_exe && has_right_exe &&
                           _wcsicmp(left_exe.c_str(), right_exe.c_str()) == 0;
    if (exe_equal && !IsSharedHostExecutable(left_exe)) {
        // 桌面应用的可执行文件就是唯一身份：快捷方式 AUMID 与进程自设 AUMID
        // 不一致只是命名差异，仍是同一个应用
        return true;
    }
    if (!left_aumid.empty() && !right_aumid.empty()) {
        return _wcsicmp(left_aumid.c_str(), right_aumid.c_str()) == 0;
    }
    // 宿主进程且只有一侧带 AUMID，或证据不完整：不合并，宁可多一条
    return false;
}

namespace {

// Steam 客户端主界面由内嵌浏览器宿主进程承载：
// <安装根>\bin\cef\cef.win*\steamwebhelper.exe
bool IsSteamHelperExecutable(const std::wstring& exe_path) {
    return _wcsicmp(FileStem(exe_path).c_str(), L"steamwebhelper") == 0;
}

// 从辅助进程逐级向上查找客户端本体：不写死 cef 目录层级，
// 兼容 32/64 位宿主目录与 Steam 的目录布局调整。
std::wstring FindSteamClientExecutable(const std::wstring& helper_path) {
    constexpr int kMaxParentDepth = 8;
    std::wstring directory = helper_path;
    for (int depth = 0; depth < kMaxParentDepth; ++depth) {
        const size_t slash = directory.find_last_of(L"\\/");
        if (slash == std::wstring::npos) {
            break;
        }
        directory.erase(slash);
        const std::wstring candidate = directory + L"\\steam.exe";
        const DWORD attributes = GetFileAttributesW(candidate.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0) {
            return candidate;
        }
    }
    return {};
}

}  // namespace

bool NormalizeWindowIdentity(std::wstring* exe_path, std::wstring* aumid) {
    if (exe_path == nullptr || !IsSteamHelperExecutable(*exe_path)) {
        return false;
    }
    const std::wstring client = FindSteamClientExecutable(*exe_path);
    if (client.empty()) {
        // 找不客户端本体时保持辅助进程身份，宁可多一条也不猜错应用
        return false;
    }
    *exe_path = client;
    if (aumid != nullptr) {
        aumid->clear();
    }
    return true;
}

std::wstring FileStem(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    std::wstring name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    const size_t dot = name.find_last_of(L'.');
    if (dot != std::wstring::npos && dot > 0) {
        name.erase(dot);
    }
    return name;
}

std::wstring FileDescription(const std::wstring& path) {
    if (path.empty()) {
        return {};
    }
    DWORD handle = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &handle);
    if (size == 0) {
        return {};
    }
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) {
        return {};
    }
    struct Translation {
        WORD language;
        WORD code_page;
    };
    Translation* translations = nullptr;
    UINT translation_size = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation",
                        reinterpret_cast<void**>(&translations), &translation_size) ||
        translations == nullptr || translation_size < sizeof(Translation)) {
        return {};
    }
    for (UINT offset = 0; offset + sizeof(Translation) <= translation_size;
         offset += sizeof(Translation)) {
        wchar_t query[128]{};
        swprintf_s(query,
                   L"\\StringFileInfo\\%04x%04x\\FileDescription",
                   translations[offset / sizeof(Translation)].language,
                   translations[offset / sizeof(Translation)].code_page);
        wchar_t* description = nullptr;
        UINT length = 0;
        if (VerQueryValueW(data.data(), query, reinterpret_cast<void**>(&description), &length) &&
            description != nullptr && length > 1) {
            return std::wstring(description, length - 1);
        }
    }
    return {};
}

}  // namespace gw
