#pragma once

namespace gw {

// 开机自启以当前用户的登录启动项为唯一状态来源：
// 不另存偏好副本，菜单勾选与实际启动行为永远一致。
namespace autostart {

// 当前可执行文件是否已登记为登录启动，且未被任务管理器禁用。
bool IsEnabled();

// 按当前可执行文件路径写入或移除登录启动项。
bool SetEnabled(bool enabled);

}  // namespace autostart

}  // namespace gw
