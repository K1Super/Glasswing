#pragma once

#include "ui/island/island_collaborator.h"

#include "ui/island/island_layout.h"

#include <windows.h>

namespace gw {


// 输入协作者：命中、按下释放、悬停审计、滚动拖动、光标与捕获。
class IslandInput : public IslandCollaborator {
public:
    IslandInput(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    IslandHit ResolveHit(float x, float y) const;
    bool ExpandedSurfaceContains(float x, float y) const;
    bool HasPeekContent() const;
    bool IsPressed(const IslandHit& hit) const;
    bool HitTest(POINT client) const;
    bool IsInteractive(POINT client) const;
    bool IsBlocked(POINT client) const;
    bool OverrideCursor(POINT client, LPCWSTR& cursor) const;
    bool DefersRender() const;
    void UpdateCursorHover(float x, float y);
    void StartHoverAudit();
    void StopHoverAudit();
    void ArmPeekLeaveIfPointerOutside();
    void BeginPress(const IslandHit& hit, float x, float y);
    void CancelPress();
    void CancelSeek();
    bool BeginScrollDrag(float y);
    void UpdateScrollDrag(float y);
    void EndScrollDrag();
    void OnLeftButtonDown(POINT point);
    bool OnLeftButtonUp(POINT point);
    void OnMouseMove(POINT point);
    void OnMouseLeave();
    void OnMouseWheel(POINT point, int delta);
    void OnRightClick(POINT point);
    void OnCaptureChanged();
    void ClearInteraction();
    void OnHoverEnterTimer();
    void OnHoverLeaveTimer();
    void OnHoverAuditTimer();

};

}  // namespace gw
