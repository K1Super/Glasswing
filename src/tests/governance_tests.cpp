#include "platform/runtime/job_queue.h"
#include "ui/core/geometry/hover_id.h"
#include "ui/core/motion/hover_fade.h"
#include "ui/core/motion/motion_roles.h"
#include "ui/core/render/graphics_device_rules.h"
#include "ui/core/render/painter_layers.h"
#include "ui/core/render/render_backend.h"
#include "ui/core/render/resource_cache.h"
#include "ui/core/theme/theme_transition.h"
#include "ui/core/window/a11y.h"
#include "ui/core/window/composited_window.h"
#include "ui/core/window/frame_driver.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <iterator>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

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

void TestFrameDriver() {
    FrameDriver driver;
    Check(!driver.pending(), "帧驱动初始无脏标记");
    driver.RequestDraw(DrawDirty::Content);
    driver.RequestDraw(DrawDirty::Geometry);
    Check(driver.pending(), "请求绘制后存在脏标记");
    Check(HasDirty(driver.pending_mask(), DrawDirty::Content) &&
              HasDirty(driver.pending_mask(), DrawDirty::Geometry),
          "同帧多次请求按位合并");

    int draws = 0;
    struct Spy {
        FrameDriver* driver;
        int* draws;
    };
    Spy spy{&driver, &draws};
    const bool first = driver.Step([&spy]() {
        ++(*spy.draws);
        // 绘制过程中再次请求：只登记，不嵌套绘制
        spy.driver->RequestDraw(DrawDirty::Theme);
        const bool nested = spy.driver->Step([&spy]() { ++(*spy.draws); });
        Check(!nested, "绘制中的 Step 拒绝重入");
        Check(spy.driver->rendering(), "重入期间持有绘制令牌");
    });
    Check(first, "首次 Step 执行绘制");
    Check(draws == 1, "一帧只执行一次整面绘制");
    Check(driver.pending() && HasDirty(driver.pending_mask(), DrawDirty::Theme),
          "绘制期间的新请求保留到下一帧");
    Check(!driver.rendering(), "绘制结束后释放令牌");
    const std::uint64_t generation = driver.generation();
    Check(generation == 1, "成功绘制后代际递增");
    driver.Step([]() {});
    Check(driver.generation() == generation + 1, "每次成功绘制代际递增一次");
    driver.ClearPending();
    Check(!driver.pending(), "清理后无脏标记");
}

void TestShouldContinueFrame() {
    // 穷举 8 个输入布尔量的全部组合：隐藏恒停帧，可见等价于各活动的逻辑或
    for (int mask = 0; mask < 256; ++mask) {
        FrameScene scene;
        scene.visible = (mask & 1) != 0;
        scene.reveal_active = (mask & 2) != 0;
        scene.slide_active = (mask & 4) != 0;
        scene.theme_transition = (mask & 8) != 0;
        scene.content_animation = (mask & 16) != 0;
        scene.dirty_pending = (mask & 32) != 0;
        scene.bounds_pending = (mask & 64) != 0;
        scene.exit_pending = (mask & 128) != 0;
        const bool expected =
            scene.visible &&
            (scene.reveal_active || scene.slide_active || scene.theme_transition ||
             scene.content_animation || scene.dirty_pending || scene.bounds_pending ||
             scene.exit_pending);
        Check(ShouldContinueFrame(scene, 12.5) == expected,
              "帧继续谓词与活动集合一致");
    }
    FrameScene idle;
    idle.visible = true;
    Check(!ShouldContinueFrame(idle, 0.0), "无活动时立即停帧");
    FrameScene hidden_active;
    hidden_active.visible = false;
    hidden_active.content_animation = true;
    Check(!ShouldContinueFrame(hidden_active, 0.0), "隐藏窗口不保留周期唤醒");
    // 窗口类别只影响后续阶段的分支，当前阶段不得改变判定结果
    FrameScene menu;
    menu.visible = true;
    menu.reveal_active = true;
    menu.kind = FrameSceneKind::Menu;
    FrameScene tooltip = menu;
    tooltip.kind = FrameSceneKind::Tooltip;
    FrameScene preview = menu;
    preview.kind = FrameSceneKind::Preview;
    FrameScene island = menu;
    island.kind = FrameSceneKind::Island;
    FrameScene dock = menu;
    dock.kind = FrameSceneKind::Dock;
    Check(ShouldContinueFrame(menu, 1.0) && ShouldContinueFrame(tooltip, 1.0) &&
              ShouldContinueFrame(preview, 1.0) && ShouldContinueFrame(island, 1.0) &&
              ShouldContinueFrame(dock, 1.0),
          "全部已迁移窗口类别共享同一判定");
}

