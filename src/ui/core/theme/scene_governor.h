#pragma once

// 场景稳态判定：只依赖解析后的可见签名，把采样噪声挡在令牌提交之外。
// 全部为纯逻辑（不触碰 Win32），时间由调用方注入，边界可被单测完全覆盖。
#include "ui/core/theme/theme.h"

#include <cstdint>

namespace gw {

class SceneGovernor {
public:
    struct Decision {
        bool animate{false};
        SceneSample sample{};
    };

    void Configure(ThemeKind kind, SurfaceRole role, Tone system_tone);
    // 作废判定基线但保留已提交样本：窗口继续显示当前令牌，
    // 下一个有效样本直接替换、不播过渡，避免重置瞬间的可见跳变。
    void Reset();

    // 返回是否提交；提交时写出应下发的样本与动画标记。
    bool Offer(const SceneSample& sample, uint64_t now_ms, Decision* decision);

    bool has_committed() const { return has_committed_; }
    const SceneSample& committed() const { return committed_; }
    const ThemeSignature& signature() const { return signature_; }
    // 已完成 tone 确认、等待节流窗口结算的候选
    bool pending() const { return has_pending_; }
    // 线性亮度换算到 sRGB 8bit 码值：提交门槛必须定义在感知空间，
    // 直接对线性值取差会让深墨端的阈值放大十余倍。
    static int SrgbCode(float linear);

private:
    void Commit(const SceneSample& sample, const ThemeSignature& signature, uint64_t now_ms);

    ThemeKind kind_{ThemeKind::Glass};
    SurfaceRole role_{SurfaceRole::Dock};
    Tone system_tone_{Tone::Dark};

    bool has_committed_{false};
    SceneSample committed_{};
    ThemeSignature signature_{};

    // 节流窗口内保留最新候选：到期用当时最新的样本重判，
    // 避免把已经被现场否定的旧快照画上去。候选内容不落字段，
    // 结算一律使用调用方传入的当前样本。
    bool has_pending_{false};
    uint64_t pending_due_ms_{0};

    // tone 候选独立槽：不能被节流候选挤掉，否则永远等不到第二个确认样本。
    bool tone_candidate_valid_{false};
    Tone tone_candidate_{Tone::Dark};
    int tone_candidate_samples_{0};
    // 确认补采的滑动窗口上限：环境反复变色调时不能让补采无限重试
    uint64_t tone_probe_window_ms_{0};
    int tone_probe_count_{0};

    uint64_t last_now_ms_{0};
    uint64_t last_commit_ms_{0};
    uint64_t last_tone_commit_ms_{0};
};

// 采集长期不可用时的保守回退：短暂失败保持现有材质，只有连续失败
// 且持续超过阈值才回退到系统色调，成功一次立即解除。
class SceneAvailabilityWatch {
public:
    // 返回是否在本帧首次进入保守回退。
    bool Update(bool available, uint64_t now_ms);
    void Reset();
    bool fallback() const { return fallback_; }

private:
    bool fallback_{false};
    uint64_t first_failure_ms_{0};
    int consecutive_{0};
};

}  // namespace gw
