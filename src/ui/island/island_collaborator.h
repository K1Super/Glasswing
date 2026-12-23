#pragma once

// 灵动岛协作者基类：统一注入十域状态、宿主端口、平台服务与协作者窄接口。
// 协作者不得持有窗口指针；跨域动作只经 peers_ 的公开方法或端口完成。
#include "ui/island/island_host.h"
#include "ui/island/island_state.h"

namespace gw {

class IslandCollaborator {
public:
    IslandCollaborator(IslandDomains& domains,
                       IslandHost& host,
                       IslandServices& services,
                       IslandPeers& peers)
        : domains_(domains), host_(host), services_(services), peers_(peers) {}
    virtual ~IslandCollaborator() = default;

    IslandCollaborator(const IslandCollaborator&) = delete;
    IslandCollaborator& operator=(const IslandCollaborator&) = delete;

protected:
    IslandDomains& domains_;
    IslandHost& host_;
    IslandServices& services_;
    IslandPeers& peers_;
};

}  // namespace gw