void TestDrawFailurePolicy() {
    // 穷举域 × 连续次数 × 代际匹配：策略必须单值且不随穷举顺序变化
    for (int domain_index = 0; domain_index < 4; ++domain_index) {
        const DrawFailureDomain domain = static_cast<DrawFailureDomain>(domain_index);
        for (int consecutive = 0; consecutive <= 4; ++consecutive) {
            const DrawAction stale = DrawFailurePolicy(domain, consecutive, false);
            Check(stale == DrawAction::Ignore, "旧设备代际失败只忽略本次");
            const DrawAction action = DrawFailurePolicy(domain, consecutive, true);
            if (consecutive == 0) {
                Check(action == DrawAction::Ignore, "零次连续失败不触发重建");
            } else if (domain == DrawFailureDomain::Content) {
                Check(action == DrawAction::Ignore, "内容失败不触发资源重建");
            } else if (domain == DrawFailureDomain::Surface) {
                Check(action == (consecutive >= 3 ? DrawAction::FallbackBackend
                                                  : DrawAction::RebuildSurface),
                      "表面失败按连续次数升级");
            } else if (domain == DrawFailureDomain::Target) {
                Check(action == (consecutive >= 3 ? DrawAction::RebuildDevice
                                                  : DrawAction::RebuildTarget),
                      "目标失败按连续次数升级");
            } else {
                Check(action == (consecutive >= 3 ? DrawAction::FallbackBackend
                                                  : DrawAction::RebuildDevice),
                      "设备失败按连续次数升级");
            }
        }
    }

    Check(StripFailurePolicy(E_FAIL, 0) == StripFailureAction::RetryOnce,
          "条带首次失败重试一次");
    Check(StripFailurePolicy(E_FAIL, 1) == StripFailureAction::FallbackWholeWindow,
          "条带再次失败整窗回退");
    Check(StripFailurePolicy(static_cast<HRESULT>(0x887A0005L), 0) ==
              StripFailureAction::FallbackWholeWindow,
          "条带设备丢失直接整窗回退");

    DrawFailureTracker tracker;
    Check(tracker.Report(DrawFailureDomain::Surface, true) == DrawAction::RebuildSurface,
          "首次表面失败只重建表面");
    Check(tracker.consecutive(DrawFailureDomain::Surface) == 1, "表面失败计数累计");
    Check(tracker.consecutive(DrawFailureDomain::Target) == 0, "失败计数按域独立");
    Check(tracker.Report(DrawFailureDomain::Surface, false) == DrawAction::Ignore,
          "旧代际失败不计入连续次数");
    Check(tracker.consecutive(DrawFailureDomain::Surface) == 1, "旧代际失败不改变计数");
    tracker.Report(DrawFailureDomain::Surface, true);
    Check(tracker.Report(DrawFailureDomain::Surface, true) == DrawAction::FallbackBackend,
          "连续三次表面失败整体回退");
    tracker.Succeeded();
    Check(tracker.consecutive(DrawFailureDomain::Surface) == 0, "绘制成功后计数归零");
}

