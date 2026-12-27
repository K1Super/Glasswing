#pragma once

#include "platform/storage/store_format.h"

#include <cstddef>
#include <string>
#include <vector>

namespace gw {

// 暂存数量上限：只记录路径，上限按面板可滚动浏览的合理容量设定。
// 超限时拒绝新增并保持既有条目不变，由调用方向用户给出明确反馈。
inline constexpr std::size_t kMaxStagingItems = 24;

// 新增结果必须区分重复与容量：两者都拒绝，但用户需要看到不同原因。
enum class StagingAddResult { Added, Duplicate, Full, Invalid };

// 一次批量拖入的汇总：界面按真实原因选择提示，不把重复报成容量已满。
struct StagingAddOutcome {
    int added{0};
    int duplicates{0};
    int rejected_full{0};

    bool operator==(const StagingAddOutcome& other) const = default;
};

// 文件暂存只保存引用路径，不复制内容；文件被移动或删除时由界面显式呈现状态。
class StagingStore {
public:
    store::ReadStatus Load(const std::wstring& path);
    bool Save() const;
    // 加载阶段探测的写权限：只读或被占用时本次会话拒绝保存。
    bool writable() const { return writable_; }
    std::vector<std::wstring> Serialize() const;

    const std::vector<std::wstring>& items() const { return items_; }
    bool full() const { return items_.size() >= kMaxStagingItems; }
    StagingAddResult Add(const std::wstring& path);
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
