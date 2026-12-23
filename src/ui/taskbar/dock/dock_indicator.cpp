#include "ui/taskbar/dock/dock_indicator.h"

#include "ui/core/motion/motion.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace gw {
namespace {

// 出现、消失与生长共用同一跟随时间常数：约 150ms 完成过渡，
// 可感知但不拖沓，与任务栏其他微交互保持同一节奏
constexpr float kIndicatorTimeConstant = 0.05f;
// 进入静止带的值直接吸附到目标，避免无限逼近让帧循环永不停止
constexpr float kSettleEpsilon = 0.002f;

}  // namespace

void DockIndicator::Remap(const std::vector<std::wstring>& old_keys,
                          const std::vector<std::wstring>& new_keys) {
    std::vector<Level> next(new_keys.size());
    for (size_t i = 0; i < new_keys.size(); ++i) {
        for (size_t j = 0; j < old_keys.size() && j < levels_.size(); ++j) {
            if (old_keys[j] == new_keys[i]) {
                next[i] = levels_[j];
                break;
            }
        }
    }
    levels_ = std::move(next);
}

bool DockIndicator::Step(const std::vector<Target>& targets, float delta_seconds, bool animate) {
    if (levels_.size() != targets.size()) {
        levels_.assign(targets.size(), Level{});
    }
    bool busy = false;
    for (size_t i = 0; i < levels_.size(); ++i) {
        Level& state = levels_[i];
        const Target& target = targets[i];
        const float presence_target = target.running ? 1.0f : 0.0f;
        const float level_target =
            target.running ? std::max(target.active ? 1.0f : 0.0f,
                                      std::clamp(target.hover, 0.0f, 1.0f))
                           : 0.0f;
        if (!animate) {
            state.presence = presence_target;
            state.level = level_target;
            continue;
        }
        state.presence = motion::Approach(state.presence, presence_target, delta_seconds,
                                          kIndicatorTimeConstant);
        if (std::abs(state.presence - presence_target) < kSettleEpsilon) {
            state.presence = presence_target;
        } else {
            busy = true;
        }
        if (!target.running) {
            // 淡出期间保持生长程度，只让存在度衰减：宽度随存在度同步收窄，
            // 不会出现先缩回短横线再消失的两段式退场
            if (state.presence <= 0.0f) {
                state.level = 0.0f;
            }
            continue;
        }
        state.level = motion::Approach(state.level, level_target, delta_seconds,
                                       kIndicatorTimeConstant);
        if (std::abs(state.level - level_target) < kSettleEpsilon) {
            state.level = level_target;
        } else {
            busy = true;
        }
    }
    return busy;
}

DockIndicator::Level DockIndicator::At(size_t index) const {
    return index < levels_.size() ? levels_[index] : Level{};
}

}  // namespace gw
