// 播放态频谱条的动效采样：三层非整数比正弦按条序错相叠加，
// 再乘中轴能量包络与极慢呼吸。全部量都是时间的解析函数，
// 任意帧率下采样结果一致，不存在状态累积与相位跳变。
#include "ui/core/motion/spectrum_motion.h"

#include <algorithm>
#include <cmath>

namespace gw::motion {
namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;
constexpr double kPi = 3.141592653589793238462643383279;

// 三层律动频率互不整除：主律动约 81 拍/分，另两层提供非周期细节，
// 长时间观看不会回到同一条轨迹
constexpr double kPrimaryRate = 1.35;
constexpr double kSecondaryRate = 2.10;
constexpr double kTertiaryRate = 3.10;

// 三层权重之和 0.39：叠加后理论峰值 0.89、谷值 0.11，
// 不与可见区间两端相切，因此不会出现平顶或停滞
constexpr double kPrimaryWeight = 0.24;
constexpr double kSecondaryWeight = 0.10;
constexpr double kTertiaryWeight = 0.05;

// 静息基线：正弦围绕它摆动，条在任何时刻都保有能量
constexpr double kBaseLevel = 0.50;

// 条序相位步进：相邻条错开固定角度，整体呈现从左向右的连续波峰
constexpr double kPrimaryDrift = 0.85;
constexpr double kSecondaryDrift = 1.31;
constexpr double kTertiaryDrift = 1.73;

// 中轴能量包络：两侧条低于中心条，视觉重心稳定在图标中心
constexpr double kEdgeFloor = 0.78;

// 极慢呼吸：整体能量在长周期内轻微起伏，避免节奏板结。
// 深度与三层权重之和共同决定峰值上限，必须留出足够余量，任何时刻都不触及区间上界
constexpr double kBreathRate = 0.083;
constexpr double kBreathDepth = 0.045;
constexpr double kBreathPhase = 0.6;

}  // namespace

int SampleSpectrumBars(double time_seconds, int count, float* out) {
    if (out == nullptr || count <= 0) {
        return 0;
    }
    const int bars = std::min(count, kSpectrumBars);
    const double breath = 1.0 + kBreathDepth * std::sin(kTwoPi * kBreathRate * time_seconds + kBreathPhase);
    for (int index = 0; index < bars; ++index) {
        // 条序归一化位置：单条时居中，多条的端条落在包络的地板
        const double unit = bars > 1 ? static_cast<double>(index) / static_cast<double>(bars - 1) : 0.5;
        const double arch = kEdgeFloor + (1.0 - kEdgeFloor) * std::sin(kPi * unit);
        const double order = static_cast<double>(index);
        double value = kBaseLevel;
        value += kPrimaryWeight * std::sin(kTwoPi * kPrimaryRate * time_seconds + order * kPrimaryDrift);
        value += kSecondaryWeight * std::sin(kTwoPi * kSecondaryRate * time_seconds + order * kSecondaryDrift);
        value += kTertiaryWeight * std::sin(kTwoPi * kTertiaryRate * time_seconds + order * kTertiaryDrift);
        value *= arch * breath;
        out[index] = std::clamp(static_cast<float>(value), kSpectrumTrough, kSpectrumCrest);
    }
    return bars;
}

}  // namespace gw::motion
