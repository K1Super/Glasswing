#pragma once

#include <vector>

namespace gw {

enum class EntranceDirection { Enter, Exit };

// 入场与退场的时间线参数：时长集中在本结构，窗口层只引用同一组设定，
// 禁止在窗口实现里散落时长常量。
struct EntranceSpec {
    float shell_ms{300.0f};
    float content_delay_ms{90.0f};
    float content_ms{180.0f};
    // 退场内容淡出独立于入场：内容必须先隐去，壳体才收回
    float content_exit_ms{110.0f};
    float item_stagger_ms{16.0f};
    int item_stagger_max{10};
    // 退场时壳体相对内容延迟启动；被中断后反向的退场立即启动
    float shell_delay_ms{60.0f};
    // 退场壳体独立时长；非正值回退 shell_ms，避免入场与退场共用同一行程节奏
    float exit_shell_ms{0.0f};
};

struct EntrancePhases {
    float shell{0.0f};
    float content{0.0f};
    float elapsed_seconds{0.0f};
    bool finished{true};
};

// 单个窗口的入场/退场时间线：壳体位移、内容透明度与逐格错峰由同一时间轴推导，
// 反向时从当前值接续，不退回到端点重播
class EntranceTimeline {
public:
    explicit EntranceTimeline(EntranceSpec spec = {});

    // time_scale 用于关机等需要压缩全部时长的场景
    void Start(EntranceDirection direction, double now, bool animate, float time_scale = 1.0f);
    // 从当前进度反向：item_count 用于快照退场瞬间的逐格亮度，保证退场不跳变；
    // time_scale 与 Start 一致，用于压缩反向行程的全部时长
    void Reverse(double now, int item_count, float time_scale = 1.0f);
    void Stop();
    EntrancePhases Sample(double now) const;
    // 退场时间线壳体剩余秒数，用于与滑动收回终点对齐；非退场或已完成返回 0
    float RemainingShellSeconds(double now) const;
    // 指定图标的入场程度：按错峰间隔推进；退场时以反向快照为基础随内容衰减
    float ItemProgress(int index, const EntrancePhases& phases) const;
    bool active() const { return active_; }
    EntranceDirection direction() const { return direction_; }

private:
    float EnterItemProgress(int index, float elapsed_seconds) const;

    EntranceSpec spec_;
    EntranceDirection direction_{EntranceDirection::Enter};
    bool active_{false};
    // 本次运动是否由中断反向而来：反向退场跳过壳体延迟，立即开始收回
    bool reversed_{false};
    double started_{0.0};
    float from_shell_{0.0f};
    float from_content_{0.0f};
    float shell_duration_ms_{0.0f};
    float content_duration_ms_{0.0f};
    float content_delay_ms_{0.0f};
    float shell_delay_ms_{0.0f};
    float content_snapshot_{1.0f};
    std::vector<float> item_snapshot_;
};

}  // namespace gw
