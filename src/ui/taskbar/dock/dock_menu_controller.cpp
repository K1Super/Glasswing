#include "ui/taskbar/dock/dock_menu_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include "ui/overlay/menu_window.h"

#include <algorithm>
#include <vector>

namespace gw {

void DockMenuController::Attach(MenuWindow* menu) {
    domains_.session.menu_ = menu;
}

void DockMenuController::OpenMenuForApp(const DockApp& app, POINT screen_point) {
    if (domains_.session.menu_ == nullptr) {
        return;
    }
    // 菜单与预览同为置顶浮层：先撤下预览，避免菜单展开时仍有一层缩略图悬在下方
    peers_.preview->DismissPreview(true);
    peers_.tooltip->HideTooltip();
    DockApp target = app;
    std::vector<HWND> windows;
    std::vector<MenuItem> items;
    MenuItem header;
    header.kind = MenuItem::Kind::Header;
    header.label = target.name;
    items.push_back(header);

    if (target.running && target.windows.size() > 1) {
        // 完整窗口列表：窗口过多时显式标注被省略的数量，不再静默截断为 4 个
        constexpr size_t kMaxMenuWindows = 20;
        const size_t count = std::min(target.windows.size(), kMaxMenuWindows);
        for (size_t i = 0; i < count; ++i) {
            MenuItem entry;
            entry.label = L"切换到「" + target.windows[i].title + L"」";
            entry.command = 100 + static_cast<int>(i);
            items.push_back(entry);
            windows.push_back(target.windows[i].hwnd);
        }
        if (target.windows.size() > count) {
            MenuItem more;
            more.kind = MenuItem::Kind::Header;
            more.label = L"还有 " + std::to_wstring(target.windows.size() - count) + L" 个窗口";
            items.push_back(more);
        }
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
    }

    MenuItem pin;
    pin.label = target.pinned ? L"从任务栏移除" : L"固定到任务栏";
    pin.command = 2;
    items.push_back(pin);

    if (!target.target.empty() || !target.aumid.empty()) {
        MenuItem create;
        create.label = L"新建窗口";
        create.command = 5;
        items.push_back(create);
    }

    if (!target.target.empty()) {
        MenuItem reveal;
        reveal.label = L"在资源管理器中显示";
        reveal.command = 3;
        items.push_back(reveal);
    }

    if (target.running) {
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
        MenuItem close;
        close.label = L"关闭窗口";
        close.command = 4;
        close.destructive = true;
        items.push_back(close);
    }

    const auto lifetime = lifetime_.token();
    domains_.session.menu_->Open(screen_point, std::move(items), [this, lifetime, target, windows](int command) {
        if (!TokenAlive(lifetime)) {
            return;
        }
        DockHost* host = &services_.host;
        if (command == 2) {
            if (target.pinned) {
                domains_.session.commands_.Post([host, key = target.key] { host->DockUnpin(key); });
            } else {
                domains_.session.commands_.Post([host, target] { host->DockPin(target); });
            }
        } else if (command == 3) {
            domains_.session.commands_.Post(
                [host, path = target.target] { host->DockReveal(path); });
        } else if (command == 5) {
            // 新建窗口即再次启动该应用：单实例应用会自己开新窗口
            domains_.session.commands_.Post([host, target] { host->DockLaunch(target); });
        } else if (command == 4) {
            domains_.session.commands_.Post(
                [host, windows = target.windows] { host->DockCloseWindows(windows); });
        } else if (command >= 100 && command < 100 + static_cast<int>(windows.size())) {
            const HWND window = windows[static_cast<size_t>(command - 100)];
            domains_.session.commands_.Post([host, window] { host->DockActivateWindow(window); });
        }
    });
}

}  // namespace gw
