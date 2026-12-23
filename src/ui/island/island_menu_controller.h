#pragma once

#include "ui/island/island_layout.h"

#include <windows.h>

#include <cstdint>
#include <string>

namespace gw {

class IslandWindow;
class MenuWindow;

// 菜单协作者：右键菜单挂接、打开/关闭与命令应用。
class IslandMenuController {
public:
    explicit IslandMenuController(IslandWindow& owner) : owner_(owner) {}

    void AttachMenu(MenuWindow* menu);
    bool ContextMenuOpen() const;
    void CloseContextMenu();
    bool OpenContextMenu(POINT client);
    void ApplyMenuCommand(int command, IslandTab tab, std::uint64_t entry_id,
                          const std::wstring& path);

private:
    IslandWindow& owner_;
};

}  // namespace gw
