#include "ui/core/theme/scene_governor.h"

#include <algorithm>
#include <cmath>

namespace gw {
namespace {

// 提交门槛以 sRGB 8bit 计：8/255 是可辨识的一档亮度差，
// 24/255 以上才值得用过渡动画承接。
constexpr int kCommitSrgbDelta = 8;
constexpr int kAnimateSrgbDelta = 24;
// 玻璃透明度只在真正可见的表面参与：0.06 约等于 15/255 的覆盖差。
constexpr float kCommitAlphaDelta = 0.06f;
constexpr float kAnimateAlphaDelta = 0.12f;
// 最小提交间隔：采样最密到 500ms 一次，留出稳定的观察窗口防事件风暴。
constexpr uint64_t kMinCommitIntervalMs = 400;
// 色调极性翻转：两个样本确认 + 最短保持，避免可行性边界上来回翻色。
constexpr uint64_t kToneHoldMs = 1500;
constexpr uint64_t kToneConfirmDelayMs = 300;
// 确认补采的滑动窗口：环境反复变色调时不允许无限重试
constexpr uint64_t kToneProbeWindowMs = 5000;
constexpr int kToneProbeLimit = 3;
// 采集长期不可用的保守回退门槛：持续失败超过该时长才放弃当前材质
constexpr uint64_t kSceneFallbackAfterMs = 15000;
constexpr int kSceneFallbackMinFailures = 3;

}  // namespace

int SceneGovernor::SrgbCode(float linear) {
    const float clamped = std::clamp(linear, 0.0f, 1.0f);
    const float srgb = clamped <= 0.0031308f
                           ? 12.92f * clamped
                           : 1.055f * std::pow(clamped, 1.0f / 2.4f) - 0.055f;
    return static_cast<int>(std::lround(srgb * 255.0f));
}

void SceneGovernor::Configure(ThemeKind kind, SurfaceRole role, Tone system_tone) {
    kind_ = kind;
    role_ = role;
    system_tone_ = system_tone;
}

void SceneGovernor::Reset() {
    has_committed_ = false;
    has_pending_ = false;
    pending_due_ms_ = 0;
    tone_candidate_valid_ = false;
    tone_candidate_samples_ = 0;
    tone_probe_window_ms_ = 0;
    tone_probe_count_ = 0;
    last_commit_ms_ = 0;
    last_tone_commit_ms_ = 0;
}

bool SceneGovernor::Offer(const SceneSample& sample, uint64_t now_ms, Decision* decision) {
    if (decision != nullptr) {
        *decision = Decision{};
    }
    if (!sample.valid) {
        return false;
    }
    if (has_committed_ && now_ms < last_now_ms_) {
        // 时钟倒退：丢弃节流与确认进度，避免无符号下溢后长时间不再提交
        has_pending_ = false;
        pending_due_ms_ = 0;
        tone_candidate_valid_ = false;
        tone_candidate_samples_ = 0;
        last_commit_ms_ = 0;
        last_tone_commit_ms_ = 0;
    }
    last_now_ms_ = now_ms;

    if (has_pending_) {
        if (now_ms < pending_due_ms_) {
            // 未到结算时刻：本次样本不参与判定
            return false;
        }
        has_pending_ = false;
        pending_due_ms_ = 0;
    }

    const ThemeSignature next =
        ResolveThemeSignature(kind_, system_tone_, role_, sample, signature_.tone);
    if (!has_committed_) {
        Commit(sample, next, now_ms);
        if (decision != nullptr) {
            decision->animate = false;
            decision->sample = committed_;
        }
        return true;
    }

    if (next.tone != signature_.tone) {
        if (tone_candidate_valid_ && tone_candidate_ == next.tone) {
            ++tone_candidate_samples_;
        } else {
            tone_candidate_valid_ = true;
            tone_candidate_ = next.tone;
            tone_candidate_samples_ = 1;
        }
        if (tone_candidate_samples_ < 2) {
            // 立刻补一个确认样本：不依赖兜底周期，空闲态也不会滞后半分钟。
            // 但环境反复变色调时必须限流，否则会形成持续的采集循环。
            if (tone_probe_window_ms_ == 0 || now_ms < tone_probe_window_ms_ ||
                now_ms - tone_probe_window_ms_ >= kToneProbeWindowMs) {
                tone_probe_window_ms_ = now_ms;
                tone_probe_count_ = 0;
            }
            if (tone_probe_count_ < kToneProbeLimit) {
                ++tone_probe_count_;
                has_pending_ = true;
                pending_due_ms_ = now_ms + kToneConfirmDelayMs;
            }
            return false;
        }
        if (now_ms - last_commit_ms_ < kMinCommitIntervalMs) {
            has_pending_ = true;
            pending_due_ms_ = last_commit_ms_ + kMinCommitIntervalMs;
            return false;
        }
        if (now_ms - last_tone_commit_ms_ < kToneHoldMs) {
            // 保持期未满：按保持期截止时刻补采一次，避免空闲态拖到下一个兜底周期
            has_pending_ = true;
            pending_due_ms_ =
                std::max(now_ms + kToneConfirmDelayMs,
                         last_tone_commit_ms_ + kToneHoldMs);
            return false;
        }
        tone_candidate_valid_ = false;
        tone_candidate_samples_ = 0;
        last_tone_commit_ms_ = now_ms;
        Commit(sample, next, now_ms);
        if (decision != nullptr) {
            decision->animate = true;
            decision->sample = committed_;
        }
        return true;
    }
    tone_candidate_valid_ = false;
    tone_candidate_samples_ = 0;

    // 可见量死区：背景亮度与实绘透明度任一跨过感知门槛才提交。
    // 两者都不动时提交只会换来一次零像素变化的整面重绘，正是要消除的“刷一下”。
    const int background_delta =
        std::abs(SrgbCode(next.background) - SrgbCode(signature_.background));
    const bool glass_present = next.glass_alpha > 0.0f;
    const bool glass_was_present = signature_.glass_alpha > 0.0f;
    const bool glass_toggled = glass_present != glass_was_present;
    const float alpha_delta = (glass_present && glass_was_present)
                                  ? std::abs(next.glass_alpha - signature_.glass_alpha)
                                  : 0.0f;
    if (!glass_toggled && background_delta < kCommitSrgbDelta &&
        alpha_delta < kCommitAlphaDelta) {
        return false;
    }
    if (now_ms - last_commit_ms_ < kMinCommitIntervalMs) {
        has_pending_ = true;
        pending_due_ms_ = last_commit_ms_ + kMinCommitIntervalMs;
        return false;
    }
    const bool animate =
        background_delta >= kAnimateSrgbDelta || alpha_delta >= kAnimateAlphaDelta;
    Commit(sample, next, now_ms);
    if (decision != nullptr) {
        decision->animate = animate;
        decision->sample = committed_;
    }
    return true;
}

void SceneGovernor::Commit(const SceneSample& sample,
                           const ThemeSignature& signature,
                           uint64_t now_ms) {
    committed_ = sample;
    signature_ = signature;
    has_committed_ = true;
    last_commit_ms_ = now_ms;
}

bool SceneAvailabilityWatch::Update(bool available, uint64_t now_ms) {
    if (available) {
        fallback_ = false;
        first_failure_ms_ = 0;
        consecutive_ = 0;
        return false;
    }
    ++consecutive_;
    if (first_failure_ms_ == 0 || now_ms < first_failure_ms_) {
        // 首次失败或时钟倒退：从当前时刻重新起算失败时长
        first_failure_ms_ = now_ms;
    }
    if (fallback_) {
        // 已在回退态：不重复下发，等成功样本解除
        return false;
    }
    const uint64_t elapsed = now_ms - first_failure_ms_;
    if (consecutive_ >= kSceneFallbackMinFailures && elapsed >= kSceneFallbackAfterMs) {
        fallback_ = true;
        return true;
    }
    return false;
}

void SceneAvailabilityWatch::Reset() {
    fallback_ = false;
    first_failure_ms_ = 0;
    consecutive_ = 0;
}

}  // namespace gw
