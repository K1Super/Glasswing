#include "app/support/scene_support.h"
#include "platform/runtime/job_queue.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/render/graphics_device_rules.h"

#include <cmath>
#include <iostream>
#include <utility>

using namespace gw;

struct GovernanceTestSummary {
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

void CheckNear(float actual, float expected, float tolerance, const char* message) {
    Check(std::abs(actual - expected) <= tolerance, message);
}

void TestJobQueue() {
    JobQueue queue;
    Check(queue.empty(), "JobQueue 初始为空");
    JobQueue::Job job;
    Check(!queue.Pop(job), "JobQueue 空队列 Pop 返回 false");

    int refresh_runs = 0;
    queue.PushRefresh([&refresh_runs]() { refresh_runs += 1; });
    queue.PushRefresh([&refresh_runs]() { refresh_runs += 10; });
    Check(queue.has_refresh(), "JobQueue 刷新任务被登记");
    Check(queue.Pop(job), "JobQueue 刷新任务可弹出");
    job();
    Check(refresh_runs == 10, "JobQueue 刷新任务被最新一次覆盖");
    Check(!queue.Pop(job), "JobQueue 刷新弹出后为空");
    Check(queue.empty(), "JobQueue 执行后恢复为空");

    int order = 0;
    int first = 0;
    int second = 0;
    int refresh = 0;
    Check(queue.PushCommand([&]() { first = ++order; }), "JobQueue 命令入队成功");
    Check(queue.PushCommand([&]() { second = ++order; }), "JobQueue 第二条命令入队成功");
    queue.PushRefresh([&]() { refresh = ++order; });
    Check(queue.Pop(job), "JobQueue 命令优先弹出第一条");
    job();
    Check(first == 1, "JobQueue 命令按 FIFO 执行第一条");
    Check(queue.Pop(job), "JobQueue 弹出第二条命令");
    job();
    Check(second == 2, "JobQueue 命令按 FIFO 执行第二条");
    Check(queue.Pop(job), "JobQueue 命令清空后弹出刷新任务");
    job();
    Check(refresh == 3, "JobQueue 刷新任务排在命令之后");

    JobQueue full;
    for (std::size_t i = 0; i < JobQueue::kMaxCommands; ++i) {
        Check(full.PushCommand([]() {}), "JobQueue 容量内命令入队成功");
    }
    Check(!full.PushCommand([]() {}), "JobQueue 超出容量拒绝入队");
    Check(full.pending_commands() == JobQueue::kMaxCommands, "JobQueue 容量计数正确");
}

void TestHoverFade() {
    HoverFade fade;
    Check(!fade.moving(), "HoverFade 初始静止");
    CheckNear(fade.Alpha(1), 0.0f, 1e-6f, "HoverFade 初始透明度为零");

    fade.Set(1);
    Check(fade.current() == 1, "HoverFade 当前对象切换为 1");
    for (int i = 0; i < 400 && fade.moving(); ++i) {
        fade.Step(0.05f);
    }
    Check(!fade.moving(), "HoverFade 渐入后收敛");
    CheckNear(fade.Alpha(1), 1.0f, 1e-3f, "HoverFade 渐入后不透明度为 1");

    fade.Set(2);
    CheckNear(fade.Alpha(1), 1.0f, 1e-3f, "HoverFade 切换后上一对象开始淡出");
    CheckNear(fade.Alpha(2), 0.0f, 1e-6f, "HoverFade 切换后新对象从零渐入");
    for (int i = 0; i < 400 && fade.moving(); ++i) {
        fade.Step(0.05f);
    }
    Check(!fade.moving(), "HoverFade 双槽渐变收敛");
    CheckNear(fade.Alpha(2), 1.0f, 1e-3f, "HoverFade 新对象渐入完成");
    CheckNear(fade.Alpha(1), 0.0f, 1e-3f, "HoverFade 上一对象淡出完成");

    fade.Set(2);
    CheckNear(fade.Alpha(2), 1.0f, 1e-3f, "HoverFade 重复设置当前对象不重置");

    fade.Set(-1);
    for (int i = 0; i < 400 && fade.moving(); ++i) {
        fade.Step(0.05f);
    }
    Check(!fade.moving(), "HoverFade 取消悬停后收敛");
    CheckNear(fade.Alpha(2), 0.0f, 1e-3f, "HoverFade 取消悬停后透明度归零");
    Check(fade.current() == -1, "HoverFade 取消悬停后无当前对象");

    HoverFade fade_swap;
    fade_swap.Set(1);
    for (int i = 0; i < 400 && fade_swap.moving(); ++i) {
        fade_swap.Step(0.05f);
    }
    fade_swap.Set(2);
    fade_swap.Step(0.02f);
    const float fading = fade_swap.Alpha(1);
    fade_swap.Set(1);
    Check(fade_swap.current() == 1, "HoverFade 回到淡出对象时切换当前对象");
    CheckNear(fade_swap.Alpha(1), fading, 1e-6f, "HoverFade 回到淡出对象时从当前程度接续");
    fade_swap.Reset();
    Check(!fade_swap.moving(), "HoverFade Reset 后静止");
    CheckNear(fade_swap.Alpha(1), 0.0f, 1e-6f, "HoverFade Reset 后透明度归零");
}

void TestDeviceLostRules() {
    Check(IsDeviceLostResult(static_cast<HRESULT>(0x887A0005L)), "设备移除判定为设备丢失");
    Check(IsDeviceLostResult(static_cast<HRESULT>(0x887A0007L)), "设备重置判定为设备丢失");
    Check(IsDeviceLostResult(static_cast<HRESULT>(0x8899000CL)), "重建目标判定为设备丢失");
    Check(!IsDeviceLostResult(S_OK), "S_OK 不判定为设备丢失");
    Check(!IsDeviceLostResult(E_FAIL), "E_FAIL 不判定为设备丢失");
    Check(!IsDeviceLostResult(static_cast<HRESULT>(0x887A0006L)), "设备挂起不判定为设备丢失");

    // 设备暂时未就绪必须延后探测，不得据此永久关闭合成器路径
    Check(DecideCompositorProbe(true, false) == CompositorProbeDecision::DeferForDevice,
          "设备未就绪时延后合成器探测而非复用旧表面");
    Check(DecideCompositorProbe(false, false) == CompositorProbeDecision::DeferForDevice,
          "设备未就绪时不创建合成器表面也不标记永久失败");
    Check(DecideCompositorProbe(true, true) == CompositorProbeDecision::ReuseExisting,
          "设备就绪且表面有效时复用合成器表面");
    Check(DecideCompositorProbe(false, true) == CompositorProbeDecision::CreateSurface,
          "设备就绪且无表面时创建合成器表面");
}

void TestSceneSupport() {
    Check(!gw::app_support::UsesSceneSample(gw::ThemeKind::Glass), "光感主题不采样环境光");
    Check(!gw::app_support::UsesSceneSample(gw::ThemeKind::Frost), "磨砂主题不采样环境光");
    Check(gw::app_support::UsesSceneSample(gw::ThemeKind::Adaptive), "自适应主题采样环境光");
    Check(gw::app_support::UsesSceneSample(gw::ThemeKind::Reflection), "浮影主题采样环境光");

    Check(gw::app_support::RingPixels(96) == 10, "96 DPI 环带厚度为 10 像素");
    Check(gw::app_support::RingPixels(120) == 13, "120 DPI 环带厚度为 13 像素");
    Check(gw::app_support::RingPixels(144) == 15, "144 DPI 环带厚度为 15 像素");
    Check(gw::app_support::RingPixels(0) == 10, "非法 DPI 按 96 回退");
    Check(gw::app_support::RingPixels(48) == 6, "低 DPI 环带厚度下限为 6 像素");
}

}  // namespace

GovernanceTestSummary RunGovernanceTests() {
    g_checks = 0;
    g_failures = 0;
    std::cout << "Governance tests\n";
    TestJobQueue();
    TestHoverFade();
    TestDeviceLostRules();
    TestSceneSupport();
    return GovernanceTestSummary{g_checks, g_failures};
}
