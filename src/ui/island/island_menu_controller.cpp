// 灵动岛右键操作面板职责：把卡片与列表级动作翻译成共享玻璃菜单的条目，
// 菜单窗口由应用层创建并挂载，本文件只负责内容、定位与命令分发。
#include "ui/island/island_menu_controller.h"
#include "ui/island/island_window.h"

#include "ui/overlay/menu_window.h"

#include <windows.h>

#include <vector>

namespace gw {
namespace {

// 菜单命令编号只在面板内部使用，与 MenuItem::command 一一对应
enum class IslandMenuCommand : int {
    Copy = 1,
    Open,
    RevealFile,
    Remove,
    Clear,
};

MenuItem Action(const std::wstring& label, IslandMenuCommand command, bool destructive = false) {
    MenuItem item;
    item.kind = MenuItem::Kind::Item;
    item.label = label;
    item.destructive = destructive;
    item.command = static_cast<int>(command);
    return item;
}

MenuItem Divider() {
    MenuItem item;
    item.kind = MenuItem::Kind::Separator;
    return item;
}

}  // namespace

void IslandMenuController::AttachMenu(MenuWindow* menu) {
    domains_.menu_session.menu_ = menu;
}

bool IslandMenuController::ContextMenuOpen() const {
    return domains_.menu_session.menu_ != nullptr && domains_.menu_session.menu_->open();
}

void IslandMenuController::CloseContextMenu() {
    if (domains_.menu_session.menu_ != nullptr && domains_.menu_session.menu_->open()) {
        domains_.menu_session.menu_->Close();
    }
}

bool IslandMenuController::OpenContextMenu(POINT client) {
    if (domains_.menu_session.menu_ == nullptr || domains_.presentation.state_ != IslandState::Expanded) {
        return false;
    }
    if (domains_.content.tab_ == IslandTab::Media) {
        return false;
    }
    const float unit = static_cast<float>(host_.effective_dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const IslandHit hit = peers_.input->ResolveHit(x, y);

    std::uint64_t entry_id = 0;
    std::wstring path;
    std::vector<MenuItem> items;
    if (domains_.content.tab_ == IslandTab::Clipboard) {
        if (hit.kind == IslandHit::Kind::ClipboardRow) {
            const auto& entries = services_.clipboard.entries();
            if (hit.index < 0 || hit.index >= static_cast<int>(entries.size())) {
                return false;
            }
            const ClipEntry& entry = entries[static_cast<size_t>(hit.index)];
            entry_id = entry.id;
            items.push_back(Action(L"复制", IslandMenuCommand::Copy));
            items.push_back(Divider());
            items.push_back(Action(L"移除", IslandMenuCommand::Remove, true));
            items.push_back(Divider());
            items.push_back(Action(L"清理全部剪贴板", IslandMenuCommand::Clear, true));
        } else if (hit.kind == IslandHit::Kind::ContentSurface && peers_.content_controller->ItemCountFor(domains_.content.tab_) > 0) {
            items.push_back(Action(L"清理全部剪贴板", IslandMenuCommand::Clear, true));
        } else {
            return false;
        }
    } else if (domains_.content.tab_ == IslandTab::Screenshots) {
        if (hit.kind == IslandHit::Kind::ScreenshotRow ||
            hit.kind == IslandHit::Kind::ScreenshotImage) {
            const auto& entries = services_.screenshots.entries();
            if (hit.index < 0 || hit.index >= static_cast<int>(entries.size())) {
                return false;
            }
            entry_id = entries[static_cast<size_t>(hit.index)].meta.id;
        } else if (hit.kind == IslandHit::Kind::ContentSurface && peers_.content_controller->ItemCountFor(domains_.content.tab_) > 0) {
            items.push_back(Action(L"清理全部截图", IslandMenuCommand::Clear, true));
        } else {
            return false;
        }
        if (entry_id != 0) {
            items.push_back(Action(L"复制", IslandMenuCommand::Copy));
            // 查看直接交给系统默认照片查看器
            items.push_back(Action(L"查看", IslandMenuCommand::Open));
            items.push_back(Action(L"在文件夹中显示", IslandMenuCommand::RevealFile));
            items.push_back(Divider());
            items.push_back(Action(L"删除截图", IslandMenuCommand::Remove, true));
            items.push_back(Divider());
            items.push_back(Action(L"清理全部截图", IslandMenuCommand::Clear, true));
        }
    } else {
        // 暂存页与「最近复制」同一设计：格子操作与清空全部收进右键面板
        if (hit.kind == IslandHit::Kind::FileCell) {
            const auto& files = services_.staging.items();
            if (hit.index < 0 || hit.index >= static_cast<int>(files.size())) {
                return false;
            }
            path = files[static_cast<size_t>(hit.index)];
            items.push_back(Action(L"在文件夹中显示", IslandMenuCommand::RevealFile));
            items.push_back(Divider());
            items.push_back(Action(L"移除", IslandMenuCommand::Remove, true));
            items.push_back(Divider());
            items.push_back(Action(L"清理全部暂存", IslandMenuCommand::Clear, true));
        } else if (hit.kind == IslandHit::Kind::ContentSurface && peers_.content_controller->ItemCountFor(domains_.content.tab_) > 0) {
            items.push_back(Action(L"清理全部暂存", IslandMenuCommand::Clear, true));
        } else {
            return false;
        }
    }
    if (items.empty()) {
        return false;
    }

    POINT anchor = client;
    if (host_.window_handle() == nullptr || ClientToScreen(host_.window_handle(), &anchor) == FALSE) {
        return false;
    }
    const IslandTab tab = domains_.content.tab_;
    // 命令回调可能晚于窗口销毁：只捕获弱令牌，失效后直接丢弃
    const auto lifetime = lifetime_.token();
    domains_.menu_session.menu_->Open(anchor, std::move(items),
                [this, lifetime, tab, entry_id, path](int command) {
                    if (!TokenAlive(lifetime)) {
                        return;
                    }
                    peers_.menu_controller->ApplyMenuCommand(command, tab, entry_id, path);
                },
                MenuPlacement::AtAnchor);
    return true;
}

void IslandMenuController::ApplyMenuCommand(int command, IslandTab tab, std::uint64_t entry_id,
                                    const std::wstring& path) {
    switch (static_cast<IslandMenuCommand>(command)) {
        case IslandMenuCommand::Copy:
            if (tab == IslandTab::Clipboard) {
                peers_.content_controller->HandleClipboardClick(entry_id);
            } else {
                peers_.content_controller->HandleScreenshotCopy(entry_id);
            }
            return;
        case IslandMenuCommand::Open: {
            if (entry_id == 0 || !services_.actions->open_path) {
                return;
            }
            const std::wstring file = services_.screenshots.FilePath(entry_id);
            if (!file.empty()) {
                services_.actions->open_path(file);
            }
            return;
        }
        case IslandMenuCommand::RevealFile: {
            if (tab == IslandTab::Files) {
                if (!path.empty() && services_.actions->reveal_path) {
                    services_.actions->reveal_path(path);
                }
                return;
            }
            if (entry_id == 0 || !services_.actions->reveal_path) {
                return;
            }
            const std::wstring file = services_.screenshots.FilePath(entry_id);
            if (!file.empty()) {
                services_.actions->reveal_path(file);
            }
            return;
        }
        case IslandMenuCommand::Remove:
            if (tab == IslandTab::Clipboard) {
                peers_.content_controller->RemoveClipboardEntry(entry_id);
            } else if (tab == IslandTab::Screenshots) {
                peers_.content_controller->RemoveScreenshotEntry(entry_id);
            } else if (!path.empty()) {
                // 暂存格移除统一收进右键菜单
                if (services_.actions->remove_file) {
                    services_.actions->remove_file(path);
                }
            }
            return;
        case IslandMenuCommand::Clear:
            peers_.content_controller->ClearList(tab);
            return;
    }
}

}  // namespace gw
