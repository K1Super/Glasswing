#include "base/log_internal.h"

#include <dbghelp.h>

#include <filesystem>
#include <fstream>
#include <system_error>

namespace gw::log_internal {

std::wstring RotatedLogPath(const std::wstring& path, int index) {
    if (index <= 0) {
        return path;
    }
    const std::filesystem::path base(path);
    return (base.parent_path() /
            (base.stem().wstring() + L"." + std::to_wstring(index) + base.extension().wstring()))
        .wstring();
}

bool ShouldRotateLog(std::uintmax_t size_bytes) {
    return size_bytes >= kLogFileLimitBytes;
}

bool RotateLogFiles(const std::wstring& path, int max_files) {
    const int history = max_files - 1;
    std::error_code error;
    if (history <= 0) {
        std::filesystem::remove(path, error);
        return !error;
    }
    // 先丢弃最旧一份，再从后向前搬移，避免覆盖仍需要的文件。
    std::filesystem::remove(RotatedLogPath(path, history), error);
    for (int index = history - 1; index >= 1; --index) {
        const std::wstring from = RotatedLogPath(path, index);
        if (!std::filesystem::exists(from, error)) {
            error.clear();
            continue;
        }
        std::filesystem::rename(from, RotatedLogPath(path, index + 1), error);
        if (error) {
            return false;
        }
    }
    if (std::filesystem::exists(path, error)) {
        std::filesystem::rename(path, RotatedLogPath(path, 1), error);
        if (error) {
            return false;
        }
    }
    return true;
}

void CrashRingBuffer::Push(std::string line) {
    if (line.empty()) {
        return;
    }
    if (lines_.size() >= kCrashRingLines) {
        lines_.pop_front();
    }
    lines_.push_back(std::move(line));
}

std::vector<std::string> CrashRingBuffer::Snapshot() const {
    return std::vector<std::string>(lines_.begin(), lines_.end());
}

void CrashRingBuffer::Clear() {
    lines_.clear();
}

bool WriteCrashDump(const std::wstring& log_path, EXCEPTION_POINTERS* exception,
                    const std::vector<std::string>& recent_lines) {
    const std::filesystem::path log_file(log_path);
    const std::filesystem::path directory = log_file.parent_path();
    std::error_code error;
    if (!directory.empty()) {
        std::filesystem::create_directories(directory, error);
    }
    const std::wstring pid = std::to_wstring(GetCurrentProcessId());
    const std::filesystem::path dump_path = directory / (L"crash-" + pid + L".dmp");

    HANDLE dump = CreateFileW(dump_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (dump == INVALID_HANDLE_VALUE) {
        return false;
    }
    MINIDUMP_EXCEPTION_INFORMATION info{};
    info.ThreadId = GetCurrentThreadId();
    info.ExceptionPointers = exception;
    info.ClientPointers = FALSE;
    const BOOL written = MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), dump,
                                           MiniDumpNormal, exception != nullptr ? &info : nullptr,
                                           nullptr, nullptr);
    CloseHandle(dump);

    // 无调试器时可先读相邻文本：最近 kCrashRingLines 条日志与崩溃摘要。
    std::ofstream text(directory / (L"crash-" + pid + L".log"),
                       std::ios::binary | std::ios::trunc);
    if (text.is_open()) {
        for (const std::string& line : recent_lines) {
            text << line;
            if (line.empty() || line.back() != '\n') {
                text << '\n';
            }
        }
    }
    return written != FALSE;
}

}  // namespace gw::log_internal
