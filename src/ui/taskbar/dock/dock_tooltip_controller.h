#pragma once

#include "ui/taskbar/dock/dock_collaborator.h"

namespace gw {

class TooltipWindow;

// 提示协作者：名称提示定时与显隐。
class DockTooltipController : public DockCollaborator {
public:
    DockTooltipController(DockDomains& domains, DockViewPort& view, DockServices& services, DockPeers& peers)
        : DockCollaborator(domains, view, services, peers) {}

    void Attach(TooltipWindow* tooltip);
    void ArmTooltipTimer();
    void DisarmTooltipTimer();
    void ShowTooltipForHover();
    void HideTooltip();
    void OnHoverTimer();

};

}  // namespace gw
