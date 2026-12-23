#include "platform/immersive/immersive_classifier.h"
#include "ui/core/motion/entrance_timeline.h"
#include "ui/island/island_presentation.h"

#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

struct ImmersiveTestSummary {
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

void CheckNearFloat(float actual, float expected, float tolerance, const char* message) {
    Check(std::abs(actual - expected) <= tolerance, message);
}

constexpr uint32_t kQunsNotPresent = 1;
constexpr uint32_t kQunsBusy = 2;
constexpr uint32_t kQunsD3dFullscreen = 3;
constexpr uint32_t kQunsPresentation = 4;
constexpr uint32_t kQunsAccepts = 5;
constexpr uint32_t kQunsQuiet = 6;
constexpr uint32_t kQunsApp = 7;

gw::ScreenRect Rect(int32_t left, int32_t top, int32_t right, int32_t bottom) {
    gw::ScreenRect rect;
    rect.left = left;
    rect.top = top;
    rect.right = right;
    rect.bottom = bottom;
    return rect;
}

gw::WindowSurfaceFacts FullScreenSurface() {
    gw::WindowSurfaceFacts surface;
    surface.valid = true;
    surface.visible = true;
    surface.frame = Rect(0, 0, 1920, 1080);
    return surface;
}

gw::ImmersiveEvidence BaseEvidence(uint32_t quns, bool query_ok = true) {
    gw::ImmersiveEvidence evidence;
    evidence.timestamp_ms = 1000;
    evidence.quns_query_ok = query_ok;
    evidence.notification_state = quns;
    evidence.target_valid = true;
    evidence.target_monitor = Rect(0, 0, 1920, 1080);
    return evidence;
}

gw::ImmersiveEvidence WithFullscreenForeground(uint32_t quns, bool query_ok = true) {
    gw::ImmersiveEvidence evidence = BaseEvidence(quns, query_ok);
    evidence.foreground.known = true;
    evidence.foreground.on_target_monitor = true;
    evidence.foreground.primary = FullScreenSurface();
    return evidence;
}

constexpr uint32_t Bit(gw::ImmersiveReason reason) {
    return static_cast<uint32_t>(reason);
}

void TestQunsMapping() {
    using namespace gw;
    // D3D 独占全屏 + 合格主屏无边框窗口
    ImmersiveEvidence d3d = BaseEvidence(kQunsD3dFullscreen);
    d3d.foreground.known = true;
    d3d.foreground.on_target_monitor = true;
    WindowSurfaceFacts borderless = FullScreenSurface();
    borderless.frame = Rect(0, 0, 1824, 1026);
    d3d.foreground.primary = borderless;
    const ImmersiveVerdict d3d_verdict = EvaluateImmersive(d3d);
    Check(d3d_verdict.raw_suppressed, "D3D 全屏正向");
    Check((d3d_verdict.reasons & Bit(ImmersiveReason::D3dFullscreen)) != 0,
          "D3D 原因位置位");
    Check(d3d_verdict.session_occluding, "D3D 命中属于实际占用");

    // 演示模式无几何也正向，但不属于实际占用
    const ImmersiveVerdict presentation = EvaluateImmersive(BaseEvidence(kQunsPresentation));
    Check(presentation.raw_suppressed, "演示模式正向");
    Check(presentation.reasons == Bit(ImmersiveReason::PresentationMode),
          "演示模式只置演示原因位");
    Check(!presentation.session_occluding, "演示模式不标记主屏占用");
    Check(!presentation.foreground_fullscreen, "演示模式无前台几何结论");

    // BUSY 仅在有几何全屏时正向，且不产生独立原因位
    const ImmersiveVerdict busy_plain = EvaluateImmersive(BaseEvidence(kQunsBusy));
    Check(!busy_plain.raw_suppressed && busy_plain.reasons == 0, "BUSY 无几何不抑制");
    const ImmersiveVerdict busy_full =
        EvaluateImmersive(WithFullscreenForeground(kQunsBusy));
    Check(busy_full.raw_suppressed, "BUSY 配合几何全屏正向");
    Check(busy_full.reasons == Bit(ImmersiveReason::GeometricFullscreen),
          "BUSY 不产生独立原因位");
    Check(busy_full.foreground_fullscreen && busy_full.session_occluding,
          "BUSY 几何全屏标记前台全屏与实际占用");

    // 单独 QUNS 状态不正向
    for (const uint32_t quns : {kQunsAccepts, kQunsQuiet, kQunsApp, 99u}) {
        const ImmersiveVerdict verdict = EvaluateImmersive(BaseEvidence(quns));
        Check(!verdict.raw_suppressed && verdict.reasons == 0 && !verdict.session_occluding,
              "ACCEPTS/QUIET/APP/未知值不单独正向");
    }
    Check(!EvaluateImmersive(BaseEvidence(kQunsAccepts, false)).raw_suppressed,
          "查询失败不单独正向");

    // APP + 几何全屏
    const ImmersiveVerdict app_full =
        EvaluateImmersive(WithFullscreenForeground(kQunsApp));
    Check(app_full.raw_suppressed &&
              app_full.reasons == Bit(ImmersiveReason::GeometricFullscreen),
          "APP 由几何规则判定全屏");
    // 查询失败仍由几何判定
    const ImmersiveVerdict query_failed =
        EvaluateImmersive(WithFullscreenForeground(kQunsAccepts, false));
    Check(query_failed.raw_suppressed &&
              query_failed.reasons == Bit(ImmersiveReason::GeometricFullscreen),
          "QUNS 查询失败仍按几何判定");

    // NOT_PRESENT 为不可判定门
    const ImmersiveVerdict not_present =
        EvaluateImmersive(WithFullscreenForeground(kQunsNotPresent));
    Check(not_present.session_unavailable, "NOT_PRESENT 标记不可判定");
    Check(!not_present.raw_suppressed && not_present.reasons == 0 &&
              !not_present.session_occluding && !not_present.foreground_fullscreen,
          "NOT_PRESENT 不产生正向、原因位或占用");

    // 状态机在 NOT_PRESENT 下不进入、不退出、不推进保持计时
    ImmersiveStateMachine machine;
    ImmersiveVerdict positive;
    positive.raw_suppressed = true;
    positive.reasons = Bit(ImmersiveReason::GeometricFullscreen);
    positive.session_occluding = true;
    ImmersiveVerdict negative;
    uint64_t wake = 0;
    Check(!machine.Update(not_present, 10, 600, &wake), "未抑制时 NOT_PRESENT 保持未抑制");
    Check(!machine.suppressed() && wake == 0, "NOT_PRESENT 不进入抑制");
    machine.Update(positive, 100, 600, &wake);
    Check(machine.suppressed(), "正向证据进入抑制");
    machine.Update(negative, 1000, 600, &wake);
    Check(wake == 1600, "负向证据开始退出保持");
    const ImmersiveVerdict unavailable = EvaluateImmersive(BaseEvidence(kQunsNotPresent));
    machine.Update(unavailable, 1700, 600, &wake);
    Check(machine.suppressed(), "NOT_PRESENT 不推进退出抑制");
    Check(machine.reasons() == Bit(ImmersiveReason::GeometricFullscreen),
          "NOT_PRESENT 保留原因位");
    Check(wake == 0, "NOT_PRESENT 不产生退出唤醒");
    machine.Update(negative, 2000, 600, &wake);
    Check(machine.suppressed() && wake == 2600, "NOT_PRESENT 清除旧退出保持并重新计时");
    machine.Update(negative, 2599, 600, &wake);
    Check(machine.suppressed(), "重新计时未满保持期不退出");
    machine.Update(negative, 2600, 600, &wake);
    Check(!machine.suppressed() && machine.reasons() == 0, "重新计时满保持期后退出");
}

void TestSecondaryAndD3d() {
    using namespace gw;
    // 副屏全屏不参与主屏判定
    ImmersiveEvidence secondary = BaseEvidence(kQunsBusy);
    secondary.foreground.known = true;
    secondary.foreground.on_target_monitor = false;
    secondary.foreground.primary = FullScreenSurface();
    secondary.foreground.primary.frame = Rect(1920, 0, 3840, 1080);
    Check(!EvaluateImmersive(secondary).raw_suppressed, "副屏全屏不抑制");

    ImmersiveEvidence secondary_d3d = BaseEvidence(kQunsD3dFullscreen);
    secondary_d3d.foreground = secondary.foreground;
    const ImmersiveVerdict secondary_d3d_verdict = EvaluateImmersive(secondary_d3d);
    Check(!secondary_d3d_verdict.raw_suppressed, "副屏 D3D 不抑制");
    Check(!secondary_d3d_verdict.session_occluding, "副屏 D3D 不标记主屏占用");

    // D3D + 主屏已最大化装饰窗
    ImmersiveEvidence maximized = BaseEvidence(kQunsD3dFullscreen);
    maximized.foreground.known = true;
    maximized.foreground.on_target_monitor = true;
    maximized.foreground.primary = FullScreenSurface();
    maximized.foreground.primary.maximized = true;
    maximized.foreground.primary.resizable_frame = true;
    maximized.foreground.primary.has_caption = true;
    Check(!EvaluateImmersive(maximized).raw_suppressed, "D3D 下最大化装饰窗不抑制");

    // D3D + 非最大化带标题栏可调整窗口覆盖 95%
    ImmersiveEvidence decorated = BaseEvidence(kQunsD3dFullscreen);
    decorated.foreground.known = true;
    decorated.foreground.on_target_monitor = true;
    decorated.foreground.primary = FullScreenSurface();
    decorated.foreground.primary.frame = Rect(48, 27, 1872, 1053);
    decorated.foreground.primary.has_caption = true;
    decorated.foreground.primary.resizable_frame = true;
    const ImmersiveVerdict decorated_verdict = EvaluateImmersive(decorated);
    Check(!decorated_verdict.raw_suppressed, "D3D 下普通标题栏覆盖 95% 仍拒绝");

    // D3D + 无边框小窗覆盖 <90%
    ImmersiveEvidence small = BaseEvidence(kQunsD3dFullscreen);
    small.foreground.known = true;
    small.foreground.on_target_monitor = true;
    small.foreground.primary = FullScreenSurface();
    small.foreground.primary.frame = Rect(192, 108, 1728, 972);
    Check(!EvaluateImmersive(small).raw_suppressed, "D3D 下无边框小窗不抑制");

    // D3D + 外壳/本进程/cloaked 均不抑制
    for (int flag = 0; flag < 4; ++flag) {
        ImmersiveEvidence excluded = BaseEvidence(kQunsD3dFullscreen);
        excluded.foreground.known = true;
        excluded.foreground.on_target_monitor = true;
        excluded.foreground.primary = FullScreenSurface();
        excluded.foreground.primary.frame = Rect(48, 27, 1872, 1053);
        if (flag == 0) {
            excluded.foreground.primary.shell_window = true;
        } else if (flag == 1) {
            excluded.foreground.primary.own_process = true;
        } else if (flag == 2) {
            excluded.foreground.primary.cloaked = true;
        } else {
            excluded.foreground.primary.minimized = true;
        }
        Check(!EvaluateImmersive(excluded).raw_suppressed,
              "D3D 下被排除表面不抑制");
    }

    // D3D + 合格无边框窗口覆盖 95%
    ImmersiveEvidence borderless = BaseEvidence(kQunsD3dFullscreen);
    borderless.foreground.known = true;
    borderless.foreground.on_target_monitor = true;
    borderless.foreground.primary = FullScreenSurface();
    borderless.foreground.primary.frame = Rect(48, 27, 1872, 1053);
    const ImmersiveVerdict borderless_verdict = EvaluateImmersive(borderless);
    Check(borderless_verdict.raw_suppressed &&
              borderless_verdict.reasons == Bit(ImmersiveReason::D3dFullscreen),
          "D3D 下合格无边框 95% 抑制");

    // 90% 精确边界通过，89.9% 拒绝
    ImmersiveEvidence boundary = borderless;
    boundary.foreground.primary.frame = Rect(96, 54, 1824, 1026);
    Check(EvaluateImmersive(boundary).raw_suppressed, "D3D 覆盖 90% 精确边界通过");
    boundary.foreground.primary.frame = Rect(96, 54, 1823, 1026);
    Check(!EvaluateImmersive(boundary).raw_suppressed, "D3D 覆盖 89.9% 拒绝");

    // 跨屏覆盖主屏按几何全屏抑制
    ImmersiveEvidence cross = BaseEvidence(kQunsAccepts);
    cross.foreground.known = true;
    cross.foreground.on_target_monitor = true;
    cross.foreground.primary = FullScreenSurface();
    cross.foreground.primary.frame = Rect(-1920, 0, 1920, 1080);
    const ImmersiveVerdict cross_verdict = EvaluateImmersive(cross);
    Check(cross_verdict.raw_suppressed &&
              (cross_verdict.reasons & Bit(ImmersiveReason::GeometricFullscreen)) != 0,
          "跨屏覆盖主屏抑制");

    // D3D 前台不在目标显示器
    ImmersiveEvidence off = borderless;
    off.foreground.on_target_monitor = false;
    Check(!EvaluateImmersive(off).raw_suppressed, "D3D 前台不在目标显示器不抑制");
}

void TestGeometry() {
    using namespace gw;
    ImmersiveEvidence base = BaseEvidence(kQunsAccepts);
    base.foreground.known = true;
    base.foreground.on_target_monitor = true;
    base.foreground.primary = FullScreenSurface();

    // 整框平移 ±2px 在容差内通过，±3px 拒绝
    base.foreground.primary.frame = Rect(2, 0, 1922, 1080);
    Check(EvaluateImmersive(base).raw_suppressed, "整框 +2px 在容差内通过");
    base.foreground.primary.frame = Rect(-2, 0, 1918, 1080);
    Check(EvaluateImmersive(base).raw_suppressed, "整框 -2px 在容差内通过");
    base.foreground.primary.frame = Rect(3, 0, 1923, 1080);
    Check(!EvaluateImmersive(base).raw_suppressed, "整框 +3px 超出容差拒绝");
    base.foreground.primary.frame = Rect(-3, 0, 1917, 1080);
    Check(!EvaluateImmersive(base).raw_suppressed, "整框 -3px 超出容差拒绝");
    base.foreground.primary.frame = Rect(0, 0, 1920, 1080);
    base.foreground.primary.frame.left = 3;
    Check(!EvaluateImmersive(base).raw_suppressed, "单边内缩 3px 拒绝");
    base.foreground.primary.frame = Rect(0, 0, 1920, 1080);
    base.foreground.primary.frame.left = 2;
    base.foreground.primary.frame.top = 2;
    base.foreground.primary.frame.right = 1918;
    base.foreground.primary.frame.bottom = 1078;
    Check(EvaluateImmersive(base).raw_suppressed, "四边内缩 2px 通过");
    base.foreground.primary.frame = Rect(-300, -100, 2500, 1300);
    Check(EvaluateImmersive(base).raw_suppressed, "超出屏幕边界的覆盖窗口通过");

    // 负坐标显示器
    ImmersiveEvidence negative = BaseEvidence(kQunsAccepts);
    negative.target_monitor = Rect(-1920, -200, 0, 880);
    negative.foreground.known = true;
    negative.foreground.on_target_monitor = true;
    negative.foreground.primary = FullScreenSurface();
    negative.foreground.primary.frame = Rect(-1922, -200, 2, 880);
    Check(EvaluateImmersive(negative).raw_suppressed, "负坐标显示器容差覆盖通过");
    negative.foreground.primary.frame = Rect(-1917, -200, 0, 880);
    Check(!EvaluateImmersive(negative).raw_suppressed, "负坐标显示器超出容差拒绝");

    // 空目标与零尺寸窗口
    ImmersiveEvidence zero_target = BaseEvidence(kQunsAccepts);
    zero_target.target_monitor = Rect(0, 0, 0, 1080);
    zero_target.foreground = base.foreground;
    Check(!EvaluateImmersive(zero_target).raw_suppressed, "零尺寸目标显示器拒绝");
    base.foreground.primary.frame = Rect(0, 0, 0, 0);
    Check(!EvaluateImmersive(base).raw_suppressed, "零尺寸窗口矩形拒绝");

    // 排除表面
    for (int flag = 0; flag < 5; ++flag) {
        ImmersiveEvidence excluded = WithFullscreenForeground(kQunsAccepts);
        if (flag == 0) {
            excluded.foreground.primary.visible = false;
        } else if (flag == 1) {
            excluded.foreground.primary.minimized = true;
        } else if (flag == 2) {
            excluded.foreground.primary.cloaked = true;
        } else if (flag == 3) {
            excluded.foreground.primary.shell_window = true;
        } else {
            excluded.foreground.primary.own_process = true;
        }
        Check(!EvaluateImmersive(excluded).raw_suppressed, "排除表面不构成全屏");
    }

    // 自定义标题栏最大化与普通标题栏最大化均排除
    ImmersiveEvidence custom_max = WithFullscreenForeground(kQunsAccepts);
    custom_max.foreground.primary.maximized = true;
    custom_max.foreground.primary.resizable_frame = true;
    custom_max.foreground.primary.has_caption = false;
    Check(!EvaluateImmersive(custom_max).raw_suppressed, "自定义标题栏最大化窗口排除");
    custom_max.foreground.primary.has_caption = true;
    Check(!EvaluateImmersive(custom_max).raw_suppressed, "普通标题栏最大化窗口排除");

    // 仅 IsZoomed 无 WS_THICKFRAME 或仅带边框未最大化仍按全屏
    ImmersiveEvidence only_zoomed = WithFullscreenForeground(kQunsAccepts);
    only_zoomed.foreground.primary.maximized = true;
    only_zoomed.foreground.primary.resizable_frame = false;
    Check(EvaluateImmersive(only_zoomed).raw_suppressed, "仅最大化无可调整边框仍判定全屏");
    ImmersiveEvidence only_frame = WithFullscreenForeground(kQunsAccepts);
    only_frame.foreground.primary.resizable_frame = true;
    only_frame.foreground.primary.has_caption = true;
    Check(EvaluateImmersive(only_frame).raw_suppressed, "带边框未最大化覆盖仍判定全屏");

    // CoversAtLeast 90% 边界
    const ScreenRect monitor = Rect(0, 0, 1000, 1000);
    Check(CoversAtLeast(Rect(0, 0, 900, 1000), monitor, 0.90), "covers_at_least 90% 通过");
    Check(!CoversAtLeast(Rect(0, 0, 899, 1000), monitor, 0.90), "covers_at_least 89.9% 拒绝");
    Check(!CoversAtLeast(Rect(0, 0, 900, 899), monitor, 0.90), "covers_at_least 高度不足拒绝");
    Check(!CoversAtLeast(Rect(0, 0, 1000, 1000), Rect(0, 0, 0, 0), 0.90),
          "covers_at_least 空目标拒绝");
}

void TestShellChromeClass() {
    using namespace gw;
    for (const wchar_t* name : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                L"MultitaskingViewFrame", L"ForegroundStaging",
                                L"TaskListThumbnailWnd", L"TaskListOverlayWnd",
                                L"XamlExplorerHostIslandWindow",
                                L"Shell_InputSwitchTopLevelWindow", L"MSCTFIME UI", L"IME",
                                L"Default IME", L"tooltips_class32", L"#32768"}) {
        Check(IsImmersiveShellChromeClass(name), "外壳类匹配命中");
    }
    Check(!IsImmersiveShellChromeClass(L"Windows.UI.Core.CoreWindow"),
          "CoreWindow 不归为外壳类");
    Check(!IsImmersiveShellChromeClass(L"ApplicationFrameWindow"),
          "ApplicationFrameWindow 不归为外壳类");
    Check(!IsImmersiveShellChromeClass(L""), "空类名不命中");
    Check(!IsImmersiveShellChromeClass(L"progman"), "外壳类名为精确匹配");
}

