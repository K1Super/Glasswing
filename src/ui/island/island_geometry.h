#pragma once

#include "ui/island/island_collaborator.h"

#include "ui/island/island_layout.h"

namespace gw {


// 几何协作者：几何应用、布局查询、滚动钳制与表面容量包络。
class IslandGeometry : public IslandCollaborator {
public:
    IslandGeometry(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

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

};

}  // namespace gw
