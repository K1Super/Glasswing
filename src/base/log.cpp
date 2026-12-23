#include "base/log.h"

#include "base/log_internal.h"
#include "base/win_util.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <vector>

namespace gw {
namespace {
std::mutex g_mutex;
std::ofstream g_stream;
bool g_initialized = false;
std::wstring g_path;
std::uintmax_t g_bytes = 0;
// 崩溃转储的最后 200 条日志：写入点固定环形缓冲，不随轮转丢失
log_internal::CrashRingBuffer g_ring;
bool g_filter_installed = false;
LPTOP_LEVEL_EXCEPTION_FILTER g_previous_filter = nullptr;
// 崩溃路径不取日志锁也能拿到配置路径：固定缓冲区 + 就绪标志
std::array<wchar_t, 32768> g_path_buffer{};
std::atomic<bool> g_path_ready{false};

void RotateLocked() {
    if (!g_stream.is_open() || g_path.empty()) {
        return;
    }
    g_stream << "==== Glasswing log rotate ====\n";
    g_stream.flush();
    g_stream.close();
    log_internal::RotateLogFiles(g_path, log_internal::kLogFileMaxCount);
    g_bytes = 0;
    g_stream.open(std::filesystem::path(g_path), std::ios::binary | std::ios::app);
    if (!g_stream.is_open()) {
        g_initialized = false;
        return;
    }
    g_stream << "==== Glasswing log start pid=" << GetCurrentProcessId() << " (rotated) ====\n";
    g_stream.flush();
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* exception) {
    std::wstring path;
    if (g_path_ready.load()) {
        path.assign(g_path_buffer.data());
    }
    std::vector<std::string> recent;
    {
        // 崩溃点可能正持有日志锁：取不到就只写转储，绝不在此阻塞
        std::unique_lock<std::mutex> lock(g_mutex, std::try_to_lock);
        if (lock.owns_lock()) {
            recent = g_ring.Snapshot();
            if (g_stream.is_open()) {
                g_stream << "==== Glasswing crash ====" << std::endl;
            }
        }
    }
    if (path.empty()) {
        path = Log::DefaultPath();
    }
    log_internal::WriteCrashDump(path, exception, recent);
    // 先落盘再交回上一级过滤器：保留系统错误报告等既有处理链
    if (g_previous_filter != nullptr) {
        return g_previous_filter(exception);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void InstallCrashFilter() {
    if (!g_filter_installed) {
        g_previous_filter = SetUnhandledExceptionFilter(&CrashFilter);
        g_filter_installed = true;
    }
}

void UninstallCrashFilter() {
    if (!g_filter_installed) {
        return;
    }
    SetUnhandledExceptionFilter(g_previous_filter);
    g_previous_filter = nullptr;
    g_filter_installed = false;
}


std::string Timestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buffer[40]{};
    sprintf_s(buffer,
              sizeof(buffer),
              "%04u-%02u-%02u %02u:%02u:%02u.%03u",
              st.wYear,
              st.wMonth,
              st.wDay,
              st.wHour,
              st.wMinute,
              st.wSecond,
              st.wMilliseconds);
    return buffer;
}

const char* LevelName(const char* level) {
    return level ? level : "INFO";
}

}  // namespace

bool Log::Initialize(const std::wstring& path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_stream.is_open()) {
        g_stream.close();
    }
    g_initialized = false;
    std::error_code ec;
    const std::filesystem::path file(path);
    if (!file.parent_path().empty()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    // 启动前先按上限轮转：上次运行已写满 8MB 时不得继续追加
    std::error_code size_error;
    const std::uintmax_t existing = std::filesystem::file_size(file, size_error);
    if (!size_error && log_internal::ShouldRotateLog(existing)) {
        log_internal::RotateLogFiles(path, log_internal::kLogFileMaxCount);
    }
    g_stream.open(file, std::ios::binary | std::ios::app);
    if (!g_stream.is_open()) {
        g_path.clear();
        return false;
    }
    g_path = path;
    g_path_ready.store(false);
    const std::size_t copy = std::min(path.size(), g_path_buffer.size() - 1);
    std::copy_n(path.data(), copy, g_path_buffer.data());
    g_path_buffer[copy] = L'\0';
    g_path_ready.store(true);
    g_initialized = true;
    g_stream << "==== Glasswing log start pid=" << GetCurrentProcessId() << " ====\n";
    g_stream.flush();
    std::error_code bytes_error;
    g_bytes = std::filesystem::file_size(file, bytes_error);
    if (bytes_error) {
        g_bytes = 0;
    }
    InstallCrashFilter();
    return true;
}

void Log::Shutdown() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_stream.is_open()) {
        g_stream << "==== Glasswing log end ====\n";
        g_stream.flush();
        g_stream.close();
    }
    g_initialized = false;
    g_path.clear();
    g_path_ready.store(false);
    UninstallCrashFilter();
}

void Log::Info(const std::string& message) {
    Write("INFO", message);
}

void Log::Warn(const std::string& message) {
    Write("WARN", message);
}

void Log::Error(const std::string& message) {
    Write("ERROR", message);
}

void Log::Write(const char* level, const std::string& message) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::string line = Timestamp() + " [" + LevelName(level) + "] " + message + "\n";
    // 写入点即登记到崩溃环形缓冲：转储总能拿到最近 200 条，不依赖轮转文件
    g_ring.Push(line);
    if (g_initialized && g_stream.is_open()) {
        g_stream << line;
        g_stream.flush();
        g_bytes += line.size();
        if (log_internal::ShouldRotateLog(g_bytes)) {
            RotateLocked();
        }
    }
    OutputDebugStringA(line.c_str());
}

std::wstring Log::DefaultPath() {
    return PathJoin(PathJoin(GetLocalAppDataDir(), L"Glasswing"),
                    L"logs\\glasswing.log");
}

}  // namespace gw