void TestTaskSwitcherChromeClass() {
    using namespace gw;
    for (const wchar_t* name : {L"MultitaskingViewFrame", L"XamlExplorerHostIslandWindow",
                                L"TaskListThumbnailWnd", L"TaskListOverlayWnd",
                                L"ForegroundStaging"}) {
        Check(IsTaskSwitcherChromeClass(name), "切换器外壳类匹配命中");
    }
    // 桌面与任务栏是真实会话结束的去处，不能被当成切换器而保持抑制
    for (const wchar_t* name : {L"Progman", L"WorkerW", L"Shell_TrayWnd",
                                L"Shell_SecondaryTrayWnd", L"#32768",
                                L"Shell_InputSwitchTopLevelWindow"}) {
        Check(!IsTaskSwitcherChromeClass(name), "桌面与任务栏不归为切换器");
    }
    Check(!IsTaskSwitcherChromeClass(L"XamlExplorerHostIslandWindow2"),
          "切换器类名为精确匹配");
    Check(!IsTaskSwitcherChromeClass(L"xamlexplorerhostislandwindow"),
          "切换器类名区分大小写");
    Check(!IsTaskSwitcherChromeClass(L""), "空类名不归为切换器");
}

void TestSwitcherSessionHold() {
    using namespace gw;
    // 前台切换器接管时不产生正向或负向判定
    ImmersiveEvidence switcher = WithFullscreenForeground(kQunsAccepts);
    switcher.foreground.primary.shell_window = true;
    switcher.foreground.primary.task_switcher = true;
    const ImmersiveVerdict verdict = EvaluateImmersive(switcher);
    Check(verdict.transient_shell_session, "切换器前台标记瞬时外壳会话");
    Check(!verdict.raw_suppressed, "切换器前台不产生正向判定");
    Check(!verdict.session_occluding, "切换器前台不产生实时占用");

    // owner 链上的切换器同样识别
    ImmersiveEvidence owner_switcher = BaseEvidence(kQunsAccepts);
    owner_switcher.foreground.known = true;
    owner_switcher.foreground.primary = FullScreenSurface();
    owner_switcher.foreground.primary.frame = Rect(0, 0, 400, 300);
    owner_switcher.foreground.owner_count = 1;
    owner_switcher.foreground.owners[0] = FullScreenSurface();
    owner_switcher.foreground.owners[0].task_switcher = true;
    Check(EvaluateImmersive(owner_switcher).transient_shell_session,
          "owner 链切换器识别为瞬时外壳会话");

    // 第 4 层 owner 仍在遍历范围内
    ImmersiveEvidence deep_owner = BaseEvidence(kQunsAccepts);
    deep_owner.foreground.known = true;
    deep_owner.foreground.primary = FullScreenSurface();
    deep_owner.foreground.primary.frame = Rect(0, 0, 400, 300);
    deep_owner.foreground.owner_count = 4;
    deep_owner.foreground.owners[3] = FullScreenSurface();
    deep_owner.foreground.owners[3].task_switcher = true;
    Check(EvaluateImmersive(deep_owner).transient_shell_session,
          "第 4 层 owner 切换器识别为瞬时外壳会话");

    // 抑制中遇到切换器：保持抑制且不进入退出倒计时
    ImmersiveStateMachine machine;
    ImmersiveVerdict positive;
    positive.raw_suppressed = true;
    positive.reasons = Bit(ImmersiveReason::GeometricFullscreen);
    positive.session_occluding = true;
    ImmersiveVerdict negative;
    ImmersiveVerdict transient;
    transient.transient_shell_session = true;
    uint64_t wake = 0;
    machine.Update(positive, 0, 600, &wake);
    machine.Update(negative, 1000, 600, &wake);
    Check(wake == 1600, "负向建立退出保持");
    Check(machine.Update(transient, 1200, 600, &wake) && wake == 0,
          "切换器会话保持抑制且不报告退出唤醒");
    Check(machine.reasons() == positive.reasons, "切换器会话不改写原因位");
    Check(machine.Update(negative, 1500, 600, &wake) && wake == 2100,
          "切换器会话清除旧计时并重新起算完整保持期");

    // 未抑制时切换器不引入抑制
    machine.Reset();
    Check(!machine.Update(transient, 3000, 600, &wake) && !machine.suppressed(),
          "未抑制时切换器不引入抑制");

    // 与锁屏不可判定叠加时仍保持原态
    machine.Update(positive, 4000, 600, &wake);
    machine.Update(negative, 5000, 600, &wake);
    ImmersiveVerdict both_unavailable;
    both_unavailable.session_unavailable = true;
    both_unavailable.transient_shell_session = true;
    Check(machine.Update(both_unavailable, 5100, 600, &wake) && wake == 0,
          "不可判定与切换器叠加仍保持抑制");
    Check(machine.Update(negative, 5200, 600, &wake) && wake == 5800,
          "叠加不可判定后重新起算完整保持期");
}

