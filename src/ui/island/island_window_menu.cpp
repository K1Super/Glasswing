// 灵动岛右键操作面板职责：把卡片与列表级动作翻译成共享玻璃菜单的条目，
// 菜单窗口由应用层创建并挂载，本文件只负责内容、定位与命令分发。
#include "ui/island/island_window.h"

#include "ui/taskbar/menu_window.h"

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

void IslandWindow::AttachMenu(MenuWindow* menu) {
    menu_ = menu;
}

bool IslandWindow::ContextMenuOpen() const {
    return menu_ != nullptr && menu_->open();
}

void IslandWindow::CloseContextMenu() {
    if (menu_ != nullptr && menu_->open()) {
        menu_->Close();
    }
}

bool IslandWindow::OpenContextMenu(POINT client) {
    if (menu_ == nullptr || state_ != IslandState::Expanded) {
        return false;
    }
    if (tab_ == IslandTab::Media) {
        return false;
    }
    const float unit = static_cast<float>(dpi());
    const float x = static_cast<float>(client.x) * 96.0f / unit;
    const float y = static_cast<float>(client.y) * 96.0f / unit;
    const IslandHit hit = ResolveHit(x, y);

    std::uint64_t entry_id = 0;
    std::wstring path;
    std::vector<MenuItem> items;
    if (tab_ == IslandTab::Clipboard) {
        if (hit.kind == IslandHit::Kind::ClipboardRow) {
            const auto& entries = clipboard_.entries();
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
        } else if (hit.kind == IslandHit::Kind::ListSurface && ItemCountFor(tab_) > 0) {
            items.push_back(Action(L"清理全部剪贴板", IslandMenuCommand::Clear, true));
        } else {
            return false;
        }
    } else if (tab_ == IslandTab::Screenshots) {
        if (hit.kind == IslandHit::Kind::ScreenshotRow ||
            hit.kind == IslandHit::Kind::ScreenshotImage) {
            const auto& entries = screenshots_.entries();
            if (hit.index < 0 || hit.index >= static_cast<int>(entries.size())) {
                return false;
            }
            entry_id = entries[static_cast<size_t>(hit.index)].meta.id;
        } else if (hit.kind == IslandHit::Kind::ListSurface && ItemCountFor(tab_) > 0) {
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
            const auto& files = staging_.items();
            if (hit.index < 0 || hit.index >= static_cast<int>(files.size())) {
                return false;
            }
            path = files[static_cast<size_t>(hit.index)];
            // 选中跟随右键目标：避免高亮停在另一个格子上造成"操作了高亮项"的错觉
            selected_file_ = path;
            Refresh();
            items.push_back(Action(L"在文件夹中显示", IslandMenuCommand::RevealFile));
            items.push_back(Divider());
            items.push_back(Action(L"移除", IslandMenuCommand::Remove, true));
            items.push_back(Divider());
            items.push_back(Action(L"清理全部暂存", IslandMenuCommand::Clear, true));
        } else if (hit.kind == IslandHit::Kind::ListSurface && ItemCountFor(tab_) > 0) {
            items.push_back(Action(L"清理全部暂存", IslandMenuCommand::Clear, true));
        } else {
            return false;
        }
    }
    if (items.empty()) {
        return false;
    }

    POINT anchor = client;
    if (hwnd() == nullptr || ClientToScreen(hwnd(), &anchor) == FALSE) {
        return false;
    }
    const IslandTab tab = tab_;
    menu_->Open(anchor, std::move(items),
                [this, tab, entry_id, path](int command) {
                    ApplyMenuCommand(command, tab, entry_id, path);
                },
                MenuPlacement::AtAnchor);
    return true;
}

void IslandWindow::ApplyMenuCommand(int command, IslandTab tab, std::uint64_t entry_id,
                                    const std::wstring& path) {
    switch (static_cast<IslandMenuCommand>(command)) {
        case IslandMenuCommand::Copy:
            if (tab == IslandTab::Clipboard) {
                HandleClipboardClick(entry_id);
            } else {
                HandleScreenshotCopy(entry_id);
            }
            return;
        case IslandMenuCommand::Open: {
            if (entry_id == 0 || !actions_.open_path) {
                return;
            }
            const std::wstring file = screenshots_.FilePath(entry_id);
            if (!file.empty()) {
                actions_.open_path(file);
            }
            return;
        }
        case IslandMenuCommand::RevealFile: {
            if (tab == IslandTab::Files) {
                if (!path.empty() && actions_.reveal_path) {
                    actions_.reveal_path(path);
                }
                return;
            }
            if (entry_id == 0 || !actions_.reveal_path) {
                return;
            }
            const std::wstring file = screenshots_.FilePath(entry_id);
            if (!file.empty()) {
                actions_.reveal_path(file);
            }
            return;
        }
        case IslandMenuCommand::Remove:
            if (tab == IslandTab::Clipboard) {
                RemoveClipboardEntry(entry_id);
            } else if (tab == IslandTab::Screenshots) {
                RemoveScreenshotEntry(entry_id);
            } else if (!path.empty()) {
                // 暂存格移除统一收进右键菜单
                if (selected_file_ == path) {
                    selected_file_.clear();
                }
                if (actions_.remove_file) {
                    actions_.remove_file(path);
                }
            }
            return;
        case IslandMenuCommand::Clear:
            ClearList(tab);
            return;
    }
}

}  // namespace gw
