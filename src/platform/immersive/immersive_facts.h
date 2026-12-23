#pragma once

// 沉浸探测的事实采集：读取前台链路、窗口表面与显示器信息。
// 只做系统查询，不持有线程、不判定、不发布快照；仅允许探测线程调用。
#include "platform/immersive/immersive_classifier.h"

#include <windows.h>

#include <array>

namespace gw {

// 前台候选链路层数：主候选加四层 owner。
inline constexpr int kForegroundLayerCount = 5;

// 单次采样的完整证据：判定输入与用于事件过滤的候选句柄。
// 候选数组预留覆盖层槽位，探测线程在会话事实补齐后追加覆盖层句柄。
inline constexpr int kEvidenceCandidateCount = kForegroundLayerCount + kSwitchOverlayClassCount;

struct CollectedEvidence {
    ImmersiveEvidence evidence;
    std::array<HWND, kEvidenceCandidateCount> candidates{};
    int candidate_count{0};
};

CollectedEvidence CollectImmersiveEvidence();

// 单个窗口的表面事实；无效窗口返回 valid=false。
WindowSurfaceFacts ReadSurfaceFacts(HWND window);

// 切换器覆盖层跟踪：缓存句柄并按需重扫，避免每次采样枚举全部顶层窗口。
// 仅允许探测线程调用。
class SwitchOverlayTracker {
public:
    // 校验缓存并返回当前是否存在有效覆盖层。
    // evidence_would_be_positive 为假时才允许条件重扫，正常全屏会话不产生枚举。
    bool Refresh(HWND foreground, bool evidence_would_be_positive);

    // 当前缓存的覆盖层句柄，用于事件过滤；包含暂不可见但句柄有效的窗口。
    int handles(std::array<HWND, kSwitchOverlayClassCount>* out) const;

    void Reset();

private:
    struct Entry {
        HWND hwnd{nullptr};
        uint32_t process_id{0};
    };
    std::array<Entry, kSwitchOverlayClassCount> entries_{};
};

}  // namespace gw
