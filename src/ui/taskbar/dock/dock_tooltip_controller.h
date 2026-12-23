#pragma once

namespace gw {

class DockWindow;
class TooltipWindow;

// 提示协作者：名称提示定时与显隐。
class DockTooltipController {
public:
    explicit DockTooltipController(DockWindow& owner) : owner_(owner) {}

    void Attach(TooltipWindow* tooltip);
    void ArmTooltipTimer();
    void DisarmTooltipTimer();
    void ShowTooltipForHover();
    void HideTooltip();
    void OnHoverTimer();

private:
    DockWindow& owner_;
};

}  // namespace gw
