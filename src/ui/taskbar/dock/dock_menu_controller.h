#pragma once

#include <windows.h>

namespace gw {

class DockWindow;
class MenuWindow;
struct DockApp;

// 菜单协作者：右键菜单挂接、构建与命令发出。
class DockMenuController {
public:
    explicit DockMenuController(DockWindow& owner) : owner_(owner) {}

    void Attach(MenuWindow* menu);
    void OpenMenuForApp(const DockApp& app, POINT screen_point);

private:
    DockWindow& owner_;
};

}  // namespace gw
