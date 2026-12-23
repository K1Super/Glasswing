#include "ui/core/motion/motion.h"

#include <cmath>

namespace gw::motion {
namespace {

// 弹簧通解由两项组成：行程项从起点驶向目标且初速度为零，
// 冲量项初位移为零且初速度为一，任意初值都是这两项的线性组合
struct SpringTerms {
    float travel;
    float travel_rate;
    float impulse;
    float impulse_rate;
};

SpringTerms SpringTermsAt(float elapsed_seconds, float frequency_hz, float damping_ratio) {
    if (!(elapsed_seconds > 0.0f)) {
        return {0.0f, 0.0f, 0.0f, 1.0f};
    }
    if (!(frequency_hz > 0.0f)) {
        return {1.0f, 0.0f, 0.0f, 0.0f};
    }
    const float omega = 6.2831853f * frequency_hz;
    const float decay = std::exp(-damping_ratio * omega * elapsed_seconds);
    if (damping_ratio < 1.0f) {
        const float damped = omega * std::sqrt(1.0f - damping_ratio * damping_ratio);
        const float phase = damped * elapsed_seconds;
        const float slope = damping_ratio * omega / damped;
        const float cosine = std::cos(phase);
        const float sine = std::sin(phase);
        return {1.0f - decay * (cosine + slope * sine),
                (omega * omega / damped) * decay * sine,
                decay * sine / damped,
                decay * (cosine - slope * sine)};
    }
    if (damping_ratio == 1.0f) {
        const float product = omega * elapsed_seconds;
        return {1.0f - decay * (1.0f + product),
                omega * omega * elapsed_seconds * decay,
                elapsed_seconds * decay,
                decay * (1.0f - product)};
    }
    const float real = omega * std::sqrt(damping_ratio * damping_ratio - 1.0f);
    const float lead = 0.5f * (1.0f + damping_ratio * omega / real);
    const float lag = 1.0f - lead;
    const float slow = std::exp((-damping_ratio * omega + real) * elapsed_seconds);
    const float fast = std::exp((-damping_ratio * omega - real) * elapsed_seconds);
    const float decayed_cosine = 0.5f * (slow + fast);
    const float decayed_sine = 0.5f * (slow - fast);
    return {1.0f - lead * slow - lag * fast,
            (omega * omega / real) * decayed_sine,
            decayed_sine / real,
            decayed_cosine - damping_ratio * omega * decayed_sine / real};
}

}  // namespace

float ClampUnit(float value) {
    if (!(value > 0.0f)) {
        return 0.0f;
    }
    return value < 1.0f ? value : 1.0f;
}

float EaseOutCubic(float unit) {
    const float t = ClampUnit(unit);
    const float rest = 1.0f - t;
    return 1.0f - rest * rest * rest;
}

float EaseInCubic(float unit) {
    const float t = ClampUnit(unit);
    return t * t * t;
}

float SmoothStepUnit(float unit) {
    const float t = ClampUnit(unit);
    return t * t * (3.0f - 2.0f * t);
}

float ElapsedUnit(float elapsed_seconds, float duration_seconds) {
    if (!(duration_seconds > 0.0f)) {
        return 1.0f;
    }
    return ClampUnit(elapsed_seconds / duration_seconds);
}

float Approach(float current, float target, float delta_seconds, float time_constant) {
    if (!(time_constant > 0.0f)) {
        return target;
    }
    const float blend = 1.0f - std::exp(-delta_seconds / time_constant);
    return current + (target - current) * blend;
}

bool SettleTo(float& value, float target, float delta_seconds, float epsilon) {
    value = Approach(value, target, delta_seconds, timing::kMicroTimeConstant);
    if (std::fabs(value - target) < epsilon) {
        value = target;
        return false;
    }
    return true;
}

float SpringTravel(float elapsed_seconds,
                   float frequency_hz,
                   float damping_ratio,
                   float from,
                   float target,
                   float initial_velocity) {
    const SpringTerms terms = SpringTermsAt(elapsed_seconds, frequency_hz, damping_ratio);
    return from + (target - from) * terms.travel + initial_velocity * terms.impulse;
}

float SpringVelocity(float elapsed_seconds,
                     float frequency_hz,
                     float damping_ratio,
                     float from,
                     float target,
                     float initial_velocity) {
    const SpringTerms terms = SpringTermsAt(elapsed_seconds, frequency_hz, damping_ratio);
    return (target - from) * terms.travel_rate + initial_velocity * terms.impulse_rate;
}

}  // namespace gw::motion
