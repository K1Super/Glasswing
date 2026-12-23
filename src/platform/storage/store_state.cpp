#include "platform/storage/store_state.h"

#include "base/log.h"
#include "base/win_util.h"

#include <windows.h>

#include <cstdio>
#include <utility>

namespace gw::store {
namespace {

std::wstring Stamp() {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%04u%02u%02u-%02u%02u%02u", now.wYear, now.wMonth, now.wDay,
               now.wHour, now.wMinute, now.wSecond);
    return buffer;
}

// 日志只写库内相对名：路径截断避免把用户目录结构写入日志。
std::wstring Label(const std::wstring& root, const std::wstring& path) {
    if (!root.empty() && path.size() > root.size() + 1 &&
        _wcsnicmp(path.c_str(), root.c_str(), root.size()) == 0 &&
        (path[root.size()] == L'\\' || path[root.size()] == L'/')) {
        return path.substr(root.size() + 1);
    }
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

// 损坏内容移到同目录备份：备份成功才允许后续保存覆盖。
bool PreserveCorrupt(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // 文件已被移走：没有需要保留的内容，允许继续写
        return true;
    }
    const std::wstring backup = path + L".corrupt-" + Stamp();
    if (MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
        Log::Warn("存储内容损坏，已备份: " + WideToUtf8(Label(L"", backup)));
        return true;
    }
    Log::Error("存储内容损坏且备份失败，本次拒绝写入: " + WideToUtf8(Label(L"", path)));
    return false;
}

// 空文件与超限文件保留副本后重建：副本失败不阻断重建，只记录告警。
// 超限文件可能有数百 MB，同目录移动即可保留内容，避免在界面线程同步复制。
void PreserveCopy(const std::wstring& path, const wchar_t* kind) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return;
    }
    const std::wstring backup = path + L"." + kind + L"-" + Stamp();
    if (_wcsicmp(kind, L"oversize") == 0 &&
        MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
        Log::Warn("存储文件超限，已移入备份: " + WideToUtf8(Label(L"", backup)));
        return;
    }
    if (CopyFileW(path.c_str(), backup.c_str(), FALSE) == FALSE) {
        Log::Warn("存储原文件副本保留失败: " + WideToUtf8(Label(L"", path)));
    }
}

}  // namespace

bool StoreWritable(const std::wstring& path) {
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // 缺失文件不阻止首次保存：目录可用性由写入结果最终判定
        return true;
    }
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return false;
    }
    CloseHandle(file);
    return true;
}

bool SafeDelete(const std::wstring& root, const std::wstring& name) {
    if (root.empty() || !IsSafeFileName(name)) {
        Log::Error("拒绝删除越界文件名: " + WideToUtf8(name));
        return false;
    }
    const std::wstring path = root + L"\\" + name;
    if (DeleteFileW(path.c_str()) == FALSE) {
        const DWORD error = GetLastError();
        if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) {
            Log::Warn("库内文件删除失败: " + WideToUtf8(name));
            return false;
        }
    }
    return true;
}

StoreLoad LoadStore(const std::wstring& root, const std::wstring& path,
                    const StoreValidator& validator) {
    StoreLoad load;
    const std::wstring label = Label(root, path);
    ReadResult raw = ReadLines(path);
    load.status = raw.status;
    switch (raw.status) {
        case ReadStatus::Missing:
            load.writable = true;
            load.index_ok = false;
            return load;
        case ReadStatus::Unreadable:
            load.writable = false;
            load.index_ok = false;
            Log::Error("存储读取失败，本次拒绝写入: " + WideToUtf8(label));
            return load;
        case ReadStatus::Empty:
        case ReadStatus::Oversize: {
            PreserveCopy(path, raw.status == ReadStatus::Empty ? L"empty" : L"oversize");
            load.writable = StoreWritable(path);
            load.index_ok = false;
            if (!load.writable) {
                Log::Error("存储不可写，本次拒绝写入: " + WideToUtf8(label));
            }
            return load;
        }
        case ReadStatus::Corrupt:
            load.writable = PreserveCorrupt(path);
            load.index_ok = false;
            return load;
        case ReadStatus::Ok:
            if (validator && !validator(raw.lines)) {
                load.status = ReadStatus::Corrupt;
                load.writable = PreserveCorrupt(path);
                load.index_ok = false;
                return load;
            }
            load.lines = std::move(raw.lines);
            load.writable = StoreWritable(path);
            load.index_ok = true;
            if (!load.writable) {
                Log::Error("存储只读或被占用，本次拒绝写入: " + WideToUtf8(label));
            }
            return load;
    }
    return load;
}

}  // namespace gw::store
