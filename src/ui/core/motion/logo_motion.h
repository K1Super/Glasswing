#pragma once

namespace gw {

// 徽记的完整交互动效：悬浮振翅、按压收翅、点击起飞与媒体播放律动。
// 所有形态都由时间推进，进入/离开与按压/释放都从当前形态与速度接续。
class LogoMotion {
public:
    // 每帧推进；返回是否仍在运动
    bool Step(double now_seconds, bool hovered, bool pressed, bool media_playing);
    // 叠加一次振翅脉冲，用于点击反馈与媒体播放节拍
    void Pulse(double now_seconds, float amplitude);
    // 自动复现一次完整的胶囊按压效果：按下脉冲 + 保持按压形态后释放
    void Press(double now_seconds);
    // 当前形态能量：正值展翅上抬，负值收翅下沉
    float energy() const { return energy_; }
    // 直接回到静止收拢态，用于窗口隐藏或重新呈现
    void Reset();

private:
    enum class Mode { Idle, Hover, Pressed, Media };

    static Mode DesiredMode(bool hovered, bool pressed, bool media_playing);
    void BeginSegment(Mode mode, double now_seconds);

    Mode mode_{Mode::Idle};
    bool segment_settled_{true};
    double segment_started_{0.0};
    float segment_from_{0.0f};
    float segment_velocity_from_{0.0f};
    float segment_target_{0.0f};
    float segment_frequency_{0.0f};
    float segment_damping_{0.0f};
    float stance_{0.0f};
    float stance_velocity_{0.0f};
    bool pulse_active_{false};
    double pulse_started_{0.0};
    float pulse_from_{0.0f};
    float pulse_velocity_from_{0.0f};
    float pulse_{0.0f};
    float pulse_velocity_{0.0f};
    bool press_replay_{false};
    double press_replay_until_{0.0};
    float energy_{0.0f};
};

// 脉冲强度按形态峰值标定：点击需要完整起飞振翅，媒体节拍只做轻振
inline constexpr float kLogoClickPulse = 0.95f;
inline constexpr float kLogoMediaPulse = 0.62f;
// 自动按压复现的保持时长：对应一次干脆点击的按下阶段
inline constexpr float kLogoPressHoldSeconds = 0.12f;

}  // namespace gw