// 注入式渲染后端 spy：只记录失败域动作，验证重建范围恰好按策略执行。
class SpyRenderBackend final : public RenderBackend {
public:
    bool EnsureTarget(HWND) override { return true; }
    bool EnsureSurface(int, int) override { return true; }
    HRESULT BeginDraw(ID2D1DeviceContext** context, POINT*) override {
        *context = nullptr;
        return E_FAIL;
    }
    HRESULT EndDraw() override { return S_OK; }
    HRESULT Present(float, unsigned) override { return S_OK; }
    bool SupportsCompositionLayers() const override { return false; }
    ILayerHost* layers() override { return nullptr; }
    DrawFailureDomain last_domain() const override { return DrawFailureDomain::Surface; }
    void ReleaseSurface() override { ++release_surface; }
    void ReleaseTarget() override { ++release_target; }
    void ReleaseDeviceResources() override { ++release_device; }
    void FallbackBackend() override { ++fallback; }

    int release_surface{0};
    int release_target{0};
    int release_device{0};
    int fallback{0};
};

void TestDrawFailureScope() {
    SpyRenderBackend backend;
    DrawFailureTracker tracker;
    // 表面失败两次：只释放表面，不得触碰目标或整设备
    ApplyDrawFailure(tracker, backend, DrawFailureDomain::Surface, true);
    ApplyDrawFailure(tracker, backend, DrawFailureDomain::Surface, true);
    Check(backend.release_surface == 2, "表面失败每次只释放表面");
    Check(backend.release_target == 0 && backend.release_device == 0,
          "表面失败不扩大重建范围");
    Check(backend.fallback == 0, "未达阈值不回退后端");
    // 第三次升级为整窗回退，仍不重建整设备
    ApplyDrawFailure(tracker, backend, DrawFailureDomain::Surface, true);
    Check(backend.fallback == 1, "连续三次表面失败回退后端一次");
    Check(backend.release_device == 0, "回退不触发整设备重建");

    DrawFailureTracker target_tracker;
    ApplyDrawFailure(target_tracker, backend, DrawFailureDomain::Target, true);
    Check(backend.release_target == 1, "目标失败只释放目标");
    DrawFailureTracker device_tracker;
    ApplyDrawFailure(device_tracker, backend, DrawFailureDomain::Device, true);
    Check(backend.release_device == 1, "设备失败释放整设备资源一次");
    DrawFailureTracker content_tracker;
    const int before = backend.release_surface + backend.release_target + backend.release_device;
    ApplyDrawFailure(content_tracker, backend, DrawFailureDomain::Content, true);
    Check(backend.release_surface + backend.release_target + backend.release_device == before,
          "内容失败不触发任何资源释放");
}

void TestSurfaceBroker() {
    const SurfaceBroker broker;
    SurfaceBroker::Decision rejected = broker.Resolve(0, 100, 100, 100, 100, 100, 7, 7);
    Check(rejected.kind == SurfaceBroker::Kind::Reject, "零需求被拒绝");
    SurfaceBroker::Decision reuse = broker.Resolve(100, 50, 100, 50, 120, 60, 7, 7);
    Check(reuse.kind == SurfaceBroker::Kind::Reuse, "同代际且容量覆盖时复用表面");
    SurfaceBroker::Decision grow = broker.Resolve(140, 50, 100, 50, 120, 60, 7, 7);
    Check(grow.kind == SurfaceBroker::Kind::Rebuild && grow.width == 140,
          "超出容量时按需求重建");
    SurfaceBroker::Decision budget = broker.Resolve(100, 50, 300, 200, 0, 0, 7, 7);
    Check(budget.kind == SurfaceBroker::Kind::Rebuild && budget.width == 300 &&
              budget.height == 200,
          "动画包络一次分配到容量");
    SurfaceBroker::Decision stale = broker.Resolve(100, 50, 100, 50, 500, 500, 6, 7);
    Check(stale.kind == SurfaceBroker::Kind::Rebuild, "旧代际表面不复用");
}

