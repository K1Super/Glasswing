#include "platform/storage/crash_marker.h"

#include "base/log.h"

#include <windows.h>

#include <cstdio>
#include <vector>

namespace gw {
namespace {

// 标记内容只用于诊断，不参与恢复判定；判定只看文件是否存在
std::string MarkerPayload(std::uint64_t pid) {
    char buffer[64]{};
    std::snprintf(buffer, sizeof(buffer), "pid=%llu",
                  static_cast<unsigned long long>(pid));
    return buffer;
}

}  // namespace

bool ConsumeCrashMarker(const std::wstring& path, CrashMarkerState* state) {
    if (state != nullptr) {
        state->recovered_from_crash = false;
    }
    const DWORD attributes = GetFileAttributesW(path.c_str());
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        // 不存在是正常首次启动；权限或设备错误同样不猜测为崩溃
        return false;
    }
    if (state != nullptr) {
        state->recovered_from_crash = true;
    }
    if (DeleteFileW(path.c_str()) == FALSE) {
        Log::Warn("崩溃标记删除失败，修复路径本次仍会执行");
    }
    return true;
}

bool WriteCrashMarker(const std::wstring& path, std::uint64_t pid) {
    const std::string payload = MarkerPayload(pid);
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        Log::Warn("运行标记写入失败，异常退出自愈本次不可用");
        return false;
    }
    DWORD written = 0;
    const BOOL ok = WriteFile(file, payload.data(), static_cast<DWORD>(payload.size()),
                              &written, nullptr);
    CloseHandle(file);
    return ok != FALSE && written == payload.size();
}

bool RemoveCrashMarker(const std::wstring& path) {
    if (DeleteFileW(path.c_str()) != FALSE) {
        return true;
    }
    const DWORD error = GetLastError();
    return error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
}

}  // namespace gw