void TestOwnerChain() {
    using namespace gw;
    ImmersiveEvidence evidence = BaseEvidence(kQunsAccepts);
    evidence.foreground.known = true;
    evidence.foreground.on_target_monitor = true;
    evidence.foreground.primary = FullScreenSurface();
    evidence.foreground.primary.frame = Rect(100, 100, 500, 400);
    evidence.foreground.owner_count = 4;

    // 第 2 层 owner 全屏覆盖
    evidence.foreground.owners[1] = FullScreenSurface();
    Check(EvaluateImmersive(evidence).raw_suppressed, "第 2 层 owner 全屏触发抑制");

    // 第 4 层 owner 全屏覆盖
    evidence.foreground.owners[1] = WindowSurfaceFacts{};
    evidence.foreground.owners[3] = FullScreenSurface();
    Check(EvaluateImmersive(evidence).raw_suppressed, "第 4 层 owner 全屏触发抑制");

    // 无可覆盖 owner
    evidence.foreground.owners[3] = WindowSurfaceFacts{};
    Check(!EvaluateImmersive(evidence).raw_suppressed, "无覆盖 owner 不抑制");

    // 不可见/cloak/外壳 owner 被跳过
    evidence.foreground.owners[0] = FullScreenSurface();
    evidence.foreground.owners[0].visible = false;
    evidence.foreground.owners[1] = FullScreenSurface();
    evidence.foreground.owners[1].cloaked = true;
    evidence.foreground.owners[2] = FullScreenSurface();
    evidence.foreground.owners[2].shell_window = true;
    Check(!EvaluateImmersive(evidence).raw_suppressed, "被排除 owner 跳过");

    // 超过 4 层不参与：只检查 4 层数组范围
    evidence.foreground.owners[2] = WindowSurfaceFacts{};
    evidence.foreground.owner_count = 5;
    Check(!EvaluateImmersive(evidence).raw_suppressed, "超出 4 层 owner 不参与判定");
}