void TestResourceCache() {
    ResourceCache<int, int> cache(8);
    Check(cache.size() == 0 && cache.capacity() == 8, "资源缓存初始为空且容量固定");
    for (int i = 1; i <= 8; ++i) {
        int* value = cache.Insert(i, i * 10);
        Check(value != nullptr && *value == i * 10, "资源缓存插入返回条目");
    }
    Check(cache.size() == 8, "资源缓存容量内全部保留");
    Check(cache.Find(1) != nullptr, "命中刷新最近使用");
    Check(cache.Peek(3) != nullptr, "Peek 不改变使用顺序");
    // 触顶后插入：释放最旧 1/8 而不是整体清空
    cache.Insert(9, 90);
    Check(cache.size() == 8, "触顶插入后仍保持容量");
    Check(cache.Find(1) != nullptr, "最近使用过的条目不被淘汰");
    Check(cache.Peek(2) == nullptr, "最旧条目被淘汰");
    Check(cache.Peek(9) != nullptr, "新插入条目保留");

    // 同键覆盖：返回新值且不增加条目
    const std::size_t before = cache.size();
    int* overwritten = cache.Insert(9, 99);
    Check(overwritten != nullptr && *overwritten == 99, "同键插入覆盖旧值");
    Check(cache.size() == before, "覆盖不增加条目数");
    cache.Clear();
    Check(cache.size() == 0 && cache.Find(9) == nullptr, "清空后无条目");

    ResourceCache<int, int> resized(4);
    resized.SetCapacity(2);
    Check(resized.capacity() == 2, "容量可调整且下限为一");
    resized.SetCapacity(0);
    Check(resized.capacity() == 1, "零容量按一处理");

    // 值类型重载 & 时必须仍返回真实存储地址：WRL ComPtr 的 operator& 返回代理，
    // 转成指针会把缓存条目置空，导致文本布局命中即失效。
    struct AddressSensitive {
        int value{0};
        struct Ref {
            AddressSensitive* target;
            operator AddressSensitive*() const {
                target->value = -1;
                return target;
            }
        };
        Ref operator&() { return Ref{this}; }
    };
    ResourceCache<int, AddressSensitive> sensitive(4);
    AddressSensitive* stored = sensitive.Insert(1, AddressSensitive{7});
    Check(stored != nullptr && stored->value == 7, "重载取址的值类型插入后保持原值");
    AddressSensitive* hit = sensitive.Find(1);
    Check(hit != nullptr && hit->value == 7, "重载取址的值类型命中后保持原值");
    const AddressSensitive* peeked = sensitive.Peek(1);
    Check(peeked != nullptr && peeked->value == 7, "Peek 读取重载取址的值类型不改写内容");
}

void TestLayerStack() {
    LayerStack stack;
    Check(stack.Balanced(), "层栈初始平衡");
    for (int i = 0; i < LayerStack::kMaxRoundedDepth; ++i) {
        Check(stack.PushRounded(), "圆角裁剪在深度上限内可入栈");
    }
    Check(!stack.PushRounded(), "圆角裁剪超出上限被拒绝");
    Check(!stack.Balanced(), "存在未弹出层时不平衡");
    for (int i = 0; i < LayerStack::kMaxRoundedDepth; ++i) {
        Check(stack.PopRounded(), "圆角裁剪按配对出栈");
    }
    Check(!stack.PopRounded(), "空栈弹出被拒绝");
    Check(stack.Balanced(), "全部弹出后恢复平衡");

    Check(stack.PushAxis() && stack.PushAxis(), "轴对齐裁剪可嵌套");
    Check(!stack.PopRounded(), "类型不匹配的弹出被拒绝");
    Check(stack.axis_depth() == 2, "类型不匹配不影响轴对齐深度");
    Check(stack.PopAxis() && stack.PopAxis() && !stack.PopAxis(),
          "轴对齐裁剪按配对出栈且拒绝空弹出");

    Check(stack.PushOpacity(), "不透明度层可入栈");
    Check(!stack.PushOpacity(), "不透明度层禁止同时两层");
    Check(!stack.Balanced(), "不透明度层未弹出时不平衡");
    Check(stack.PopOpacity() && !stack.PopOpacity(), "不透明度层按配对出栈");
    Check(stack.Balanced(), "不透明度层弹出后平衡");
    stack.PushRounded();
    stack.Reset();
    Check(stack.Balanced(), "复位清除全部层计数");
}

