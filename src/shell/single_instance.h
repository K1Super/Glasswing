#pragma once

#include <windows.h>

#include <string>

namespace gw {

enum class SingleInstanceState {
    // 本进程成为唯一实例
    Acquired,
    // 已有实例在运行，需要通知其显示界面
    AlreadyRunning,
    // 互斥体创建失败（权限、内存或系统错误），必须显式报告而不是伪装成已有实例
    Failed,
    // 权限不足以创建带安全描述符的互斥体：单实例保护不可用，但不得阻断启动
    Unavailable,
};

// 单实例互斥：使用 Local 命名空间与显式安全描述符，
// 标准用户无需 SeCreateGlobalPrivilege 即可创建，失败时返回 Unavailable 而不是退出进程。
SingleInstanceState AcquireSingleInstance(HANDLE* mutex);
// 通知已运行的实例打开灵动岛；短暂重试等待其宿主窗口完成创建。
bool NotifyExistingInstance(UINT message);

}  // namespace gw
