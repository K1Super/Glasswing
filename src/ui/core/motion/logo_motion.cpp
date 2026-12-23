#include "ui/core/motion/logo_motion.h"

#include "ui/core/motion/motion.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 各状态的目标形态：悬停停在半展翅姿态，按压收拢并轻微下沉，媒体播放保持轻展翅
constexpr float kIdleEnergy = 0.0f;
constexpr float kHoverEnergy = 0.78f;
constexpr float kPressedEnergy = -0.6f;
constexpr float kMediaEnergy = 0.36f;

// 悬停与媒体展开用低阻尼，翅膀冲过落点再收回，形成连续振翅而不是单次位移
constexpr float kHoverFrequency = 2.6f;
constexpr float kHoverDamping = 0.3f;
constexpr float kMediaFrequency = 2.2f;
constexpr float kMediaDamping = 0.6f;
// 按压与收回用高阻尼，翅膀干脆收拢，不反复弹跳
constexpr float kPressedFrequency = 5.0f;
constexpr float kPressedDamping = 0.9f;
constexpr float kIdleFrequency = 3.0f;
constexpr float kIdleDamping = 0.94f;

// 进入悬停与播放态时自动叠加的振翅幅度
constexpr float kHoverEntryPulse = 0.5f;
constexpr float kMediaEntryPulse = 0.5f;

// 脉冲弹簧：从当前形态接续初速度，点击与媒体节拍共用同一条振翅曲线
constexpr float kPulseFrequency = 3.1f;
constexpr float kPulseDamping = 0.32f;
// 峰值响应系数：v0 = 峰值 / 28，脉冲强度按可见形态峰值标定
constexpr float kPulseVelocityScale = 28.0f;

constexpr float kSettleEpsilon = 0.004f;
constexpr float kRestVelocity = 0.02f;
constexpr float kPulseSettleEpsilon = 0.003f;
constexpr float kPulseRestVelocity = 0.05f;
constexpr float kEnergyMax = 1.55f;
constexpr float kEnergyMin = -0.8f;

}  // namespace

LogoMotion::Mode LogoMotion::DesiredMode(bool hovered, bool pressed, bool media_playing) {
    if (pressed) {
        return Mode::Pressed;
    }
    if (hovered) {
        return Mode::Hover;
    }
    if (media_playing) {
        return Mode::Media;
    }
    return Mode::Idle;
}

void LogoMotion::Reset() {
    mode_ = Mode::Idle;
    segment_settled_ = true;
    segment_started_ = 0.0;
    segment_from_ = 0.0f;
    segment_velocity_from_ = 0.0f;
    segment_target_ = 0.0f;
    segment_frequency_ = 0.0f;
    segment_damping_ = 0.0f;
    stance_ = 0.0f;
    stance_velocity_ = 0.0f;
    pulse_active_ = false;
    pulse_started_ = 0.0;
    pulse_from_ = 0.0f;
    pulse_velocity_from_ = 0.0f;
    pulse_ = 0.0f;
    pulse_velocity_ = 0.0f;
    press_replay_ = false;
    press_replay_until_ = 0.0;
    energy_ = 0.0f;
}

void LogoMotion::BeginSegment(Mode mode, double now_seconds) {
    mode_ = mode;
    segment_settled_ = false;
    segment_started_ = now_seconds;
    segment_from_ = stance_;
    segment_velocity_from_ = stance_velocity_;
    switch (mode) {
        case Mode::Pressed:
            segment_target_ = kPressedEnergy;
            segment_frequency_ = kPressedFrequency;
            segment_damping_ = kPressedDamping;
            break;
        case Mode::Hover:
            segment_target_ = kHoverEnergy;
            segment_frequency_ = kHoverFrequency;
            segment_damping_ = kHoverDamping;
            break;
        case Mode::Media:
            segment_target_ = kMediaEnergy;
            segment_frequency_ = kMediaFrequency;
            segment_damping_ = kMediaDamping;
            break;
        case Mode::Idle:
        default:
            segment_target_ = kIdleEnergy;
            segment_frequency_ = kIdleFrequency;
            segment_damping_ = kIdleDamping;
            break;
    }
}