void TestReasonsAndOcclusion() {
    using namespace gw;
    // 多原因叠加稳定且幂等
    ImmersiveEvidence all = WithFullscreenForeground(kQunsPresentation);
    // 演示模式与几何同时命中
    ImmersiveVerdict first = EvaluateImmersive(all);
    Check(first.raw_suppressed &&
              (first.reasons & Bit(ImmersiveReason::PresentationMode)) != 0 &&
              (first.reasons & Bit(ImmersiveReason::GeometricFullscreen)) != 0,
          "演示与几何原因同时置位");
    Check((first.reasons & Bit(ImmersiveReason::D3dFullscreen)) == 0,
          "非 D3D 状态不置 D3D 位");
    const ImmersiveVerdict second = EvaluateImmersive(all);
    Check(first.raw_suppressed == second.raw_suppressed && first.reasons == second.reasons &&
              first.session_occluding == second.session_occluding,
          "重复求值稳定");

    // D3D 与几何原因叠加
    ImmersiveEvidence triple = WithFullscreenForeground(kQunsD3dFullscreen);
    const ImmersiveVerdict triple_verdict = EvaluateImmersive(triple);
    Check(triple_verdict.reasons ==
              (Bit(ImmersiveReason::D3dFullscreen) | Bit(ImmersiveReason::GeometricFullscreen)),
          "D3D 与几何原因位叠加");
    // 演示模式单独命中时实时占用为 false
    const ImmersiveVerdict pres = EvaluateImmersive(BaseEvidence(kQunsPresentation));
    Check(!pres.session_occluding, "纯演示模式不标记占用");

    // 状态机原因位在保持期冻结
    ImmersiveStateMachine machine;
    ImmersiveVerdict positive;
    positive.raw_suppressed = true;
    positive.reasons =
        Bit(ImmersiveReason::GeometricFullscreen) | Bit(ImmersiveReason::D3dFullscreen);
    positive.session_occluding = true;
    ImmersiveVerdict negative;
    uint64_t wake = 0;
    machine.Update(positive, 0, 600, &wake);
    const uint32_t entered_reasons = machine.reasons();
    machine.Update(negative, 100, 600, &wake);
    Check(machine.suppressed() && machine.reasons() == entered_reasons,
          "退出保持期保留进入原因位");
    ImmersiveVerdict presentation_positive;
    presentation_positive.raw_suppressed = true;
    presentation_positive.reasons = Bit(ImmersiveReason::PresentationMode);
    machine.Update(presentation_positive, 200, 600, &wake);
    Check(machine.suppressed() && machine.reasons() == entered_reasons,
          "保持期原因变化不覆盖冻结原因位");
}

