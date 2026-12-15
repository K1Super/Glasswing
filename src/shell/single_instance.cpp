#include "shell/single_instance.h"

#include "app/messages.h"
#include "ui/core/theme.h"

#include <sddl.h>
#include <securitybaseapi.h>

#include <chrono>
#include <thread>
#include <vector>

namespace gw {
namespace {

std::wstring CurrentUserSid() {
    HANDLE token = nullptr;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token) == FALSE) {
        return {};
    }
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::wstring result;
    if (size > 0) {
        std::vector<BYTE> buffer(size);
        if (GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
            const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
            LPWSTR sid = nullptr;
            if (ConvertSidToStringSidW(user->User.Sid, &sid) && sid != nullptr) {
                result.assign(sid);
                LocalFree(sid);
            }
        }
    }
    CloseHandle(token);
    return result;
}

bool CreateInstanceMutex(const std::wstring& name, const std::wstring& sid, HANDLE* out,
                         bool* existed) {
    *out = nullptr;
    *existed = false;
    // 显式安全描述符：只授予 SYSTEM 与当前用户，避免同机其他账户抢占或操纵实例状态。
    SECURITY_ATTRIBUTES attributes{};
    attributes.nLength = sizeof(attributes);
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    std::wstring sddl = L"D:P(A;;GA;;;SY)";
    if (!sid.empty()) {
        sddl += L"(A;;GA;;;" + sid + L")";
    }
    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1,
                                                             &descriptor, nullptr) &&
        descriptor != nullptr) {
        attributes.lpSecurityDescriptor = descriptor;
    }
    *out = CreateMutexW(descriptor != nullptr ? &attributes : nullptr, FALSE, name.c_str());
    *existed = GetLastError() == ERROR_ALREADY_EXISTS;
    if (descriptor != nullptr) {
        LocalFree(descriptor);
    }
    return *out != nullptr;
}

}  // namespace

SingleInstanceState AcquireSingleInstance(HANDLE* mutex) {
    if (mutex == nullptr) {
        return SingleInstanceState::Failed;
    }
    *mutex = nullptr;
    const std::wstring sid = CurrentUserSid();
    // Local 命名空间：标准用户无需全局权限，也天然按登录会话隔离。
    const std::wstring name =
        sid.empty() ? std::wstring(L"Local\\Glasswing.Instance.v2")
                    : std::wstring(L"Local\\Glasswing.Instance.v2.") + sid;
    bool existed = false;
    if (!CreateInstanceMutex(name, sid, mutex, &existed)) {
        // 创建失败不再阻断启动：调用方以独立模式继续运行
        return SingleInstanceState::Unavailable;
    }
    if (existed) {
        CloseHandle(*mutex);
        *mutex = nullptr;
        return SingleInstanceState::AlreadyRunning;
    }
    return SingleInstanceState::Acquired;
}

bool NotifyExistingInstance(UINT message) {
    for (int attempt = 0; attempt < 20; ++attempt) {
        HWND host = FindWindowW(kHostClass, nullptr);
        if (host != nullptr) {
            PostMessageW(host, message, 0, 0);
            return true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }
    return false;
}

}  // namespace gw
