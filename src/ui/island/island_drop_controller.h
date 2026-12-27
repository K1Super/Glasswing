#pragma once

#include "ui/island/island_collaborator.h"

#include <windows.h>

#include <string>
#include <vector>

namespace gw {

class DragOutSession;

// 拖放协作者：OLE 拖入目标与拖出会话。
class IslandDropController : public IslandCollaborator {
public:
    IslandDropController(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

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
    // 外部中断：锁屏、安全桌面或 Explorer 重启时取消正在进行的拖出会话
    void RequestCancelDragOut();

private:
    // 只在 TryBeginDragOut 模态循环期间有效，作用域守卫负责清空
    DragOutSession* active_session_{nullptr};
};

}  // namespace gw