void TestStateMachine() {
    using namespace gw;
    ImmersiveStateMachine machine;
    ImmersiveVerdict positive;
    positive.raw_suppressed = true;
    positive.reasons = Bit(ImmersiveReason::GeometricFullscreen);
    positive.session_occluding = true;
    ImmersiveVerdict negative;

    uint64_t wake = 12345;
    Check(machine.Update(positive, 100, 600, &wake), "首帧正向立即进入");
    Check(machine.suppressed() && machine.reasons() == positive.reasons && wake == 0,
          "进入后记录原因且无待唤醒");

    Check(machine.Update(negative, 1000, 600, &wake), "单次负向未满保持期保持抑制");
    Check(wake == 1600, "退出唤醒时刻精确等于截止时间");
    Check(machine.Update(negative, 1599, 600, &wake) && wake == 1600,
          "未到期前保持并持续报告截止时刻");
    Check(!machine.Update(negative, 1600, 600, &wake), "满保持期到期退出");
    Check(!machine.suppressed() && machine.reasons() == 0 && wake == 0, "退出清空原因");

    // hold=0 立即退出
    machine.Update(positive, 2000, 600, &wake);
    Check(!machine.Update(negative, 2100, 0, &wake) && !machine.suppressed(),
          "hold 为 0 时负向立即退出");

    // 保持期再次正向取消退出计时并重新起算
    machine.Update(positive, 3000, 600, &wake);
    machine.Update(negative, 4000, 600, &wake);
    Check(wake == 4600, "开始退出保持");
    Check(machine.Update(positive, 4200, 600, &wake) && wake == 0,
          "保持期再次正向取消退出计时");
    machine.Update(negative, 4300, 600, &wake);
    Check(wake == 4900, "取消后新的负向重新起算完整保持期");

    // 同一时刻重复调用幂等
    uint64_t wake_same = 0;
    machine.Update(negative, 4300, 600, &wake_same);
    Check(machine.suppressed() && wake_same == 4900, "同一时刻重复调用幂等");

    // 时间倒退不产生无符号下溢并重新计时
    machine.Update(negative, 3500, 600, &wake);
    Check(machine.suppressed() && wake == 4100, "时间倒退重新计时且无下溢");
    machine.Update(negative, 3500, 600, &wake);
    Check(wake == 4100, "倒退后同一时刻重复调用幂等");

    // RestartExitHold 在保持期从调用时刻重算；正向/未抑制无操作
    machine.Reset();
    machine.Update(positive, 0, 600, &wake);
    machine.Update(negative, 1000, 600, &wake);
    Check(wake == 1600, "退出保持建立");
    machine.RestartExitHold(1200);
    machine.Update(negative, 1200, 600, &wake);
    Check(wake == 1800, "RestartExitHold 将截止时刻重置为调用时刻加保持时长");
    Check(machine.suppressed() && machine.reasons() == positive.reasons,
          "RestartExitHold 不改变抑制态与原因位");
    machine.RestartExitHold(1300);
    machine.Update(negative, 1300, 600, &wake);
    Check(wake == 1900, "连续 RestartExitHold 从最新调用时刻计时");
    machine.RestartExitHold(0);
    machine.Update(negative, 1900, 600, &wake);
    Check(!machine.suppressed(), "重置后满保持期仍可退出");

    machine.Update(positive, 0, 600, &wake);
    machine.RestartExitHold(9999);
    machine.Update(negative, 5000, 600, &wake);
    Check(wake == 5600, "正向抑制时 RestartExitHold 无操作");

    // 未抑制时 RestartExitHold 无操作
    machine.Reset();
    machine.RestartExitHold(100);
    machine.Update(positive, 200, 600, &wake);
    Check(machine.suppressed() && machine.reasons() == positive.reasons,
          "Reset 后重新进入正常");

    // session_unavailable 保持状态并清除退出计时
    machine.Update(positive, 0, 600, &wake);
    machine.Update(negative, 1000, 600, &wake);
    ImmersiveVerdict unavailable;
    unavailable.session_unavailable = true;
    machine.Update(unavailable, 1700, 600, &wake);
    Check(machine.suppressed() && wake == 0, "不可判定保持抑制且不报告唤醒");
    machine.Update(negative, 1800, 600, &wake);
    Check(wake == 2400, "不可判定清除旧保持计时并重新起算");

    // Reset 清空全部状态
    machine.Update(positive, 0, 600, &wake);
    machine.Update(negative, 100, 600, &wake);
    machine.Reset();
    Check(!machine.suppressed() && machine.reasons() == 0, "Reset 清空状态与原因");
    machine.Update(negative, 200, 600, &wake);
    Check(!machine.suppressed() && wake == 0, "Reset 后负向保持未抑制");
}

