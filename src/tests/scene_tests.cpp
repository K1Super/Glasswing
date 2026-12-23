#include "ui/core/theme/contrast.h"
#include "ui/core/theme/scene_governor.h"
#include "ui/core/theme/theme.h"

#include <cmath>
#include <cstdint>
#include <iostream>

struct SceneTestSummary {
    int checks{0};
    int failures{0};
};

namespace {

int g_checks = 0;
int g_failures = 0;

void Check(bool condition, const char* message) {
    ++g_checks;
    if (!condition) {
        ++g_failures;
        std::cout << "FAIL: " << message << "\n";
    }
}

gw::SceneSample Sample(float p10, float p50, float p90, std::uint64_t stamp = 1) {
    gw::SceneSample sample;
    sample.p10 = p10;
    sample.p50 = p50;
    sample.p90 = p90;
    sample.spread = p90 - p10;
    sample.valid = true;
    sample.stamp_ms = stamp;
    return sample;
}

gw::SceneGovernor MakeGovernor(gw::ThemeKind kind,
                               gw::SurfaceRole role,
                               gw::Tone system_tone = gw::Tone::Dark) {
    gw::SceneGovernor governor;
    governor.Configure(kind, role, system_tone);
    return governor;
}

void TestSignatureMatchesTokens() {
    using namespace gw;
    // 签名必须与令牌解析逐位同源：任何分叉都会让稳态判定与真实绘制脱节
    const SceneSample sample = Sample(0.08f, 0.24f, 0.52f);
    const ThemeTokens tokens =
        ResolveTheme(ThemeKind::Reflection, Tone::Dark, SurfaceRole::Dock, sample, Tone::Dark);
    const ThemeSignature signature = ResolveThemeSignature(ThemeKind::Reflection, Tone::Dark,
                                                           SurfaceRole::Dock, sample, Tone::Dark);
    Check(signature.tone == tokens.tone, "签名色调与令牌一致");
    Check(std::abs(signature.background - tokens.surface.luminance) <= 0.0001f,
          "签名背景亮度与令牌一致");
    Check(std::abs(signature.glass_alpha - tokens.surface.glass.a) <= 0.0001f,
          "签名玻璃透明度与令牌一致");
    // 浮影任务栏玻璃全透明：透明度不得参与可见性判定
    Check(signature.glass_alpha <= 0.0001f, "浮影任务栏签名的玻璃透明度为零");

    // 自适应任务栏有实绘遮盖：透明度必须进入签名
    const ThemeSignature adaptive = ResolveThemeSignature(
        ThemeKind::Adaptive, Tone::Dark, SurfaceRole::Dock, sample, Tone::Dark);
    Check(adaptive.glass_alpha > 0.0f, "自适应任务栏签名带实绘透明度");
}

void TestFirstFrameSnaps() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    Check(governor.Offer(Sample(0.05f, 0.2f, 0.4f), 1000, &decision), "首个有效样本必须提交");
    Check(!decision.animate, "首个样本直接落值不播过渡");
    Check(governor.has_committed(), "提交后持有基线");
    Check(!governor.Offer(Sample(0.05f, 0.2f, 0.4f), 1001, &decision),
          "同一样本重复提交必须被拒绝");
}

void TestIdleNoRefresh() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    const SceneSample steady = Sample(0.06f, 0.22f, 0.45f);
    int commits = 0;
    for (int i = 0; i < 100; ++i) {
        SceneGovernor::Decision decision;
        if (governor.Offer(steady, 1000 + static_cast<uint64_t>(i) * 2000, &decision)) {
            ++commits;
        }
    }
    Check(commits == 1, "静止环境连续 100 次采样只允许首帧提交一次");
}

void TestDeadbandRejectsNoise() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    governor.Offer(Sample(0.06f, 0.22f, 0.45f), 1000, &decision);
    int commits = 0;
    // 采集量化噪声量级：线性亮度 0.006 在 sRGB 深端约 2~3/255，必须落在死区内
    for (int i = 0; i < 40; ++i) {
        const float jitter = (i % 2 == 0) ? 0.006f : -0.006f;
        if (governor.Offer(Sample(0.06f + jitter, 0.22f, 0.45f + jitter),
                           2000 + static_cast<uint64_t>(i) * 2000, &decision)) {
            ++commits;
        }
    }
    Check(commits == 0, "死区内的采样噪声不得产生提交");
}

void TestPerceptibleChangeCommits() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    // 同一色调内的可见变化（背景从 0.06 抬到 0.19），避免与 tone 翻转路径混淆
    governor.Offer(Sample(0.02f, 0.03f, 0.06f), 1000, &decision);
    Check(governor.Offer(Sample(0.08f, 0.12f, 0.19f), 3000, &decision), "明显环境变化必须提交");
    Check(decision.animate, "大幅背景变化走过渡");
    Check(decision.sample.valid, "提交带出已提交样本");
}

void TestThrottleDefers() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    governor.Offer(Sample(0.02f, 0.03f, 0.06f), 1000, &decision);
    Check(governor.Offer(Sample(0.08f, 0.12f, 0.19f), 1100, &decision) == false,
          "节流窗口内的变化不立即提交");
    Check(governor.pending(), "节流窗口内登记延迟候选");
    // 到期后用当时最新的样本重判：环境已经回到原状则不再提交
    Check(governor.Offer(Sample(0.02f, 0.03f, 0.06f), 1400, &decision) == false,
          "延迟候选按最新样本重判：环境已复原则不提交");
    Check(governor.Offer(Sample(0.08f, 0.12f, 0.19f), 1401, &decision),
          "延迟候选在节流到期后提交");
}

