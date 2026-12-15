#include "ui/taskbar/dock_model.h"

#include "platform/app_identity.h"
#include "platform/shell_icon.h"

#include <algorithm>

namespace gw {
namespace {

bool SameKey(const std::wstring& left, const std::wstring& right) {
    return left.size() == right.size() && _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool SameRunningIdentity(const PinnedItem& item, const RunningApp& running) {
    if (SameKey(item.key, running.key)) {
        return true;
    }
    // 旧版固定项可能只记录了目标路径：.exe 目标本身就是可执行文件身份
    std::wstring exe = item.exe;
    if (exe.empty()) {
        const size_t dot = item.target.find_last_of(L'.');
        if (dot != std::wstring::npos &&
            _wcsicmp(item.target.c_str() + dot, L".exe") == 0) {
            exe = CanonicalPath(item.target);
        }
    }
    return SameAppIdentity(item.aumid, exe, running.aumid, running.exe_path);
}

}  // namespace

const RunningApp* FindRunningApp(const CatalogSnapshot& catalog,
                                 const std::wstring& aumid,
                                 const std::wstring& exe) {
    for (const auto& app : catalog.apps) {
        if (SameAppIdentity(aumid, exe, app.aumid, app.exe_path)) {
            return &app;
        }
    }
    return nullptr;
}

DockModel BuildDockModel(const PinnedStore& pinned,
                         const CatalogSnapshot* catalog,
                         IconCache& icons,
                         int icon_size) {
    DockModel model;
    std::vector<const RunningApp*> running;
    if (catalog != nullptr) {
        running.reserve(catalog->apps.size());
        for (const auto& app : catalog->apps) {
            running.push_back(&app);
        }
    }
    std::vector<bool> consumed(running.size(), false);

    for (const auto& item : pinned.items()) {
        DockApp app;
        app.key = item.key;
        app.name = item.name;
        app.target = item.target;
        app.aumid = item.aumid;
        app.exe = item.exe;
        app.pinned = true;
        app.pinned_index = model.pinned_count;
        for (size_t i = 0; i < running.size(); ++i) {
            if (!consumed[i] && SameRunningIdentity(item, *running[i])) {
                consumed[i] = true;
                app.running = true;
                app.windows = running[i]->windows;
                app.icon = running[i]->icon;
                app.exe = running[i]->exe_path;
                break;
            }
        }
        if (!app.icon) {
            app.icon = icons.Peek(IconKey(item.target, item.aumid, icon_size));
        }
        if (app.name.empty()) {
            app.name = L"应用";
        }
        model.apps.push_back(std::move(app));
        ++model.pinned_count;
    }

    for (size_t i = 0; i < running.size(); ++i) {
        if (consumed[i]) {
            continue;
        }
        DockApp app;
        app.key = running[i]->key;
        app.name = running[i]->name;
        // 打包应用的 exe 是宿主进程，启动与展示都应使用 AUMID，避免指向错误路径。
        app.target = running[i]->aumid.empty() ? running[i]->exe_path : std::wstring();
        app.aumid = running[i]->aumid;
        app.exe = running[i]->exe_path;
        app.icon = running[i]->icon;
        app.running = true;
        app.windows = running[i]->windows;
        if (app.name.empty()) {
            app.name = L"应用";
        }
        model.apps.push_back(std::move(app));
        ++model.running_count;
    }
    for (auto& app : model.apps) {
        app.icon_luminance = app.icon ? app.icon->luminance : 0.5f;
    }
    return model;
}

}  // namespace gw