void TestPresentation() {
    using namespace gw;
    Check(ResolveIslandAvailability(false, false, false) == IslandAvailability::Disabled,
          "未启用推导为 Disabled");
    Check(ResolveIslandAvailability(false, true, true) == IslandAvailability::Disabled,
          "未启用优先于快照");
    Check(ResolveIslandAvailability(true, false, false) == IslandAvailability::Pending,
          "未稳定推导为 Pending");
    Check(ResolveIslandAvailability(true, false, true) == IslandAvailability::Pending,
          "未稳定且抑制推导仍为 Pending");
    Check(ResolveIslandAvailability(true, true, false) == IslandAvailability::Clear,
          "稳定且未抑制推导为 Clear");
    Check(ResolveIslandAvailability(true, true, true) == IslandAvailability::Suppressed,
          "稳定且抑制推导为 Suppressed");

    // 展示仲裁全组合
    for (const bool preference : {false, true}) {
        for (const bool exiting : {false, true}) {
            for (const bool drag : {false, true}) {
                for (const IslandAvailability availability :
                     {IslandAvailability::Disabled, IslandAvailability::Pending,
                      IslandAvailability::Clear, IslandAvailability::Suppressed}) {
                    const bool expected = preference && !exiting && !drag &&
                                          availability == IslandAvailability::Clear;
                    Check(IslandPresentationAllowed(preference, exiting, drag, availability) ==
                              expected,
                          "展示仲裁与优先级一致");
                }
            }
        }
    }

    // 探针恢复与待停用门槛全组合
    for (const bool settled : {false, true}) {
        for (const bool suppressed : {false, true}) {
            for (const bool occluding : {false, true}) {
                const bool expected = settled && !suppressed && !occluding;
                Check(CanResumeIslandProbe(settled, suppressed, occluding) == expected,
                      "探针恢复门槛只接受确认无抑制且无占用");
            }
        }
    }

    // 打开请求全矩阵
    for (const bool preference : {false, true}) {
        for (const IslandAvailability availability :
             {IslandAvailability::Disabled, IslandAvailability::Pending,
              IslandAvailability::Clear, IslandAvailability::Suppressed}) {
            const IslandOpenDecision exiting =
                DecideIslandOpenRequest(availability, preference, true);
            Check(exiting.action == IslandOpenAction::Ignore && !exiting.persist_preference,
                  "退出中打开请求忽略且不改偏好");

            const IslandOpenDecision decision =
                DecideIslandOpenRequest(availability, preference, false);
            if (availability == IslandAvailability::Disabled) {
                Check(decision.action == IslandOpenAction::BeginProbe &&
                          !decision.persist_preference,
                      "Disabled 打开请求先探测且不改偏好");
            } else if (availability == IslandAvailability::Pending) {
                Check(decision.action == IslandOpenAction::AwaitPending &&
                          !decision.persist_preference,
                      "Pending 打开请求等待首帧且不改偏好");
            } else if (availability == IslandAvailability::Clear) {
                Check(decision.action == IslandOpenAction::ShowAndExpand,
                      "Clear 打开请求展示并展开");
                Check(decision.persist_preference == !preference,
                      "仅偏好在隐藏时持久化");
            } else {
                Check(decision.action == IslandOpenAction::Ignore &&
                          !decision.persist_preference,
                      "Suppressed 打开请求忽略且不改偏好");
            }
        }
    }
}

