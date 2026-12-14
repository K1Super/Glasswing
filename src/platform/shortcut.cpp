#include "platform/shortcut.h"

#include "platform/app_identity.h"
#include "platform/log.h"
#include "platform/win_util.h"

#include <shobjidl.h>
#include <shobjidl_core.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>

namespace gw {
namespace {

using Microsoft::WRL::ComPtr;

std::wstring ExtensionOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || (slash != std::wstring::npos && dot < slash)) {
        return {};
    }
    return LowerInvariant(path.substr(dot));
}

bool PathExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES;
}

bool IsDirectory(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::wstring ReadAumid(const std::wstring& path) {
    ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        !item) {
        return {};
    }
    PWSTR raw = nullptr;
    std::wstring aumid;
    if (SUCCEEDED(item->GetString(AppUserModelIdPropertyKey(), &raw)) && raw != nullptr) {
        aumid = raw;
        CoTaskMemFree(raw);
    }
    return aumid;
}

std::wstring ResolveShortcutTarget(const std::wstring& shortcut) {
    ComPtr<IShellLinkW> link;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&link))) ||
        !link) {
        return {};
    }
    ComPtr<IPersistFile> file;
    if (FAILED(link.As(&file)) || !file ||
        FAILED(file->Load(shortcut.c_str(), STGM_READ))) {
        return {};
    }
    wchar_t buffer[MAX_PATH * 2]{};
    if (FAILED(link->GetPath(buffer, static_cast<int>(std::size(buffer)), nullptr, 0))) {
        return {};
    }
    return buffer;
}

bool LaunchWithActivationManager(const std::wstring& aumid) {
    ComPtr<IApplicationActivationManager> manager;
    if (SUCCEEDED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr,
                                   CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&manager))) &&
        manager) {
        DWORD process_id = 0;
        if (SUCCEEDED(manager->ActivateApplication(aumid.c_str(), nullptr, AO_NONE,
                                                   &process_id))) {
            return true;
        }
    }
    const std::wstring moniker = L"shell:AppsFolder\\" + aumid;
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", L"explorer.exe", moniker.c_str(),
                                           nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

}  // namespace

bool DescribeLaunchPath(const std::wstring& path, LaunchEntry* out) {
    if (out == nullptr || path.empty() || !PathExists(path)) {
        return false;
    }
    const std::wstring extension = ExtensionOf(path);
    LaunchEntry entry;
    entry.target = CanonicalPath(path);
    entry.icon_source = entry.target;
    entry.name = FileStem(entry.target);

    if (IsDirectory(entry.target)) {
        entry.aumid.clear();
        entry.key = NormalizeAppKey({}, entry.target);
        if (entry.name.empty()) {
            entry.name = L"文件夹";
        }
    } else if (extension == L".lnk") {
        const std::wstring resolved = ResolveShortcutTarget(entry.target);
        entry.aumid = ReadAumid(entry.target);
        const std::wstring identity_path = resolved.empty() ? entry.target : resolved;
        entry.key = NormalizeAppKey(entry.aumid, identity_path);
        if (!resolved.empty()) {
            entry.exe = CanonicalPath(resolved);
        }
        // 快捷方式名称是用户为入口起的名字，优先于目标文件描述。
        if (entry.name.empty()) {
            entry.name = FileStem(identity_path);
        }
    } else if (extension == L".exe") {
        entry.aumid = ReadAumid(entry.target);
        entry.key = NormalizeAppKey(entry.aumid, entry.target);
        entry.exe = entry.target;
        const std::wstring description = FileDescription(entry.target);
        if (!description.empty()) {
            entry.name = description;
        }
    } else if (extension == L".url") {
        entry.key = L"url:" + LowerInvariant(entry.target);
    } else {
        return false;
    }
    if (entry.key.empty()) {
        return false;
    }
    if (entry.name.empty()) {
        entry.name = L"应用";
    }
    *out = std::move(entry);
    return true;
}

bool DescribeLaunchPaths(const std::vector<std::wstring>& paths,
                         std::vector<LaunchEntry>* out) {
    if (out == nullptr) {
        return false;
    }
    out->clear();
    for (const auto& path : paths) {
        LaunchEntry entry;
        if (DescribeLaunchPath(path, &entry)) {
            out->push_back(std::move(entry));
        }
    }
    return !out->empty();
}

bool LaunchEntryNow(const LaunchEntry& entry) {
    return LaunchPinnedTarget(entry.target, entry.aumid);
}

bool LaunchPinnedTarget(const std::wstring& target, const std::wstring& aumid) {
    if (!aumid.empty() && LaunchWithActivationManager(aumid)) {
        return true;
    }
    if (target.empty()) {
        return false;
    }
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr,
                                           SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        Log::Warn("启动失败: " + WideToUtf8(target));
        return false;
    }
    return true;
}

bool OpenPath(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr,
                                           SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

bool RevealPath(const std::wstring& path) {
    if (path.empty() || !PathExists(path)) {
        return false;
    }
    if (IsDirectory(path)) {
        return OpenPath(path);
    }
    const std::wstring arguments = L"/select,\"" + path + L"\"";
    const HINSTANCE result = ShellExecuteW(nullptr, L"open", L"explorer.exe",
                                           arguments.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

}  // namespace gw
