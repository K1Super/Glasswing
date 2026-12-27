#pragma once

#include "base/lifetime_token.h"
#include "ui/island/island_collaborator.h"
#include "ui/island/island_layout.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace gw {

class MenuWindow;

// 菜单协作者：右键菜单挂接、打开/关闭与命令应用。
class IslandMenuController : public IslandCollaborator {
public:
    IslandMenuController(IslandDomains& domains, IslandHost& host, IslandServices& services, IslandPeers& peers)
        : IslandCollaborator(domains, host, services, peers) {}

    void AttachMenu(MenuWindow* menu);
    bool ContextMenuOpen() const;
    void CloseContextMenu();
    bool OpenContextMenu(POINT client);
    // 键盘 Enter 触发：按当前焦点索引构建与指针右键同语义的菜单
    bool OpenKeyboardMenu();
    void ApplyMenuCommand(int command, IslandTab tab, std::uint64_t entry_id,
                          const std::wstring& path);

private:
    // 菜单可能被系统异步派发命令：回调只持有弱令牌，控制器销毁后自动失效。
    LifetimeGuard lifetime_;
};

}  // namespace gw
