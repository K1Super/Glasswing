#pragma once

#include "ui/taskbar/dock/dock_collaborator.h"

#include <windows.h>

#include <string>
#include <vector>

namespace gw {


// 外部拖放协作者：外部 OLE 路径进入、移动、离开与落下的状态与回调。
class DockDropController : public DockCollaborator {
public:
    DockDropController(DockDomains& domains, DockViewPort& view, DockServices& services, DockPeers& peers)
        : DockCollaborator(domains, view, services, peers) {}

    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);

};

}  // namespace gw
