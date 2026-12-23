#pragma once

#include "platform/storage/store_format.h"

#include <string>
#include <vector>

namespace gw {

struct PinnedItem {
    std::wstring key;
    std::wstring name;
    std::wstring target;
    std::wstring aumid;
    // 解析后的可执行文件身份：固定项与运行中应用配对的身份证据之一。
    std::wstring exe;

    bool operator==(const PinnedItem& other) const = default;
};

// 任务栏固定项存储：顺序即呈现顺序，写入原子化，任何解析失败只丢弃损坏行。
class PinnedStore {
public:
    store::ReadStatus Load(const std::wstring& path);
    bool Save() const;
    // 加载阶段探测的写权限：只读或被占用时本次会话拒绝保存。
    bool writable() const { return writable_; }
    // 序列化为行快照：持久化调度在工作线程只写快照，不读取界面线程状态
    std::vector<std::wstring> Serialize() const;

    const std::vector<PinnedItem>& items() const { return items_; }
    int IndexOf(const std::wstring& key) const;
    // 已存在时移到末尾并返回 false，表示顺序发生变化但未新增。
    bool Add(const PinnedItem& item);
    // 拖入指定位置：不存在则插入；已存在则移动到该位置。
    bool Insert(const PinnedItem& item, int index);
    bool Remove(const std::wstring& key);
    bool Move(int from, int to);
    void Clear();

    // 测试与导入使用：直接替换内容，不写盘。
    void SetItemsForTest(std::vector<PinnedItem> items) { items_ = std::move(items); }
    void SetPathForTest(const std::wstring& path) { path_ = path; }
    const std::wstring& path() const { return path_; }

private:
    // 同一应用不得以两种身份形式各存一项：键相同或身份证据一致都视为已存在。
    int IndexOfIdentity(const PinnedItem& item) const;

    std::vector<PinnedItem> items_;
    std::wstring path_;
    mutable bool writable_{true};
    mutable bool index_ok_{false};
};

}  // namespace gw