void TestImmersiveEntranceTimeline() {
    using namespace gw;
    EntranceSpec spec;
    spec.shell_ms = 450.0f;
    spec.content_delay_ms = 80.0f;
    spec.content_ms = 220.0f;
    spec.content_exit_ms = 160.0f;
    spec.item_stagger_ms = 0.0f;
    spec.item_stagger_max = 0;
    spec.shell_delay_ms = 55.0f;
    spec.exit_shell_ms = 320.0f;

    const double start = 10.0;
    EntranceTimeline timeline(spec);
    // Start(Exit) 含壳体延迟并按 time_scale 缩放：24.75ms + 144ms = 168.75ms
    timeline.Start(EntranceDirection::Exit, start, true, 0.45f);
    EntrancePhases phases = timeline.Sample(start);
    Check(phases.shell == 1.0f && phases.content == 1.0f && !phases.finished,
          "压缩退场起点完整且未完成");
    CheckNearFloat(timeline.RemainingShellSeconds(start), 0.144f, 0.001f,
                   "退场起点壳体剩余时长为压缩后的完整壳体时长");
    phases = timeline.Sample(start + 0.024);
    Check(phases.shell == 1.0f, "退场壳体延迟期间保持落位");
    CheckNearFloat(timeline.RemainingShellSeconds(start + 0.024), 0.144f, 0.001f,
                   "壳体延迟期间剩余时长不变");
    phases = timeline.Sample(start + 0.026);
    Check(phases.shell < 1.0f, "跳过延迟后壳体开始收回");
    phases = timeline.Sample(start + 0.09675);
    CheckNearFloat(timeline.RemainingShellSeconds(start + 0.09675), 0.072f, 0.002f,
                   "壳体行程中点剩余时长按线性时钟折半");
    phases = timeline.Sample(start + 0.168);
    Check(!phases.finished, "压缩退场在 168ms 尚未完成");
    phases = timeline.Sample(start + 0.169);
    Check(phases.finished && phases.shell < 0.01f && phases.content < 0.01f,
          "压缩退场在 169ms 完成且壳体内容归零");

    // Reverse(→Exit)：无延迟，壳体取 exit_shell_ms × 剩余行程 × time_scale，内容同步缩放
    EntranceTimeline reversed(spec);
    reversed.Start(EntranceDirection::Enter, start, true);
    const double reverse_at = start + 0.44;
    const EntrancePhases before = reversed.Sample(reverse_at);
    Check(before.shell > 0.999f, "反向测试点入场壳体已接近落位");
    reversed.Reverse(reverse_at, 0, 0.45f);
    const EntrancePhases right_after = reversed.Sample(reverse_at);
    CheckNearFloat(right_after.shell, before.shell, 0.001f, "反向退场壳体接续当前进度");
    CheckNearFloat(right_after.content, before.content, 0.001f, "反向退场内容接续当前进度");
    const EntrancePhases shortly = reversed.Sample(reverse_at + 0.01);
    Check(shortly.shell < right_after.shell, "反向退场无壳体延迟立即收回");
    Check(!reversed.Sample(reverse_at + 0.143).finished, "反向退场壳体最长不超过 144ms");
    Check(reversed.Sample(reverse_at + 0.145).finished, "反向退场在 144ms 左右完成");
    // 内容时长不超过 72ms：在 71ms 时形态未完成但内容已基本归零
    const EntrancePhases content_done = reversed.Sample(reverse_at + 0.072);
    Check(content_done.content <= 0.001f, "反向退场内容在 72ms 内清零");
    Check(content_done.shell > 0.0f, "反向退场内容先于壳体收回");

    // Reverse(→Enter) 取 shell_ms/content_ms × 剩余行程 × time_scale
    EntranceTimeline back(spec);
    back.Start(EntranceDirection::Exit, start, true, 1.0f);
    const double back_at = start + 0.215;
    back.Reverse(back_at, 0, 0.5f);
    const EntrancePhases back_after = back.Sample(back_at);
    Check(back_after.shell > 0.0f && back_after.shell < 1.0f, "反向入场从当前进度生长");
    Check(!back.Sample(back_at + 0.111).finished, "反向入场不早于缩放后壳体时长完成");
    Check(back.Sample(back_at + 0.114).finished, "反向入场按 shell_ms 剩余行程与缩放完成");

    // 反向参数默认值保持既有行为
    EntranceTimeline legacy(spec);
    legacy.Start(EntranceDirection::Enter, start, true);
    const EntrancePhases legacy_before = legacy.Sample(start + 0.2);
    legacy.Reverse(start + 0.2, 0);
    const EntrancePhases legacy_after = legacy.Sample(start + 0.2);
    CheckNearFloat(legacy_after.shell, legacy_before.shell, 0.001f,
                   "Reverse 默认缩放保持当前进度");
    Check(!legacy.Sample(start + 0.2 + 0.25).finished,
          "默认反向退场按完整基准时长缩短剩余行程");
    Check(legacy.Sample(start + 0.2 + 0.27).finished,
          "默认反向退场在剩余行程对应时长内完成");
}

}  // namespace

ImmersiveTestSummary RunImmersiveTests() {
    std::cout << "Immersive tests\n";
    TestQunsMapping();
    TestSecondaryAndD3d();
    TestGeometry();
    TestShellChromeClass();
    TestTaskSwitcherChromeClass();
    TestSwitcherSessionHold();
    TestOwnerChain();
    TestReasonsAndOcclusion();
    TestStateMachine();
    TestPresentation();
    TestImmersiveEntranceTimeline();
    ImmersiveTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}
