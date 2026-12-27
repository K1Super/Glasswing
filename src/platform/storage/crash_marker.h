#pragma once

// 运行标记：启动时写入、正常退出删除。下次启动若仍存在，说明上次异常退出，
// 需要执行索引与资产的修复路径。标记只保存进程标识，不记录用户数据。
#include <cstdint>
#include <string>

namespace gw {

struct CrashMarkerState {
    bool recovered_from_crash{false};
};

// 读取并清除上次运行标记：存在即异常退出。读取失败按首次运行处理，
// 避免把权限问题误判成崩溃并触发删除。
bool ConsumeCrashMarker(const std::wstring& path, CrashMarkerState* state);
// 写入本次运行标记；失败只记录，不阻断启动
bool WriteCrashMarker(const std::wstring& path, std::uint64_t pid);
// 正常退出删除标记；文件不存在视为成功
bool RemoveCrashMarker(const std::wstring& path);

}  // namespace gw
