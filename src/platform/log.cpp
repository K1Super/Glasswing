#include "platform/log.h"

#include "platform/win_util.h"

#include <windows.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

namespace gw {
namespace {

std::mutex g_mutex;
std::ofstream g_stream;
bool g_initialized = false;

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
    std::error_code ec;
    const std::filesystem::path file(path);
    if (!file.parent_path().empty()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    g_stream.open(file, std::ios::binary | std::ios::app);
    if (!g_stream.is_open()) {
        g_initialized = false;
        return false;
    }
    g_initialized = true;
    g_stream << "==== Glasswing log start pid=" << GetCurrentProcessId() << " ====\n";
    g_stream.flush();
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
    if (g_initialized && g_stream.is_open()) {
        g_stream << line;
        g_stream.flush();
    }
    OutputDebugStringA(line.c_str());
}

std::wstring Log::DefaultPath() {
    return PathJoin(PathJoin(GetLocalAppDataDir(), L"Glasswing"),
                    L"logs\\glasswing.log");
}

}  // namespace gw
