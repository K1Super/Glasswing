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
    std::wstring appearance{L"glass"};
    // 语言源：system / zh / en；缺失或未知值按跟随系统处理
    std::wstring language{L"system"};

    store::ReadStatus Load(const std::wstring& path);
    bool Save(const std::wstring& path) const;
    // 加载阶段探测的写权限：只读或被占用时本次会话拒绝保存。
    bool writable() const { return writable_; }
    std::vector<std::wstring> Serialize() const;

private:
    mutable bool writable_{true};
    mutable bool index_ok_{false};
};

}  // namespace gw