void TestSubsurfaceFrameAllowed() {
    // 穷举层栈深度 × 不透明度 × 代际组合：只有层栈归零且代际一致才允许子表面绘制
    for (int rounded = 0; rounded <= 1; ++rounded) {
        for (int axis = 0; axis <= 1; ++axis) {
            for (int opacity = 0; opacity <= 1; ++opacity) {
                for (std::uint64_t bound = 0; bound <= 2; ++bound) {
                    for (std::uint64_t requested = 0; requested <= 2; ++requested) {
                        const bool expected = rounded == 0 && axis == 0 && opacity == 0 &&
                                              bound != 0 && bound == requested;
                        Check(SubsurfaceFrameAllowed(rounded, axis, opacity != 0, bound,
                                                     requested) == expected,
                              "子表面前置条件与层栈/代际一致");
                    }
                }
            }
        }
    }
}

void TestHoverId() {
    const HoverId none = HoverId::None();
    Check(!none.valid(), "默认命中键为无命中");
    const HoverId icon{HoverKind::DockIcon, 3};
    Check(icon.valid(), "带序号的命中键有效");
    Check(icon != none && icon == HoverId{HoverKind::DockIcon, 3}, "命中键按类别与序号比较");
    Check(!HoverId{HoverKind::DockIcon, -1}.valid(), "负序号不构成有效命中");
}

void TestThemeTokenTraversal() {
    const ThemeTokens base = ResolveTheme(ThemeKind::Glass, Tone::Dark, SurfaceRole::Dock);
    Check(SameTokens(base, base), "同一份令牌的全字段比较相等");
    int field_count = 0;
    VisitThemeTokens(base, [&field_count](const auto&) { ++field_count; });
    // 独立来源：ThemeTokens 的字段表（kind/tone + surface 10 + ink 8 + interaction 9 +
    // island 5）。新增字段必须同步此期望值，避免遍历源漏登记。
    Check(field_count == 34, "令牌遍历覆盖全部 34 个字段");

    // 逐字段扰动：任一字段变化都必须被 SameTokens 检出，禁止漏比
    for (int target = 0; target < field_count; ++target) {
        ThemeTokens changed = base;
        int index = 0;
        VisitThemeTokens(changed, [&](auto& field) {
            if (index++ != target) {
                return;
            }
            using Field = std::decay_t<decltype(field)>;
            if constexpr (std::is_same_v<Field, D2D1_COLOR_F>) {
                field.a = field.a > 0.5f ? 0.25f : 0.75f;
            } else if constexpr (std::is_same_v<Field, float>) {
                field += 0.25f;
            } else if constexpr (std::is_same_v<Field, bool>) {
                field = !field;
            } else if constexpr (std::is_same_v<Field, ThemeKind>) {
                field = field == ThemeKind::Prism ? ThemeKind::Glass : ThemeKind::Prism;
            } else if constexpr (std::is_same_v<Field, Tone>) {
                field = field == Tone::Dark ? Tone::Light : Tone::Dark;
            }
        });
        Check(!SameTokens(base, changed), "任一令牌字段变化都能被比较检出");
    }

    const ThemeTokens target = ResolveTheme(ThemeKind::Prism, Tone::Dark, SurfaceRole::Dock);
    // 混合会对颜色做 8bit 量化：端点比较以量化后的基准为准
    const ThemeTokens quantized_base = MixTokens(base, base, 0.0f);
    const ThemeTokens quantized_target = MixTokens(target, target, 0.0f);
    Check(SameTokens(MixTokens(base, target, 1.0f), quantized_target), "混合终点等于目标令牌");
    ThemeTokens mid = MixTokens(base, target, 0.5f);
    Check(!SameTokens(mid, quantized_base) && !SameTokens(mid, quantized_target),
          "混合中点区别于两端");
    Check(SameTokens(MixTokens(quantized_base, quantized_base, 0.5f), quantized_base),
          "同令牌混合保持稳定");
}

}  // namespace

