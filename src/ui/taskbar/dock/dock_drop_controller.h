#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace gw {

class DockWindow;

// 外部拖放协作者：外部 OLE 路径进入、移动、离开与落下的状态与回调。
class DockDropController {
public:
    explicit DockDropController(DockWindow& owner) : owner_(owner) {}

    void ExternalDragEnter(std::vector<std::wstring> paths);
    void ExternalDragOver(POINT screen_point, bool acceptable);
    void ExternalDragLeave();
    void ExternalDrop(POINT screen_point, bool acceptable);

private:
    DockWindow& owner_;
};

}  // namespace gw
