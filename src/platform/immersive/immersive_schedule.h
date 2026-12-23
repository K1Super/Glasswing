#pragma once

// 沉浸探测兜底采样节奏：系统事件（前台/位置/显隐/cloak）仍然即时唤醒，
// 纯周期兜底只在状态长期稳定时退避，避免 1Hz 全量枚举。
#include <cstdint>

namespace gw::immersive {

// 状态变化后的兜底间隔：与原先 1Hz 行为一致。
inline constexpr std::uint64_t kBaseFallbackSampleMs = 1000;
// 稳定样本达到阈值后的兜底间隔：事件缺失时仍能在 5 秒内自愈。
inline constexpr std::uint64_t kStableFallbackSampleMs = 5000;

// 连续稳定样本数 → 兜底采样间隔。
inline std::uint64_t NextFallbackIntervalMs(std::uint64_t stable_samples) {
    if (stable_samples < 2) {
        return kBaseFallbackSampleMs;
    }
    if (stable_samples < 5) {
        return kBaseFallbackSampleMs * 2;
    }
    return kStableFallbackSampleMs;
}

}  // namespace gw::immersive