// 记录 OnThemeApplied 回调次数：验证构造注入令牌与首次应用令牌相同时也不会跳过外观初始化。
class ThemeNotifyWindow final : public CompositedWindow {
public:
    ThemeNotifyWindow(Graphics& graphics, const ThemeTokens& initial_tokens)
        : CompositedWindow(graphics, L"GwThemeNotifyTest", initial_tokens, nullptr) {}

    int applied{0};
    ThemeTokens last{};

protected:
    bool HitTest(POINT) const override { return false; }
    void Draw(Painter&, float, float) override {}
    void OnThemeApplied(const ThemeTokens& tokens) override {
        ++applied;
        last = tokens;
    }
};

void TestInitialThemeNotification() {
    Graphics graphics;
    const ThemeTokens island =
        ResolveTheme(ThemeKind::Glass, Tone::Dark, SurfaceRole::IslandCapsule);
    ThemeNotifyWindow window(graphics, island);
    // 首次应用与构造注入完全相同的令牌：仍必须回调一次，否则灵动岛色板停留在零值。
    window.SetThemeTokens(island, false);
    Check(window.applied == 1, "首次应用令牌必须通知子类初始化外观");
    Check(SameTokens(window.last, island), "首次通知必须携带完整当前令牌");
    window.SetThemeTokens(island, false);
    Check(window.applied == 1, "令牌未变化时不得重复通知");
    const ThemeTokens menu =
        ResolveTheme(ThemeKind::Glass, Tone::Dark, SurfaceRole::Menu);
    window.SetThemeTokens(menu, false);
    Check(window.applied == 2 && SameTokens(window.last, menu), "令牌变化必须再次通知");
}

void TestMotionRoleTable() {
    // 四档角色区间与设计规范一致：上界含端点，超界拒绝
    Check(motion::RoleAccepts(motion::MotionRole::Instant, 0.08f), "即时角色包含上界");
    Check(!motion::RoleAccepts(motion::MotionRole::Instant, 0.09f), "即时角色拒绝超界");
    Check(motion::RoleAccepts(motion::MotionRole::Fast, 0.10f) &&
              motion::RoleAccepts(motion::MotionRole::Fast, 0.18f),
          "快速角色区间成立");
    Check(motion::RoleAccepts(motion::MotionRole::Base, 0.18f) &&
              motion::RoleAccepts(motion::MotionRole::Base, 0.28f),
          "基础角色区间成立");
    Check(motion::RoleAccepts(motion::MotionRole::Slow, 0.26f) &&
              motion::RoleAccepts(motion::MotionRole::Slow, 0.46f),
          "慢速角色区间成立");
    Check(!motion::RoleAccepts(motion::MotionRole::Slow, 0.47f), "慢速角色拒绝超界");

    // 每个登记时长必须落在声明的角色区间，且名称唯一、取值为正
    bool roles_valid = true;
    bool positive = true;
    int count = 0;
    std::vector<std::string> names;
    bool used[4] = {false, false, false, false};
    for (const motion::duration::DurationToken& token : motion::duration::kDurations) {
        ++count;
        if (!motion::RoleAccepts(token.role, token.seconds)) {
            roles_valid = false;
        }
        if (token.seconds <= 0.0f) {
            positive = false;
        }
        names.push_back(token.name);
        used[static_cast<int>(token.role)] = true;
    }
    Check(count >= 20, "动效角色表覆盖全部既有动效");
    Check(roles_valid, "每个动效时长必须落在声明的角色区间内");
    Check(positive, "动效时长必须为正");
    Check(used[0] && used[1] && used[2] && used[3], "四档角色都必须被实际动效使用");
    std::sort(names.begin(), names.end());
    Check(std::adjacent_find(names.begin(), names.end()) == names.end(),
          "动效令牌名称不得重复");

    // 停留与交互时间：正数、名称唯一，且不再被模块私有定义
    std::vector<std::string> dwell_names;
    bool dwell_positive = true;
    for (const motion::dwell::DwellToken& token : motion::dwell::kDwellTimes) {
        if (token.seconds <= 0.0f) {
            dwell_positive = false;
        }
        dwell_names.push_back(token.name);
    }
    Check(dwell_positive, "停留时长必须为正");
    std::sort(dwell_names.begin(), dwell_names.end());
    Check(std::adjacent_find(dwell_names.begin(), dwell_names.end()) == dwell_names.end(),
          "停留令牌名称不得重复");

    std::vector<std::string> interaction_names;
    bool interaction_positive = true;
    for (const motion::interaction::InteractionToken& token :
         motion::interaction::kInteractionTimes) {
        if (token.milliseconds <= 0) {
            interaction_positive = false;
        }
        interaction_names.push_back(token.name);
    }
    Check(interaction_positive, "交互时间必须为正");
    std::sort(interaction_names.begin(), interaction_names.end());
    Check(std::adjacent_find(interaction_names.begin(), interaction_names.end()) ==
              interaction_names.end(),
          "交互时间令牌名称不得重复");
}

