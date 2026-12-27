#include "platform/shell/shortcut.h"

#include "platform/runtime/async_job.h"
#include "platform/shell/app_identity.h"
#include "base/i18n/strings.h"
#include "base/log.h"
#include "base/win_util.h"

#include <shobjidl.h>
#include <shobjidl_core.h>
#include <shellapi.h>
#include <wrl/client.h>

#include <objbase.h>

#include <algorithm>
#include <cwctype>
#include <memory>
#include <new>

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
    return OpenPath(moniker);
}

enum class ShellAction { Open, Reveal };

struct ShellRequest {
    std::wstring path;
    ShellAction action{ShellAction::Open};
};

void RunShellAction(const ShellRequest& request) noexcept {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    try {
        if (request.action == ShellAction::Open) {
            OpenPath(request.path);
        } else {
            RevealPath(request.path);
        }
    } catch (...) {
        Log::Error("外壳动作出现未知异常");
    }
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
}

// 外壳动作共用一条串行工作线程：线程生命周期由 AsyncJob/WorkerThread 托管，
// 不再为每次点击创建并分离线程。
AsyncJob& ShellActionJob() {
    static AsyncJob job;
    return job;
}

bool SubmitShellAction(std::wstring path, ShellAction action) {
    if (path.empty()) {
        return false;
    }
    try {
        ShellRequest request{std::move(path), action};
        return ShellActionJob().SubmitCommand(
            [request = std::move(request)]() { RunShellAction(request); });
    } catch (...) {
        return false;
    }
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
            entry.name = i18n::Text(i18n::StringId::FolderFallback);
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
        entry.name = i18n::Text(i18n::StringId::AppFallbackName);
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
    return OpenPath(target);
}

bool OpenPath(const std::wstring& path) {
    if (path.empty()) {
        return false;
    }
    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    // ASYNCOK：DDE 会话与目标应用初始化交给外壳，调用方立即返回；
    // NO_UI：关联缺失时不弹系统错误框，避免后台线程被对话框卡住
    info.fMask = SEE_MASK_ASYNCOK | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"open";
    info.lpFile = path.c_str();
    info.nShow = SW_SHOWNORMAL;
    if (ShellExecuteExW(&info) == FALSE) {
        Log::Warn("打开失败: " + WideToUtf8(path));
        return false;
    }
    return true;
}

bool RevealPath(const std::wstring& path) {
    if (path.empty() || !PathExists(path)) {
        return false;
    }
    if (IsDirectory(path)) {
        return OpenPath(path);
    }
    // 直接拉起 explorer 的 /select 参数：进程创建即返回，不等待 DDE 与目标窗口初始化
    std::wstring command = L"explorer.exe /select,\"" + path + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr,
                       &startup, &process) == FALSE) {
        Log::Warn("定位失败: " + WideToUtf8(path));
        return false;
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool OpenPathAsync(std::wstring path) {
    return SubmitShellAction(std::move(path), ShellAction::Open);
}

bool RevealPathAsync(std::wstring path) {
    return SubmitShellAction(std::move(path), ShellAction::Reveal);
}

}  // namespace gw
