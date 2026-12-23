#pragma once

// 任务栏协作者基类：统一注入视图状态、宿主端口、平台服务与协作者窄接口。
// 协作者不得持有窗口指针；跨域动作只经 peers_ 的公开方法或端口完成。
#include "ui/taskbar/dock/dock_state.h"
#include "ui/taskbar/dock/dock_view_port.h"

namespace gw {

class DockCollaborator {
public:
    DockCollaborator(DockDomains& domains,
                     DockViewPort& view,
                     DockServices& services,
                     DockPeers& peers)
        : domains_(domains), view_(view), services_(services), peers_(peers) {}
    virtual ~DockCollaborator() = default;

    DockCollaborator(const DockCollaborator&) = delete;
    DockCollaborator& operator=(const DockCollaborator&) = delete;

protected:
    DockDomains& domains_;
    DockViewPort& view_;
    DockServices& services_;
    DockPeers& peers_;
};

}  // namespace gw
