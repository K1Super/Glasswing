#pragma once

// 灵动岛可用态与展示仲裁：纯枚举与纯函数，供应用层、协调器与单测共用。
namespace gw {

enum class IslandAvailability { Disabled, Pending, Clear, Suppressed };

constexpr IslandAvailability ResolveIslandAvailability(bool enabled,
                                                       bool settled,
                                                       bool suppressed) {
    if (!enabled) {
        return IslandAvailability::Disabled;
    }
    if (!settled) {
        return IslandAvailability::Pending;
    }
    return suppressed ? IslandAvailability::Suppressed : IslandAvailability::Clear;
}

constexpr bool IslandPresentationAllowed(bool preference_visible,
                                         bool exiting,
                                         bool drag_out_active,
                                         IslandAvailability availability) {
    return preference_visible && !exiting && !drag_out_active &&
           availability == IslandAvailability::Clear;
}

// 环境光探针恢复与协调器待停用完成的统一门槛：
// 必须基于最新快照确认无抑制且无主屏实际占用；暂停可由实时占用立即触发，恢复不得被单帧负向绕过。
constexpr bool CanResumeIslandProbe(bool snapshot_settled,
                                    bool snapshot_suppressed,
                                    bool snapshot_session_occluding) {
    return snapshot_settled && !snapshot_suppressed && !snapshot_session_occluding;
}

enum class IslandOpenAction { Ignore, BeginProbe, AwaitPending, ShowAndExpand };

struct IslandOpenDecision {
    IslandOpenAction action{IslandOpenAction::Ignore};
    // 仅 Clear 且偏好隐藏时为 true；其余路径绝不改写偏好
    bool persist_preference{false};
};

constexpr IslandOpenDecision DecideIslandOpenRequest(IslandAvailability availability,
                                                     bool preference_visible,
                                                     bool exiting) {
    if (exiting) {
        return {};
    }
    switch (availability) {
        case IslandAvailability::Disabled:
            return {IslandOpenAction::BeginProbe, false};
        case IslandAvailability::Pending:
            return {IslandOpenAction::AwaitPending, false};
        case IslandAvailability::Clear:
            return {IslandOpenAction::ShowAndExpand, !preference_visible};
        case IslandAvailability::Suppressed:
            return {};
    }
    return {};
}

}  // namespace gw
