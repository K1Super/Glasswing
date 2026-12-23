#pragma once

#include "ui/taskbar/dock/dock_collaborator.h"

#include <windows.h>

namespace gw {


// 输入协作者：命中、悬停、按下、滚动、拖放排序与捕获。
class DockInputController : public DockCollaborator {
public:
    DockInputController(DockDomains& domains, DockViewPort& view, DockServices& services, DockPeers& peers)
        : DockCollaborator(domains, view, services, peers) {}

    bool HitTest(POINT client) const;
    bool IsInteractive(POINT client) const;
    void UpdateHoverFromPoint(float x, float y);
    void OnMouseMove(POINT point);
    void OnMouseLeave();
    void OnLeftButtonDown(POINT point);
    bool OnLeftButtonUp(POINT point);
    void OnRightClick(POINT point);
    void OnCaptureChanged();
    void StartReorder();
    void UpdateReorder(float x);
    void ScrollDockBy(float delta_dip);
    void OnMouseWheel(POINT point, int delta);
    void FinishReorder(bool leave_dock);
    void ApplySettleOffsets();
    bool ReleasedOutside(POINT client) const;
    void CancelInteraction();

};

}  // namespace gw