void TestToneFlipNeedsConfirmation() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Adaptive, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    // 深色环境先落深墨
    governor.Offer(Sample(0.02f, 0.05f, 0.08f), 1000, &decision);
    const Tone initial = governor.signature().tone;
    // 亮环境：tone 翻转需要两个样本确认
    Check(governor.Offer(Sample(0.85f, 0.95f, 1.0f), 5000, &decision) == false,
          "tone 翻转首帧只确认不提交");
    Check(governor.pending(), "tone 确认帧登记补采");
    Check(governor.Offer(Sample(0.85f, 0.95f, 1.0f), 5400, &decision), "第二个确认样本提交翻转");
    Check(decision.animate, "tone 翻转必走过渡");
    Check(governor.signature().tone != initial, "翻转后签名色调更新");
}

void TestInvalidAndRegression() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    SceneSample invalid;
    Check(!governor.Offer(invalid, 1000, &decision), "无效样本不得提交");
    governor.Offer(Sample(0.02f, 0.1f, 0.12f), 10000, &decision);
    // 时钟倒退不得下溢成“永远不提交”，也不得凭空提交
    Check(!governor.Offer(Sample(0.30f, 0.62f, 0.92f), 200, &decision),
          "时间倒退时保守不提交");
    Check(governor.Offer(Sample(0.30f, 0.62f, 0.92f), 10100, &decision),
          "时间恢复后仍能正常提交");
}

void TestResetSnaps() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Reflection, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    governor.Offer(Sample(0.02f, 0.1f, 0.12f), 1000, &decision);
    governor.Reset();
    Check(!governor.has_committed(), "Reset 作废判定基线");
    Check(governor.Offer(Sample(0.6f, 0.8f, 0.98f), 2000, &decision), "Reset 后首个样本提交");
    Check(!decision.animate, "Reset 后首个样本直接替换不播过渡");
}

void TestReflectionContrastGap() {
    using namespace gw;
    // 已知缺口：全透明任务栏的墨色按虚构遮盖求解，真实背景上没有那层遮盖，
    // 因此亮背景的正文对比达不到 4.5:1。这里把缺口固化为可执行断言，
    // 避免后来者误以为该表面满足正文对比标准。
    const SceneSample mixed = Sample(0.02f, 0.40f, 0.90f);
    const ThemeTokens tokens =
        ResolveTheme(ThemeKind::Reflection, Tone::Dark, SurfaceRole::Dock, mixed, Tone::Dark);
    // 服务色调决定最坏分位：浅墨看最暗处，深墨看最亮处
    const float adverse = tokens.tone == Tone::Light ? mixed.p10 : mixed.p90;
    const float ratio = contrast::ContrastRatio(
        contrast::RelativeLuminance(tokens.ink.primary), adverse);
    Check(ratio < 4.5f, "全透明任务栏的正文对比缺口被显式记录");
    Check(ratio > 1.0f, "缺口断言本身必须落在合理区间");
}

void TestToneProbeBounded() {
    using namespace gw;
    SceneGovernor governor = MakeGovernor(ThemeKind::Adaptive, SurfaceRole::Dock);
    SceneGovernor::Decision decision;
    // 先落一个深色基线，之后的浅色样本都会成为色调候选
    governor.Offer(Sample(0.02f, 0.05f, 0.08f), 1000, &decision);
    const SceneSample light = Sample(0.85f, 0.95f, 1.0f);
    const SceneSample dark = Sample(0.02f, 0.05f, 0.08f);
    int probes = 0;
    for (int i = 0; i < 4; ++i) {
        const uint64_t at = 2000 + static_cast<uint64_t>(i) * 1000;
        governor.Offer(light, at, &decision);
        if (governor.pending()) {
            ++probes;
        }
        governor.Offer(dark, at + 400, &decision);
    }
    Check(probes == 3, "色调确认补采在 5 秒窗口内最多 3 次");
    // 窗口过期后必须恢复补采能力，否则环境真变化时会一直等不到确认样本
    governor.Offer(light, 9000, &decision);
    Check(governor.pending(), "确认窗口过期后允许再次补采");
}

void TestAvailabilityFallback() {
    using namespace gw;
    SceneAvailabilityWatch watch;
    Check(!watch.Update(false, 1000), "首次失败不立即回退");
    Check(!watch.Update(false, 6000), "短暂失败不回退");
    Check(watch.Update(false, 17000), "连续失败且持续超过阈值触发回退");
    Check(watch.fallback(), "回退态保持");
    Check(!watch.Update(false, 20000), "回退态不重复下发");
    Check(!watch.Update(true, 21000), "成功样本解除回退");
    Check(!watch.fallback(), "成功样本清空回退态");
    watch.Update(false, 30000);
    Check(!watch.Update(false, 31000), "恢复后重新起算失败时长");

    SceneAvailabilityWatch regression;
    regression.Update(false, 50000);
    regression.Update(false, 40000);
    Check(!regression.Update(false, 54000), "时钟倒退后从新起点累计，不提前回退");
    Check(regression.Update(false, 56000), "倒退后按新起点满时长触发");
}

}  // namespace

SceneTestSummary RunSceneTests() {
    std::cout << "Scene tests\n";
    TestSignatureMatchesTokens();
    TestFirstFrameSnaps();
    TestIdleNoRefresh();
    TestDeadbandRejectsNoise();
    TestPerceptibleChangeCommits();
    TestThrottleDefers();
    TestToneFlipNeedsConfirmation();
    TestToneProbeBounded();
    TestAvailabilityFallback();
    TestInvalidAndRegression();
    TestResetSnaps();
    TestReflectionContrastGap();
    SceneTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}
