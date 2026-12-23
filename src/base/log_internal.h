#pragma once

// 日志轮转与崩溃转储的可测试构件：纯函数、固定环形缓冲与转储写出。
// 不持有日志器单例状态，便于在单元测试中注入合成异常与临时目录。
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace gw::log_internal {

// 单文件上限 8MB，最多保留 5 份（当前 + 4 份历史）。
inline constexpr std::uintmax_t kLogFileLimitBytes = 8ull * 1024ull * 1024ull;
inline constexpr int kLogFileMaxCount = 5;
// 崩溃转储附带的最近日志行数。
inline constexpr std::size_t kCrashRingLines = 200;

// 轮转文件序号：0 为当前日志，1..kLogFileMaxCount-1 为历史文件。
std::wstring RotatedLogPath(const std::wstring& path, int index);
// 到达或超过上限即轮转：边界包含等号，避免恰好 8MB 时继续增长。
bool ShouldRotateLog(std::uintmax_t size_bytes);
// 当前文件 → .1，.1 → .2，最旧一份丢弃；失败返回 false 且不阻塞后续写入。
bool RotateLogFiles(const std::wstring& path, int max_files);

// 写入点固定环形缓冲：只保留最近 kCrashRingLines 条，崩溃时随转储落盘。
class CrashRingBuffer {
public:
    void Push(std::string line);
    std::vector<std::string> Snapshot() const;
    void Clear();
    std::size_t size() const { return static_cast<std::size_t>(lines_.size()); }

private:
    std::deque<std::string> lines_;
};

// 故障注入可调用的转储写出：生成 crash-<pid>.dmp 与相邻 crash-<pid>.log。
// exception 允许为空（仅记录进程状态）；返回是否成功生成转储文件。
bool WriteCrashDump(const std::wstring& log_path, EXCEPTION_POINTERS* exception,
                    const std::vector<std::string>& recent_lines);

}  // namespace gw::log_internal
