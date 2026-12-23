#pragma once

#include "base/lifetime_token.h"
#include "ui/taskbar/dock/dock_collaborator.h"

#include <windows.h>

namespace gw {

class MenuWindow;
struct DockApp;

// 菜单协作者：右键菜单挂接、构建与命令发出。
class DockMenuController : public DockCollaborator {
public:
    DockMenuController(DockDomains& domains, DockViewPort& view, DockServices& services, DockPeers& peers)
        : DockCollaborator(domains, view, services, peers) {}

    void Attach(MenuWindow* menu);
    void OpenMenuForApp(const DockApp& app, POINT screen_point);

private:
    // 菜单命令可能晚于任务栏窗口销毁：回调只持有弱令牌，失效后丢弃。
    LifetimeGuard lifetime_;
};

}  // namespace gw
