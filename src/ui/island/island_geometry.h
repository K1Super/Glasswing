#pragma once

#include "ui/island/island_layout.h"

namespace gw {

class IslandWindow;

// 几何协作者：几何应用、布局查询、滚动钳制与表面容量包络。
class IslandGeometry {
public:
    explicit IslandGeometry(IslandWindow& owner) : owner_(owner) {}

    void ApplyGeometry();
    void ApplyEnvironmentGeometry();
    IslandLayout CurrentLayout() const;
    float MaxScrollFor(IslandTab tab) const;
    float GridScrollStep(IslandTab tab) const;
    int FileIconPixelSize() const;
    void ClampScrolls();
    float* ScrollValue(IslandTab tab);
    float* ScrollTarget(IslandTab tab);
    void DesiredSurfaceCapacity(int required_width, int required_height,
                                int* capacity_width, int* capacity_height) const;
    void OnDpiChanged(unsigned dpi);
    void OnDisplayChange();
    void OnSettingChange();

private:
    IslandWindow& owner_;
};

}  // namespace gw
