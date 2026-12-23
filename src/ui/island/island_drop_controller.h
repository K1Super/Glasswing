#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace gw {

class IslandWindow;

// 拖放协作者：OLE 拖入目标与拖出会话。
class IslandDropController {
public:
    explicit IslandDropController(IslandWindow& owner) : owner_(owner) {}

    void EnsureDropTarget();
    void ReleaseDropTarget();
    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);
    void RestoreTabAfterDrag();
    bool TryBeginDragOut();
    void NotifyMoveFinalized(bool moved);
    bool DropActive() const;

private:
    IslandWindow& owner_;
};

}  // namespace gw