void TestAccessibilityFirstBatch() {
    using namespace gw::a11y;
    // 描述完整性规则：名称必填，选择型与可操作角色必须声明对应模式
    Node empty;
    Check(!ValidNode(empty), "空名称描述无效");
    const Node tab = MakeTabNode(L"媒体", true);
    Check(ValidNode(tab) && tab.selected && tab.focusable && tab.patterns.size() == 2,
          "页签必须具备选中态与选择/调用模式");
    const Node row = MakeRowNode(L"条目", false, true);
    Check(ValidNode(row) && !row.selected, "列表条目描述完整");
    const Node disabled = MakeRowNode(L"条目", false, false);
    Check(ValidNode(disabled) && !disabled.enabled, "禁用条目仍可朗读且声明调用模式");
    Check(ValidNode(MakeMenuItemNode(L"复制")), "菜单项描述完整");
    const Node close = MakeCloseNode();
    Check(ValidNode(close) && close.role == Role::Button && !close.name.empty(),
          "关闭按钮描述完整且名称非空");

    Node bad_tab;
    bad_tab.name = L"页签";
    bad_tab.role = Role::Tab;
    Check(!ValidNode(bad_tab), "缺少选择模式的页签描述无效");
    Node bad_item;
    bad_item.name = L"菜单";
    bad_item.role = Role::MenuItem;
    Check(!ValidNode(bad_item), "缺少调用模式的菜单项描述无效");

    // UIA 接入计划：本批只交付描述与计划清单，不宣称已存在 WM_GETOBJECT 派发
    const auto& points = kUiaAccessPlan;
    Check(std::size(points) == 3, "第一批 UIA 接入计划恰好三个窗口族");
    Check(std::wstring(points[0].window_class) == kIslandClass &&
              std::wstring(points[1].window_class) == kMenuClass &&
              std::wstring(points[2].window_class) == kPreviewClass,
          "接入计划窗口类必须与窗口族一致");
    bool described = true;
    for (const UiaAccessEntry& point : points) {
        if (point.objects == nullptr || point.objects[0] == '\0') {
            described = false;
        }
    }
    Check(described, "每个接入点必须登记描述对象");
}

GovernanceTestSummary RunGovernanceTests() {
    g_checks = 0;
    g_failures = 0;
    std::cout << "Governance tests\n";
    TestJobQueue();
    TestHoverFade();
    TestDeviceLostRules();
    TestFrameDriver();
    TestShouldContinueFrame();
    TestDrawFailurePolicy();
    TestDrawFailureScope();
    TestInitialThemeNotification();
    TestSurfaceBroker();
    TestResourceCache();
    TestLayerStack();
    TestSubsurfaceFrameAllowed();
    TestHoverId();
    TestThemeTokenTraversal();
    TestMotionRoleTable();
    TestAccessibilityFirstBatch();
    return GovernanceTestSummary{g_checks, g_failures};
}
