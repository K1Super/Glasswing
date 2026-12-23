#pragma once

#include "app/host_services.h"

// 托盘图标控制器：注册/注销、资源管理器重启后重建、托盘菜单构建并返回命令。
#include <windows.h>

namespace gw {


class TrayController {
public:
    explicit TrayController(AppHostServices& services);
    ~TrayController();

    TrayController(const TrayController&) = delete;
    TrayController& operator=(const TrayController&) = delete;

    void Add();
    void Remove();
    void OnTaskbarCreated();
    int BuildMenu();

private:
    AppHostServices& services_;
    HICON tray_icon_{nullptr};
    bool tray_added_{false};
};

}  // namespace gw
