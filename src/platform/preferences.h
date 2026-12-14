#pragma once

#include <string>
#include <vector>

namespace gw {

// 界面可见性偏好：只保存用户显式切换过的开关，缺失值按可见处理。
struct Preferences {
    bool dock_visible{true};
    bool island_visible{true};

    bool Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;
    std::vector<std::wstring> Serialize() const;
};

}  // namespace gw
