// 灵动岛右键操作面板职责：把卡片与列表级动作翻译成共享玻璃菜单的条目，
// 菜单窗口由应用层创建并挂载，本文件只负责内容、定位与命令分发。
#include "ui/island/island_menu_controller.h"
#include "ui/island/island_window.h"

#include "ui/overlay/menu_window.h"

#include "base/i18n/strings.h"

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
    CopyPath,
    CutPath,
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

// 清理全部不可撤销：就地确认，首次点击只切换文案，再次点击才真正执行
MenuItem ClearAction(const std::wstring& label) {
    MenuItem item = Action(label, IslandMenuCommand::Clear, true);
    item.requires_confirmation = true;
    item.confirm_label = i18n::Text(i18n::StringId::MenuClearConfirm);
    return item;
}

// 菜单条目按语义构建：指针右键与键盘入口共用同一来源，
// 语言切换时菜单窗口通过供应方再次调用本函数就地重建文案
std::vector<MenuItem> BuildItems(IslandTab tab, bool has_entry, bool path_clipboard) {
    std::vector<MenuItem> items;
    if (tab == IslandTab::Clipboard) {
        if (has_entry) {
            items.push_back(Action(i18n::Text(i18n::StringId::MenuCopy), IslandMenuCommand::Copy));
            items.push_back(Divider());
            items.push_back(
                Action(i18n::Text(i18n::StringId::MenuRemove), IslandMenuCommand::Remove, true));
            items.push_back(Divider());
        }
        items.push_back(ClearAction(i18n::Text(i18n::StringId::MenuClearClipboard)));
    } else if (tab == IslandTab::Screenshots) {
        if (has_entry) {
            items.push_back(Action(i18n::Text(i18n::StringId::MenuCopy), IslandMenuCommand::Copy));
            // 查看直接交给系统默认照片查看器
            items.push_back(Action(i18n::Text(i18n::StringId::MenuView), IslandMenuCommand::Open));
            items.push_back(Action(i18n::Text(i18n::StringId::MenuRevealInFolder),
                                   IslandMenuCommand::RevealFile));
            items.push_back(Divider());
            items.push_back(Action(i18n::Text(i18n::StringId::MenuDeleteScreenshot),
                                   IslandMenuCommand::Remove, true));
            items.push_back(Divider());
        }
        items.push_back(ClearAction(i18n::Text(i18n::StringId::MenuClearScreenshots)));
    } else {
        if (has_entry) {
            if (path_clipboard) {
                // 键盘替代拖出的两条主路径：放入剪贴板复制/剪切，或定位后手动处理
                items.push_back(
                    Action(i18n::Text(i18n::StringId::MenuCopyFile), IslandMenuCommand::CopyPath));
                items.push_back(
                    Action(i18n::Text(i18n::StringId::MenuCutFile), IslandMenuCommand::CutPath));
                items.push_back(Divider());
            }
            items.push_back(Action(i18n::Text(i18n::StringId::MenuRevealInFolder),
                                   IslandMenuCommand::RevealFile));
            items.push_back(Divider());
            items.push_back(
                Action(i18n::Text(i18n::StringId::MenuRemove), IslandMenuCommand::Remove, true));
            items.push_back(Divider());
        }
        items.push_back(ClearAction(i18n::Text(i18n::StringId::MenuClearStaging)));
    }
    return items;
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
    bool has_entry = false;
    const bool path_clipboard = false;
    const IslandTab tab = domains_.content.tab_;
    if (tab == IslandTab::Clipboard) {
        if (hit.kind == IslandHit::Kind::ClipboardRow) {
            const auto& entries = services_.clipboard.entries();
            if (hit.index < 0 || hit.index >= static_cast<int>(entries.size())) {
                return false;
            }
            entry_id = entries[static_cast<size_t>(hit.index)].id;
            has_entry = true;
        } else if (hit.kind != IslandHit::Kind::ContentSurface ||
                   peers_.content_controller->ItemCountFor(tab) <= 0) {
            return false;
        }
    } else if (tab == IslandTab::Screenshots) {
        if (hit.kind == IslandHit::Kind::ScreenshotRow ||
            hit.kind == IslandHit::Kind::ScreenshotImage) {
            const auto& entries = services_.screenshots.entries();
            if (hit.index < 0 || hit.index >= static_cast<int>(entries.size())) {
                return false;
            }
            entry_id = entries[static_cast<size_t>(hit.index)].meta.id;
            has_entry = true;
        } else if (hit.kind != IslandHit::Kind::ContentSurface ||
                   peers_.content_controller->ItemCountFor(tab) <= 0) {
            return false;
        }
    } else {
        // 暂存页与「最近复制」同一设计：格子操作与清空全部收进右键面板
        if (hit.kind == IslandHit::Kind::FileCell) {
            const auto& files = services_.staging.items();
            if (hit.index < 0 || hit.index >= static_cast<int>(files.size())) {
                return false;
            }
            path = files[static_cast<size_t>(hit.index)];
            has_entry = true;
        } else if (hit.kind != IslandHit::Kind::ContentSurface ||
                   peers_.content_controller->ItemCountFor(tab) <= 0) {
            return false;
        }
    }
    std::vector<MenuItem> items = BuildItems(tab, has_entry, path_clipboard);
    if (items.empty()) {
        return false;
    }

    POINT anchor = client;
    if (host_.window_handle() == nullptr || ClientToScreen(host_.window_handle(), &anchor) == FALSE) {
        return false;
    }
    // 命令回调可能晚于窗口销毁：只捕获弱令牌，失效后直接丢弃
    const auto lifetime = lifetime_.token();
    domains_.menu_session.menu_->Open(
        anchor, std::move(items),
        [this, lifetime, tab, entry_id, path](int command) {
            if (!TokenAlive(lifetime)) {
                return;
            }
            peers_.menu_controller->ApplyMenuCommand(command, tab, entry_id, path);
        },
        MenuPlacement::AtAnchor,
        [tab, has_entry, path_clipboard] { return BuildItems(tab, has_entry, path_clipboard); });
    return true;
}

