#pragma once

#include <windows.h>

namespace gw {

class IslandWindow;

// 点击空白关闭协作者：全局钩子 + 轮询兜底。
class IslandClickAwayMonitor {
public:
    explicit IslandClickAwayMonitor(IslandWindow& owner) : owner_(owner) {}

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

private:
    IslandWindow& owner_;
};

}  // namespace gw
