#include "ui/taskbar/dock/dock_menu_controller.h"
#include "ui/taskbar/dock/dock_window.h"

#include "base/i18n/strings.h"
#include "ui/overlay/menu_window.h"

#include <algorithm>
#include <vector>

namespace gw {
namespace {

// 菜单窗口列表的唯一来源：条目生成与激活索引都消费同一份截断结果，
// 禁止在构建与分发两处各自维护窗口上限。
std::vector<HWND> MenuWindows(const DockApp& target) {
    std::vector<HWND> windows;
    if (!target.running || target.windows.size() <= 1) {
        return windows;
    }
    const size_t count = DockMenuWindowCount(target.windows.size());
    windows.reserve(count);
    for (size_t i = 0; i < count; ++i) {
        windows.push_back(target.windows[i].hwnd);
    }
    return windows;
}

// 任务栏应用菜单的唯一构建入口：打开与语言切换重建共用同一来源
std::vector<MenuItem> BuildAppMenu(const DockApp& target, const std::vector<HWND>& windows) {
    std::vector<MenuItem> items;
    MenuItem header;
    header.kind = MenuItem::Kind::Header;
    header.label = target.name;
    items.push_back(header);

    if (windows.size() > 1) {
        // 完整窗口列表：窗口过多时显式标注被省略的数量，不再静默截断为 4 个
        for (size_t i = 0; i < windows.size(); ++i) {
            MenuItem entry;
            entry.label = i18n::FormatText(i18n::StringId::DockMenuSwitchToWindow,
                                           target.windows[i].title);
            entry.command = 100 + static_cast<int>(i);
            items.push_back(entry);
        }
        if (target.windows.size() > windows.size()) {
            MenuItem more;
            more.kind = MenuItem::Kind::Header;
            more.label = i18n::FormatCount(i18n::StringId::DockMenuMoreWindows,
                                           target.windows.size() - windows.size());
            items.push_back(more);
        }
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
    }

    MenuItem pin;
    pin.label = i18n::Text(target.pinned ? i18n::StringId::DockMenuUnpin
                                        : i18n::StringId::DockMenuPin);
    pin.command = 2;
    items.push_back(pin);

    if (!target.target.empty() || !target.aumid.empty()) {
        MenuItem create;
        create.label = i18n::Text(i18n::StringId::DockMenuNewWindow);
        create.command = 5;
        items.push_back(create);
    }

    if (!target.target.empty()) {
        MenuItem reveal;
        reveal.label = i18n::Text(i18n::StringId::DockMenuReveal);
        reveal.command = 3;
        items.push_back(reveal);
    }

    if (target.running) {
        MenuItem separator;
        separator.kind = MenuItem::Kind::Separator;
        items.push_back(separator);
        MenuItem close;
        close.label = i18n::Text(i18n::StringId::DockMenuCloseWindow);
        close.command = 4;
        close.destructive = true;
        items.push_back(close);
    }
    return items;
}

}  // namespace

void DockMenuController::Attach(MenuWindow* menu) {
    domains_.session.menu_ = menu;
}

void DockMenuController::OpenMenuForApp(const DockApp& app, POINT screen_point) {
    if (domains_.session.menu_ == nullptr) {
        return;
    }
    // 菜单与预览同为置顶浮层：先撤下预览，避免菜单展开时仍有一层缩略图悬在下方
    peers_.preview->DismissPreview();
    peers_.tooltip->HideTooltip();
    DockApp target = app;
    const std::vector<HWND> windows = MenuWindows(target);

    const auto lifetime = lifetime_.token();
    domains_.session.menu_->Open(
        screen_point, BuildAppMenu(target, windows),
        [this, lifetime, target, windows](int command) {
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
        },
        MenuPlacement::AboveAnchor,
        [target, windows] { return BuildAppMenu(target, windows); });
}

}  // namespace gw
