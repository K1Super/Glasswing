#pragma once

#include "platform/icon_cache.h"
#include "platform/pinned_store.h"
#include "platform/window_catalog.h"
#include "ui/core/image.h"

#include <memory>
#include <string>
#include <vector>

namespace gw {

struct DockApp {
    std::wstring key;
    std::wstring name;
    std::wstring target;
    std::wstring aumid;
    // 可执行文件身份证据：固定项与运行中应用跨身份形式配对时使用。
    std::wstring exe;
    ImageRef icon;
    // 图标平均线性亮度：低对比场景下用于判定是否需要反向衬底。
    float icon_luminance{0.5f};
    bool pinned{false};
    bool running{false};
    // 该应用当前拥有前台窗口：原生任务栏用更宽更亮的运行指示表达
    bool active{false};
    int pinned_index{-1};
    std::vector<RunningWindow> windows;
};

struct DockModel {
    std::vector<DockApp> apps;
    int pinned_count{0};
    int running_count{0};

    bool empty() const { return apps.empty(); }
};

// 固定项与运行中应用按稳定身份合并：固定项保持用户顺序，未固定的应用追加在后。
DockModel BuildDockModel(const PinnedStore& pinned,
                         const CatalogSnapshot* catalog,
                         IconCache& icons,
                         int icon_size);

// 在运行目录中按身份证据查找应用；未找到返回 nullptr。
const RunningApp* FindRunningApp(const CatalogSnapshot& catalog,
                                 const std::wstring& aumid,
                                 const std::wstring& exe);

}  // namespace gw
