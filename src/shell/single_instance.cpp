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

}  // namespace

SingleInstanceState AcquireSingleInstance(HANDLE* mutex) {
    if (mutex == nullptr) {
        return SingleInstanceState::Failed;
    }
    const std::wstring sid = CurrentUserSid();
    const std::wstring name =
        sid.empty() ? std::wstring(L"Global\\Glasswing.Instance.v1")
                    : std::wstring(L"Global\\Glasswing.Instance.v1.") + sid;
    *mutex = CreateMutexW(nullptr, FALSE, name.c_str());
    if (*mutex == nullptr) {
        return SingleInstanceState::Failed;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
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