bool IslandMenuController::OpenKeyboardMenu() {
    if (domains_.menu_session.menu_ == nullptr ||
        domains_.presentation.state_ != IslandState::Expanded) {
        return false;
    }
    const int index = domains_.gesture.keyboard_index_;
    if (index < 0) {
        return false;
    }
    std::uint64_t entry_id = 0;
    std::wstring path;
    bool has_entry = false;
    bool path_clipboard = false;
    const IslandTab tab = domains_.content.tab_;
    if (tab == IslandTab::Clipboard) {
        const auto& entries = services_.clipboard.entries();
        if (index >= static_cast<int>(entries.size())) {
            return false;
        }
        entry_id = entries[static_cast<size_t>(index)].id;
        has_entry = true;
    } else if (tab == IslandTab::Screenshots) {
        const auto& entries = services_.screenshots.entries();
        if (index >= static_cast<int>(entries.size())) {
            return false;
        }
        entry_id = entries[static_cast<size_t>(index)].meta.id;
        has_entry = true;
    } else {
        const auto& files = services_.staging.items();
        if (index >= static_cast<int>(files.size())) {
            return false;
        }
        path = files[static_cast<size_t>(index)];
        has_entry = true;
        path_clipboard = true;
    }
    std::vector<MenuItem> items = BuildItems(tab, has_entry, path_clipboard);
    if (items.empty()) {
        return false;
    }
    const RECT rect = host_.window_rect();
    // 键盘触发没有指针位置：锚定面板中心，由菜单自身做越界夹取
    const POINT anchor{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
    const auto lifetime = lifetime_.token();
    domains_.menu_session.menu_->Open(
        anchor, std::move(items),
        [this, lifetime, tab, entry_id, path](int command) {
            if (!TokenAlive(lifetime)) {
                return;
            }
            peers_.menu_controller->ApplyMenuCommand(command, tab, entry_id, path);
        },
        MenuPlacement::AtAnchor,
        [tab, has_entry, path_clipboard] { return BuildItems(tab, has_entry, path_clipboard); });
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
        case IslandMenuCommand::CopyPath:
            if (!path.empty() && services_.actions->copy_path_clipboard) {
                services_.actions->copy_path_clipboard(path, false);
            }
            return;
        case IslandMenuCommand::CutPath:
            if (!path.empty() && services_.actions->copy_path_clipboard) {
                services_.actions->copy_path_clipboard(path, true);
            }
            return;
    }
}

}  // namespace gw
