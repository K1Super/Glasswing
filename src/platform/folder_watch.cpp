#include "platform/folder_watch.h"

#include "platform/log.h"
#include "platform/win_util.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace gw::folder_watch {
namespace {

constexpr DWORD kPollMs = 500;

}  // namespace

void Watch(HANDLE stop_event,
           const std::wstring& folder,
           const std::function<bool(std::wstring_view)>& filter,
           const std::function<void(const std::wstring&)>& on_file) {
    if (stop_event == nullptr || folder.empty() || !filter || !on_file) {
        return;
    }
    HANDLE directory = CreateFileW(folder.c_str(), FILE_LIST_DIRECTORY,
                                   FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                   nullptr, OPEN_EXISTING,
                                   FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (directory == INVALID_HANDLE_VALUE) {
        Log::Warn("监听目录打开失败: " + WideToUtf8(folder));
        return;
    }
    HANDLE io_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (io_event == nullptr) {
        CloseHandle(directory);
        return;
    }

    std::vector<std::uint8_t> buffer(32 * 1024);
    OVERLAPPED overlapped{};
    overlapped.hEvent = io_event;
    bool pending = false;
    while (true) {
        if (!pending) {
            ResetEvent(io_event);
            if (ReadDirectoryChangesW(directory, buffer.data(),
                                      static_cast<DWORD>(buffer.size()), FALSE,
                                      FILE_NOTIFY_CHANGE_FILE_NAME |
                                          FILE_NOTIFY_CHANGE_SIZE |
                                          FILE_NOTIFY_CHANGE_LAST_WRITE,
                                      nullptr, &overlapped, nullptr) == FALSE) {
                Log::Warn("目录监听启动失败: " + WideToUtf8(folder));
                break;
            }
            pending = true;
        }
        HANDLE waits[2] = {stop_event, io_event};
        const DWORD wait = WaitForMultipleObjects(2, waits, FALSE, kPollMs);
        if (wait == WAIT_OBJECT_0) {
            CancelIoEx(directory, &overlapped);
            DWORD ignored = 0;
            GetOverlappedResult(directory, &overlapped, &ignored, TRUE);
            break;
        }
        if (wait != WAIT_OBJECT_0 + 1) {
            continue;
        }
        DWORD returned = 0;
        if (!GetOverlappedResult(directory, &overlapped, &returned, FALSE) || returned == 0) {
            pending = false;
            continue;
        }
        pending = false;
        size_t offset = 0;
        for (;;) {
            const size_t header = offsetof(FILE_NOTIFY_INFORMATION, FileName);
            if (offset + header > returned) {
                break;
            }
            const auto* info =
                reinterpret_cast<const FILE_NOTIFY_INFORMATION*>(buffer.data() + offset);
            if (offset + header + info->FileNameLength > returned) {
                break;
            }
            if (info->Action == FILE_ACTION_ADDED ||
                info->Action == FILE_ACTION_RENAMED_NEW_NAME) {
                const std::wstring name(info->FileName,
                                        info->FileNameLength / sizeof(wchar_t));
                if (filter(name)) {
                    on_file(PathJoin(folder, name));
                }
            }
            if (info->NextEntryOffset == 0) {
                break;
            }
            offset += info->NextEntryOffset;
        }
    }
    CancelIoEx(directory, &overlapped);
    CloseHandle(io_event);
    CloseHandle(directory);
}

}  // namespace gw::folder_watch
