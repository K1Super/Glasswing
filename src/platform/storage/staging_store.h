#pragma once

#include "platform/storage/store_format.h"

#include <string>
#include <vector>

namespace gw {

// 文件暂存只保存引用路径，不复制内容；文件被移动或删除时由界面显式呈现状态。
class StagingStore {
public:
    store::ReadStatus Load(const std::wstring& path);
    bool Save() const;
    // 加载阶段探测的写权限：只读或被占用时本次会话拒绝保存。
    bool writable() const { return writable_; }
    std::vector<std::wstring> Serialize() const;

    const std::vector<std::wstring>& items() const { return items_; }
    bool Add(const std::wstring& path);
    bool Remove(const std::wstring& path);
    void Clear();

    void SetItemsForTest(std::vector<std::wstring> items) { items_ = std::move(items); }
    void SetPathForTest(const std::wstring& path) { path_ = path; }

private:
    std::vector<std::wstring> items_;
    std::wstring path_;
    mutable bool writable_{true};
    mutable bool index_ok_{false};
};

}  // namespace gw
