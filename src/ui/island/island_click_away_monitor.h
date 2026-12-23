#pragma once

#include "ui/island/island_collaborator.h"

#include <windows.h>

namespace gw {


// 点击空白关闭协作者：全局钩子 + 轮询兜底。
class IslandClickAwayMonitor : public IslandCollaborator {
public:
    IslandClickAwayMonitor(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    bool ScreenPointInside(POINT screen) const;
    bool ClickAwayGestureBusy() const;
    void ArmClickAway();
    void DisarmClickAway();
    void OnClickAwayEvent(unsigned long long serial);
    void PollClickAway();
    bool OnMessage(UINT message, WPARAM wparam, LPARAM lparam, LRESULT& result);
    void OnClickAwayTimer();
    void NotifyDragSeen();
    void NotifyMenuGesture();

};

}  // namespace gw
