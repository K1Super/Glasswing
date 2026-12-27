#pragma once

// 唤醒收敛策略：睡眠期间不补帧，瞬态动画直接落位、速度归零。
// 只有确实在进行中的瞬态才需要写入，闲置状态不做无意义的指示赋值；
// 悬停与模型刷新始终按真实指针与目录重算，避免残留睡眠前的悬停目标。
namespace gw {

struct ResumeSettlement {
    bool snap_width{false};
    bool stop_entrance{false};
    bool clear_launch{false};
    bool zero_velocity{false};
    bool refresh_hover{true};
    bool refresh_model{true};

    bool operator==(const ResumeSettlement& other) const = default;
};

inline ResumeSettlement ResolveResumeSettlement(bool width_animating,
                                                bool entrance_active,
                                                bool launch_animating,
                                                bool velocity_active) {
    ResumeSettlement plan;
    plan.snap_width = width_animating;
    plan.stop_entrance = entrance_active;
    plan.clear_launch = launch_animating;
    plan.zero_velocity = velocity_active;
    return plan;
}

}  // namespace gw