void LogoMotion::Pulse(double now_seconds, float amplitude) {
    // 在现有脉冲速度上继续叠加，快速重复点击不会打断已经展开的翅膀
    pulse_from_ = pulse_;
    pulse_velocity_from_ = pulse_velocity_ + amplitude * kPulseVelocityScale;
    pulse_started_ = now_seconds;
    pulse_active_ = true;
}

void LogoMotion::Press(double now_seconds) {
    // 与胶囊按下同源：先叠加点击脉冲，再保持按压形态一段固定时长后释放
    press_replay_ = true;
    press_replay_until_ = now_seconds + static_cast<double>(kLogoPressHoldSeconds);
    Pulse(now_seconds, kLogoClickPulse);
}

bool LogoMotion::Step(double now_seconds, bool hovered, bool pressed, bool media_playing) {
    if (press_replay_ && now_seconds >= press_replay_until_) {
        press_replay_ = false;
    }
    const bool replay_pressed = press_replay_;
    const Mode desired = DesiredMode(hovered, pressed || replay_pressed, media_playing);
    if (desired != mode_) {
        const Mode previous = mode_;
        BeginSegment(desired, now_seconds);
        // 进入悬停与播放态是徽记主动示人的时刻，自动补一次振翅；
        // 按压释放已有独立的点击脉冲，不能与入场振翅叠加成一次过猛的扑动
        if (desired == Mode::Hover && previous != Mode::Hover && previous != Mode::Pressed) {
            Pulse(now_seconds, kHoverEntryPulse);
        } else if (desired == Mode::Media && previous == Mode::Idle) {
            Pulse(now_seconds, kMediaEntryPulse);
        }
    }
    // 按压复现保持期间即使姿态已收敛也继续推进帧循环，确保按时释放
    bool busy = replay_pressed;
    if (!segment_settled_) {
        const float elapsed = static_cast<float>(now_seconds - segment_started_);
        stance_ = motion::SpringTravel(elapsed,
                                       segment_frequency_,
                                       segment_damping_,
                                       segment_from_,
                                       segment_target_,
                                       segment_velocity_from_);
        stance_velocity_ = motion::SpringVelocity(elapsed,
                                                  segment_frequency_,
                                                  segment_damping_,
                                                  segment_from_,
                                                  segment_target_,
                                                  segment_velocity_from_);
        segment_settled_ = std::fabs(stance_ - segment_target_) < kSettleEpsilon &&
                           std::fabs(stance_velocity_) < kRestVelocity;
        if (segment_settled_) {
            stance_ = segment_target_;
            stance_velocity_ = 0.0f;
        } else {
            busy = true;
        }
    }
    if (pulse_active_) {
        const float elapsed = static_cast<float>(now_seconds - pulse_started_);
        pulse_ = motion::SpringTravel(elapsed,
                                      kPulseFrequency,
                                      kPulseDamping,
                                      pulse_from_,
                                      0.0f,
                                      pulse_velocity_from_);
        pulse_velocity_ = motion::SpringVelocity(elapsed,
                                                 kPulseFrequency,
                                                 kPulseDamping,
                                                 pulse_from_,
                                                 0.0f,
                                                 pulse_velocity_from_);
        pulse_active_ = std::fabs(pulse_) >= kPulseSettleEpsilon ||
                        std::fabs(pulse_velocity_) >= kPulseRestVelocity;
        if (pulse_active_) {
            busy = true;
        } else {
            pulse_ = 0.0f;
            pulse_velocity_ = 0.0f;
        }
    }
    energy_ = std::clamp(stance_ + pulse_, kEnergyMin, kEnergyMax);
    return busy;
}

}  // namespace gw
