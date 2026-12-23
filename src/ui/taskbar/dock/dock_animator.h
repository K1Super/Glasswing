#pragma once

#include "ui/taskbar/dock/dock_collaborator.h"

namespace gw {


// 动画协作者：逐帧推进放大、运行指示与重排位移。
class DockAnimator : public DockCollaborator {
public:
    DockAnimator(DockDomains& domains, DockViewPort& view, DockServices& services, DockPeers& peers)
        : DockCollaborator(domains, view, services, peers) {}

    bool UpdateMagnify(float delta_seconds);
    bool UpdateIndicators(float delta_seconds);
    bool UpdateReorderShifts(float delta_seconds);

};

}  // namespace gw
