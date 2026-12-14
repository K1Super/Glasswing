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
};

// 单实例互斥：命名空间带用户 SID，同一用户的不同会话（控制台/RDP）也只会有一个实例，
// 避免多会话并发写同一份用户数据目录。
SingleInstanceState AcquireSingleInstance(HANDLE* mutex);
// 通知已运行的实例打开灵动岛；短暂重试等待其宿主窗口完成创建。
bool NotifyExistingInstance(UINT message);

}  // namespace gw
