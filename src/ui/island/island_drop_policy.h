#pragma once

// 暂存拖出准入：文件状态缓存是唯一事实源，未命中（Unknown）按可尝试处理，
// 只有明确 Missing 才拒绝拖出并给出可见提示。网络路径断开与本地文件消失
// 都表现为文件属性不可读，因此共用同一拒绝分支，不在界面线程做同步探测。
#include "platform/storage/file_status.h"

namespace gw {

struct StagingDragGate {
    bool allow{true};
    bool report_missing{false};

    bool operator==(const StagingDragGate& other) const = default;
};

inline StagingDragGate ResolveStagingDragGate(FileStatusCache::State state) {
    if (state == FileStatusCache::State::Missing) {
        return StagingDragGate{false, true};
    }
    return StagingDragGate{true, false};
}

}  // namespace gw
