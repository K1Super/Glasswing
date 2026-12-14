#pragma once

namespace gw::motion {

// 时间单位统一为秒，全部曲线仅由时间决定，与帧率无关
namespace timing {

// 微交互指数逼近的时间常数
constexpr float kMicroTimeConstant = 0.045f;

// 浮层入场时长与退场时长
constexpr float kRevealInSeconds = 0.26f;
constexpr float kRevealOutSeconds = 0.15f;
// 浮层入场起始缩放，浮层从入口位置生长而出
constexpr float kRevealStartScale = 0.34f;
// 内容不透明度在缩放进度到达该比例前完成淡入
constexpr float kRevealFadeAt = 0.62f;

// 任务栏滑入、滑出屏幕的时长
constexpr float kSlideInSeconds = 0.32f;
constexpr float kSlideOutSeconds = 0.2f;

}  // namespace timing

float ClampUnit(float value);

// 呈现退场不透明度：从收起瞬间的实际值按剩余比例衰减到 0。
// unit 为缓动后的退场进度；unit=0 时返回 alpha_from，不产生透明度跳变。
inline float RevealAlpha(float alpha_from, float unit) {
    return alpha_from * (1.0f - ClampUnit(unit));
}

float EaseOutCubic(float unit);
float EaseInCubic(float unit);
// 两端速度为零、起步比三次缓入更早发力的平滑曲线：
// 用于灵动岛三态形变，避免起步迟滞与 EaseOut 的瞬间冲刺
float SmoothStepUnit(float unit);

// 以秒计的线性进度，超出时长范围时截断到 [0, 1]
float ElapsedUnit(float elapsed_seconds, float duration_seconds);

// 与帧率无关的指数逼近，时间常数越小跟随越紧
float Approach(float current, float target, float delta_seconds, float time_constant);

// 阻尼弹簧从 from 携带初速度 initial_velocity 向 target 推进，返回 elapsed 时刻的位置
float SpringTravel(float elapsed_seconds,
                   float frequency_hz,
                   float damping_ratio,
                   float from,
                   float target,
                   float initial_velocity);

// 与 SpringTravel 同一时刻的速度，用于中途反向时把当前速度带入下一段运动
float SpringVelocity(float elapsed_seconds,
                     float frequency_hz,
                     float damping_ratio,
                     float from,
                     float target,
                     float initial_velocity);

// 按统一微交互时间常数逼近目标值，进入静止带时吸附到目标；返回是否仍在变化
bool SettleTo(float& value, float target, float delta_seconds, float epsilon = 0.004f);

}  // namespace gw::motion
