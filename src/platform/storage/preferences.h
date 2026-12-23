#pragma once

#include "platform/storage/store_format.h"

#include <string>
#include <vector>

namespace gw {

// 界面可见性偏好：只保存用户显式切换过的开关，缺失值按可见处理。
struct Preferences {
    bool dock_visible{true};
    bool island_visible{true};
    // 主题以稳定的字符串键持久化，平台层不依赖界面层的枚举定义。
    std::wstring appearance{L"adaptive"};

    store::ReadStatus Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;
    std::vector<std::wstring> Serialize() const;
};

}  // namespace gw
