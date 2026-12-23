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

// 只验证保持语义的用例关闭结算期，结算期单独用例覆盖。
constexpr gw::ImmersiveTiming kHoldTiming{600, 0, 4000};
constexpr gw::ImmersiveTiming kSwitchTiming{600, 1200, 4000};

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

bool IsPositive(const gw::ImmersiveVerdict& verdict) {
    return verdict.evidence == gw::ImmersiveEvidenceKind::Positive;
}

bool IsNegative(const gw::ImmersiveVerdict& verdict) {
    return verdict.evidence == gw::ImmersiveEvidenceKind::Negative;
}

bool IsNeutral(const gw::ImmersiveVerdict& verdict) {
    return verdict.evidence == gw::ImmersiveEvidenceKind::Neutral;
}

bool HasNeutralReason(const gw::ImmersiveVerdict& verdict,
                      gw::ImmersiveNeutralReason reason) {
    return IsNeutral(verdict) &&
           (verdict.neutral_reasons & gw::NeutralReasonBit(reason)) != 0;
}

gw::ImmersiveVerdict PositiveVerdict(uint32_t reasons) {
    gw::ImmersiveVerdict verdict;
    verdict.evidence = gw::ImmersiveEvidenceKind::Positive;
    verdict.reasons = reasons;
    verdict.session_occluding = true;
    return verdict;
}

gw::ImmersiveVerdict SwitchNeutralVerdict() {
    gw::ImmersiveVerdict verdict;
    verdict.evidence = gw::ImmersiveEvidenceKind::Neutral;
    verdict.neutral_reasons = gw::NeutralReasonBit(gw::ImmersiveNeutralReason::SwitchSession);
    return verdict;
}

gw::ImmersiveVerdict RestoreNeutralVerdict() {
    gw::ImmersiveVerdict verdict;
    verdict.evidence = gw::ImmersiveEvidenceKind::Neutral;
    verdict.neutral_reasons = gw::NeutralReasonBit(gw::ImmersiveNeutralReason::SessionRestore);
    return verdict;
}

gw::ImmersiveVerdict UnavailableNeutralVerdict() {
    gw::ImmersiveVerdict verdict;
    verdict.evidence = gw::ImmersiveEvidenceKind::Neutral;
    verdict.neutral_reasons =
        gw::NeutralReasonBit(gw::ImmersiveNeutralReason::PlatformUnavailable);
    return verdict;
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
    Check(IsPositive(d3d_verdict), "D3D 全屏正向");
    Check((d3d_verdict.reasons & Bit(ImmersiveReason::D3dFullscreen)) != 0,
          "D3D 原因位置位");
    Check(d3d_verdict.session_occluding, "D3D 命中属于实际占用");

    // 演示模式无几何也正向，但不属于实际占用
    const ImmersiveVerdict presentation = EvaluateImmersive(BaseEvidence(kQunsPresentation));
    Check(IsPositive(presentation), "演示模式正向");
    Check(presentation.reasons == Bit(ImmersiveReason::PresentationMode),
          "演示模式只置演示原因位");
    Check(!presentation.session_occluding, "演示模式不标记主屏占用");
    Check(!presentation.foreground_fullscreen, "演示模式无前台几何结论");

    // BUSY 仅在有几何全屏时正向，且不产生独立原因位
    const ImmersiveVerdict busy_plain = EvaluateImmersive(BaseEvidence(kQunsBusy));
    Check(!IsPositive(busy_plain) && busy_plain.reasons == 0, "BUSY 无几何不抑制");
    const ImmersiveVerdict busy_full =
        EvaluateImmersive(WithFullscreenForeground(kQunsBusy));
    Check(IsPositive(busy_full), "BUSY 配合几何全屏正向");
    Check(busy_full.reasons == Bit(ImmersiveReason::GeometricFullscreen),
          "BUSY 不产生独立原因位");
    Check(busy_full.foreground_fullscreen && busy_full.session_occluding,
          "BUSY 几何全屏标记前台全屏与实际占用");

    // 单独 QUNS 状态不正向
    for (const uint32_t quns : {kQunsAccepts, kQunsQuiet, kQunsApp, 99u}) {
        const ImmersiveVerdict verdict = EvaluateImmersive(BaseEvidence(quns));
        Check(!IsPositive(verdict) && verdict.reasons == 0 && !verdict.session_occluding,
              "ACCEPTS/QUIET/APP/未知值不单独正向");
    }
    Check(!IsPositive(EvaluateImmersive(BaseEvidence(kQunsAccepts, false))),
          "查询失败不单独正向");

    // APP + 几何全屏
    const ImmersiveVerdict app_full =
        EvaluateImmersive(WithFullscreenForeground(kQunsApp));
    Check(IsPositive(app_full) &&
              app_full.reasons == Bit(ImmersiveReason::GeometricFullscreen),
          "APP 由几何规则判定全屏");
    // 查询失败仍由几何判定
    const ImmersiveVerdict query_failed =
        EvaluateImmersive(WithFullscreenForeground(kQunsAccepts, false));
    Check(IsPositive(query_failed) &&
              query_failed.reasons == Bit(ImmersiveReason::GeometricFullscreen),
          "QUNS 查询失败仍按几何判定");

    // NOT_PRESENT 为不可判定门
    const ImmersiveVerdict not_present =
        EvaluateImmersive(WithFullscreenForeground(kQunsNotPresent));
    Check(HasNeutralReason(not_present, ImmersiveNeutralReason::PlatformUnavailable),
          "NOT_PRESENT 标记不可判定");
    Check(!IsPositive(not_present) && not_present.reasons == 0 &&
              !not_present.session_occluding && !not_present.foreground_fullscreen,
          "NOT_PRESENT 不产生正向、原因位或占用");

    // 状态机在 NOT_PRESENT 下不进入、不退出、不推进保持计时
    ImmersiveStateMachine machine;
    ImmersiveVerdict negative;
    uint64_t wake = 0;
    Check(!machine.Update(not_present, 10, kHoldTiming, &wake), "未抑制时 NOT_PRESENT 保持未抑制");
    Check(!machine.suppressed() && wake == 0, "NOT_PRESENT 不进入抑制");
    machine.Update(PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen)), 100, kHoldTiming,
                   &wake);
    Check(machine.suppressed(), "正向证据进入抑制");
    machine.Update(negative, 1000, kHoldTiming, &wake);
    Check(wake == 1600, "负向证据开始退出保持");
    const ImmersiveVerdict unavailable = EvaluateImmersive(BaseEvidence(kQunsNotPresent));
    machine.Update(unavailable, 1700, kHoldTiming, &wake);
    Check(machine.suppressed(), "NOT_PRESENT 不推进退出抑制");
    Check(machine.reasons() == Bit(ImmersiveReason::GeometricFullscreen),
          "NOT_PRESENT 保留原因位");
    Check(wake == 0, "NOT_PRESENT 不产生退出唤醒");
    machine.Update(negative, 2000, kHoldTiming, &wake);
    Check(machine.suppressed() && wake == 2600, "NOT_PRESENT 清除旧退出保持并重新计时");
    machine.Update(negative, 2599, kHoldTiming, &wake);
    Check(machine.suppressed(), "重新计时未满保持期不退出");
    machine.Update(negative, 2600, kHoldTiming, &wake);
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
    Check(!IsPositive(EvaluateImmersive(secondary)), "副屏全屏不抑制");

    ImmersiveEvidence secondary_d3d = BaseEvidence(kQunsD3dFullscreen);
    secondary_d3d.foreground = secondary.foreground;
    const ImmersiveVerdict secondary_d3d_verdict = EvaluateImmersive(secondary_d3d);
    Check(!IsPositive(secondary_d3d_verdict), "副屏 D3D 不抑制");
    Check(!secondary_d3d_verdict.session_occluding, "副屏 D3D 不标记主屏占用");

    // D3D + 主屏已最大化装饰窗
    ImmersiveEvidence maximized = BaseEvidence(kQunsD3dFullscreen);
    maximized.foreground.known = true;
    maximized.foreground.on_target_monitor = true;
    maximized.foreground.primary = FullScreenSurface();
    maximized.foreground.primary.maximized = true;
    maximized.foreground.primary.resizable_frame = true;
    maximized.foreground.primary.has_caption = true;
    Check(!IsPositive(EvaluateImmersive(maximized)), "D3D 下最大化装饰窗不抑制");

    // D3D + 非最大化带标题栏可调整窗口覆盖 95%
    ImmersiveEvidence decorated = BaseEvidence(kQunsD3dFullscreen);
    decorated.foreground.known = true;
    decorated.foreground.on_target_monitor = true;
    decorated.foreground.primary = FullScreenSurface();
    decorated.foreground.primary.frame = Rect(48, 27, 1872, 1053);
    decorated.foreground.primary.has_caption = true;
    decorated.foreground.primary.resizable_frame = true;
    const ImmersiveVerdict decorated_verdict = EvaluateImmersive(decorated);
    Check(!IsPositive(decorated_verdict), "D3D 下普通标题栏覆盖 95% 仍拒绝");

    // D3D + 无边框小窗覆盖 <90%
    ImmersiveEvidence small = BaseEvidence(kQunsD3dFullscreen);
    small.foreground.known = true;
    small.foreground.on_target_monitor = true;
    small.foreground.primary = FullScreenSurface();
    small.foreground.primary.frame = Rect(192, 108, 1728, 972);
    Check(!IsPositive(EvaluateImmersive(small)), "D3D 下无边框小窗不抑制");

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
        Check(!IsPositive(EvaluateImmersive(excluded)),
              "D3D 下被排除表面不抑制");
    }

    // D3D + 合格无边框窗口覆盖 95%
    ImmersiveEvidence borderless = BaseEvidence(kQunsD3dFullscreen);
    borderless.foreground.known = true;
    borderless.foreground.on_target_monitor = true;
    borderless.foreground.primary = FullScreenSurface();
    borderless.foreground.primary.frame = Rect(48, 27, 1872, 1053);
    const ImmersiveVerdict borderless_verdict = EvaluateImmersive(borderless);
    Check(IsPositive(borderless_verdict) &&
              borderless_verdict.reasons == Bit(ImmersiveReason::D3dFullscreen),
          "D3D 下合格无边框 95% 抑制");

    // 90% 精确边界通过，89.9% 拒绝
    ImmersiveEvidence boundary = borderless;
    boundary.foreground.primary.frame = Rect(96, 54, 1824, 1026);
    Check(IsPositive(EvaluateImmersive(boundary)), "D3D 覆盖 90% 精确边界通过");
    boundary.foreground.primary.frame = Rect(96, 54, 1823, 1026);
    Check(!IsPositive(EvaluateImmersive(boundary)), "D3D 覆盖 89.9% 拒绝");

    // 跨屏覆盖主屏按几何全屏抑制
    ImmersiveEvidence cross = BaseEvidence(kQunsAccepts);
    cross.foreground.known = true;
    cross.foreground.on_target_monitor = true;
    cross.foreground.primary = FullScreenSurface();
    cross.foreground.primary.frame = Rect(-1920, 0, 1920, 1080);
    const ImmersiveVerdict cross_verdict = EvaluateImmersive(cross);
    Check(IsPositive(cross_verdict) &&
              (cross_verdict.reasons & Bit(ImmersiveReason::GeometricFullscreen)) != 0,
          "跨屏覆盖主屏抑制");

    // D3D 前台不在目标显示器
    ImmersiveEvidence off = borderless;
    off.foreground.on_target_monitor = false;
    Check(!IsPositive(EvaluateImmersive(off)), "D3D 前台不在目标显示器不抑制");
}

void TestGeometry() {
    using namespace gw;
    ImmersiveEvidence base = BaseEvidence(kQunsAccepts);
    base.foreground.known = true;
    base.foreground.on_target_monitor = true;
    base.foreground.primary = FullScreenSurface();

    // 整框平移 ±2px 在容差内通过，±3px 拒绝
    base.foreground.primary.frame = Rect(2, 0, 1922, 1080);
    Check(IsPositive(EvaluateImmersive(base)), "整框 +2px 在容差内通过");
    base.foreground.primary.frame = Rect(-2, 0, 1918, 1080);
    Check(IsPositive(EvaluateImmersive(base)), "整框 -2px 在容差内通过");
    base.foreground.primary.frame = Rect(3, 0, 1923, 1080);
    Check(!IsPositive(EvaluateImmersive(base)), "整框 +3px 超出容差拒绝");
    base.foreground.primary.frame = Rect(-3, 0, 1917, 1080);
    Check(!IsPositive(EvaluateImmersive(base)), "整框 -3px 超出容差拒绝");
    base.foreground.primary.frame = Rect(0, 0, 1920, 1080);
    base.foreground.primary.frame.left = 3;
    Check(!IsPositive(EvaluateImmersive(base)), "单边内缩 3px 拒绝");
    base.foreground.primary.frame = Rect(0, 0, 1920, 1080);
    base.foreground.primary.frame.left = 2;
    base.foreground.primary.frame.top = 2;
    base.foreground.primary.frame.right = 1918;
    base.foreground.primary.frame.bottom = 1078;
    Check(IsPositive(EvaluateImmersive(base)), "四边内缩 2px 通过");
    base.foreground.primary.frame = Rect(-300, -100, 2500, 1300);
    Check(IsPositive(EvaluateImmersive(base)), "超出屏幕边界的覆盖窗口通过");

    // 负坐标显示器
    ImmersiveEvidence negative = BaseEvidence(kQunsAccepts);
    negative.target_monitor = Rect(-1920, -200, 0, 880);
    negative.foreground.known = true;
    negative.foreground.on_target_monitor = true;
    negative.foreground.primary = FullScreenSurface();
    negative.foreground.primary.frame = Rect(-1922, -200, 2, 880);
    Check(IsPositive(EvaluateImmersive(negative)), "负坐标显示器容差覆盖通过");
    negative.foreground.primary.frame = Rect(-1917, -200, 0, 880);
    Check(!IsPositive(EvaluateImmersive(negative)), "负坐标显示器超出容差拒绝");

    // 空目标与零尺寸窗口
    ImmersiveEvidence zero_target = BaseEvidence(kQunsAccepts);
    zero_target.target_monitor = Rect(0, 0, 0, 1080);
    zero_target.foreground = base.foreground;
    Check(!IsPositive(EvaluateImmersive(zero_target)), "零尺寸目标显示器拒绝");
    base.foreground.primary.frame = Rect(0, 0, 0, 0);
    Check(!IsPositive(EvaluateImmersive(base)), "零尺寸窗口矩形拒绝");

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
        Check(!IsPositive(EvaluateImmersive(excluded)), "排除表面不构成全屏");
    }

    // 自定义标题栏最大化与普通标题栏最大化均排除
    ImmersiveEvidence custom_max = WithFullscreenForeground(kQunsAccepts);
    custom_max.foreground.primary.maximized = true;
    custom_max.foreground.primary.resizable_frame = true;
    custom_max.foreground.primary.has_caption = false;
    Check(!IsPositive(EvaluateImmersive(custom_max)), "自定义标题栏最大化窗口排除");
    custom_max.foreground.primary.has_caption = true;
    Check(!IsPositive(EvaluateImmersive(custom_max)), "普通标题栏最大化窗口排除");

    // 仅 IsZoomed 无 WS_THICKFRAME 或仅带边框未最大化仍按全屏
    ImmersiveEvidence only_zoomed = WithFullscreenForeground(kQunsAccepts);
    only_zoomed.foreground.primary.maximized = true;
    only_zoomed.foreground.primary.resizable_frame = false;
    Check(IsPositive(EvaluateImmersive(only_zoomed)), "仅最大化无可调整边框仍判定全屏");
    ImmersiveEvidence only_frame = WithFullscreenForeground(kQunsAccepts);
    only_frame.foreground.primary.resizable_frame = true;
    only_frame.foreground.primary.has_caption = true;
    Check(IsPositive(EvaluateImmersive(only_frame)), "带边框未最大化覆盖仍判定全屏");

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

void TestSwitchOverlayClass() {
    using namespace gw;
    for (const wchar_t* name : {L"XamlExplorerHostIslandWindow", L"MultitaskingViewFrame",
                                L"#32771"}) {
        Check(IsSwitchOverlayClass(name), "覆盖层类目匹配命中");
    }
    // 桌面、任务栏、缩略图、输入法与菜单不是切换界面本身
    for (const wchar_t* name : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"#32768",
                                L"ForegroundStaging", L"TaskListThumbnailWnd", L"IME"}) {
        Check(!IsSwitchOverlayClass(name), "非切换界面不归为覆盖层");
    }
    Check(!IsSwitchOverlayClass(L"xamlexplorerhostislandwindow"), "覆盖层类名区分大小写");
    Check(!IsSwitchOverlayClass(L""), "空类名不归为覆盖层");
    Check(SwitchOverlayClasses().size() == static_cast<size_t>(kSwitchOverlayClassCount),
          "覆盖层类目数量与常量一致");
}

void TestSwitchSessionHold() {
    using namespace gw;
    // 前台切换器接管时不产生正向或负向判定
    ImmersiveEvidence switcher = WithFullscreenForeground(kQunsAccepts);
    switcher.foreground.primary.shell_window = true;
    switcher.foreground.primary.task_switcher = true;
    const ImmersiveVerdict verdict = EvaluateImmersive(switcher);
    Check(HasNeutralReason(verdict, ImmersiveNeutralReason::SwitchSession),
          "切换器前台标记切换会话");
    Check(!IsPositive(verdict), "切换器前台不产生正向判定");
    Check(!verdict.session_occluding, "切换器前台不产生实时占用");

    // 覆盖层可见即成立，不要求前台归属
    ImmersiveEvidence overlay = WithFullscreenForeground(kQunsAccepts);
    overlay.switch_overlay_visible = true;
    const ImmersiveVerdict overlay_verdict = EvaluateImmersive(overlay);
    Check(HasNeutralReason(overlay_verdict, ImmersiveNeutralReason::SwitchSession),
          "覆盖层可见标记切换会话");
    Check(!IsPositive(overlay_verdict), "覆盖层前台不产生正向判定");

    // owner 链上的切换器同样识别
    ImmersiveEvidence owner_switcher = BaseEvidence(kQunsAccepts);
    owner_switcher.foreground.known = true;
    owner_switcher.foreground.primary = FullScreenSurface();
    owner_switcher.foreground.primary.frame = Rect(0, 0, 400, 300);
    owner_switcher.foreground.owner_count = 1;
    owner_switcher.foreground.owners[0] = FullScreenSurface();
    owner_switcher.foreground.owners[0].task_switcher = true;
    Check(HasNeutralReason(EvaluateImmersive(owner_switcher),
                           ImmersiveNeutralReason::SwitchSession),
          "owner 链切换器识别为切换会话");

    // 第 4 层 owner 仍在遍历范围内
    ImmersiveEvidence deep_owner = BaseEvidence(kQunsAccepts);
    deep_owner.foreground.known = true;
    deep_owner.foreground.primary = FullScreenSurface();
    deep_owner.foreground.primary.frame = Rect(0, 0, 400, 300);
    deep_owner.foreground.owner_count = 4;
    deep_owner.foreground.owners[3] = FullScreenSurface();
    deep_owner.foreground.owners[3].task_switcher = true;
    Check(HasNeutralReason(EvaluateImmersive(deep_owner),
                           ImmersiveNeutralReason::SwitchSession),
          "第 4 层 owner 切换器识别为切换会话");

    // 抑制中遇到切换器：保持抑制、刷新结算，不启动退出保持
    ImmersiveStateMachine machine;
    const ImmersiveVerdict positive = PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen));
    const ImmersiveVerdict negative;
    const ImmersiveVerdict transient = SwitchNeutralVerdict();
    uint64_t wake = 0;
    machine.Update(positive, 0, kSwitchTiming, &wake);
    machine.Update(negative, 1000, kSwitchTiming, &wake);
    Check(wake == 2200, "负向建立切换结算");
    Check(machine.Update(transient, 1200, kSwitchTiming, &wake) && wake == 2400,
          "切换会话保持抑制并刷新结算截止");
    Check(machine.reasons() == positive.reasons, "切换会话不改写原因位");
    machine.Update(negative, 2400, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 3600, "切换会话后首个负向重新建立完整结算");
    machine.Update(negative, 3600, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 4200, "结算到期进入退出保持");
    machine.Update(negative, 4200, kSwitchTiming, &wake);
    Check(!machine.suppressed(), "结算与保持到期后退出");

    // 未抑制时切换器不引入抑制
    machine.Reset();
    Check(!machine.Update(transient, 3000, kSwitchTiming, &wake) && !machine.suppressed(),
          "未抑制时切换器不引入抑制");

    // 与锁屏不可判定叠加时仍保持原态
    machine.Update(positive, 4000, kSwitchTiming, &wake);
    machine.Update(negative, 5000, kSwitchTiming, &wake);
    Check(wake == 6200, "负向建立结算");
    Check(machine.Update(UnavailableNeutralVerdict(), 5100, kSwitchTiming, &wake) && wake == 0,
          "不可判定保持抑制且不报告唤醒");
    machine.Update(negative, 6200, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 7400, "不可判定后首个负向重新建立完整结算");
    machine.Update(negative, 7400, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 8000, "结算到期后进入退出保持");
}

void TestSwitchSettle() {
    using namespace gw;
    ImmersiveStateMachine machine;
    const ImmersiveVerdict positive = PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen));
    const ImmersiveVerdict negative;
    uint64_t wake = 0;

    // 切换器驻留 10 秒：结算持续刷新，永不进入保持
    machine.Update(positive, 0, kSwitchTiming, &wake);
    for (uint64_t now = 1000; now <= 10000; now += 1000) {
        machine.Update(SwitchNeutralVerdict(), now, kSwitchTiming, &wake);
        Check(machine.suppressed() && wake == now + 1200,
              "切换器驻留期间抑制保持且结算持续刷新");
    }

    // 切换器消失后仍需完整结算与保持
    machine.Update(negative, 11000, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 12200, "切换结束建立完整结算");
    machine.Update(negative, 12199, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 12200, "结算未到期不进入保持");
    machine.Update(negative, 12200, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 12800, "结算到期进入退出保持");
    machine.Update(negative, 12800, kSwitchTiming, &wake);
    Check(!machine.suppressed(), "结算与保持全部到期后退出");

    // 快速往返：结算内恢复正向，清空全部计时
    machine.Update(positive, 20000, kSwitchTiming, &wake);
    machine.Update(negative, 21000, kSwitchTiming, &wake);
    Check(wake == 22200, "再次建立结算");
    Check(machine.Update(positive, 21500, kSwitchTiming, &wake) && wake == 0,
          "结算内恢复正向立即取消退出计时");
    machine.Update(negative, 21600, kSwitchTiming, &wake);
    Check(wake == 22800, "恢复后新的负向重新建立完整结算");

    // 显示配置变化从调用时刻重算结算
    machine.Update(positive, 30000, kSwitchTiming, &wake);
    machine.Update(negative, 31000, kSwitchTiming, &wake);
    Check(wake == 32200, "配置变化前结算建立");
    machine.RestartExitHold(31500, kSwitchTiming);
    machine.Update(negative, 32700, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 33300, "配置变化后重新起算结算与保持");

    // 关闭结算期时保持既有语义
    machine.Reset();
    machine.Update(positive, 0, kHoldTiming, &wake);
    machine.Update(negative, 1000, kHoldTiming, &wake);
    Check(wake == 1600, "关闭结算期时负向直接进入保持");
}

void TestSessionRestore() {
    using namespace gw;
    ImmersiveEvidence evidence = BaseEvidence(kQunsAccepts);
    evidence.foreground.known = true;
    evidence.foreground.on_target_monitor = true;
    evidence.foreground.primary = FullScreenSurface();
    evidence.session_known = true;
    evidence.session_window = FullScreenSurface();
    evidence.session_in_foreground_chain = true;

    // 会话窗口被最小化且仍在前台链路：中性
    evidence.foreground.primary.minimized = true;
    evidence.session_window.minimized = true;
    const ImmersiveVerdict minimized = EvaluateImmersive(evidence);
    Check(HasNeutralReason(minimized, ImmersiveNeutralReason::SessionRestore),
          "会话窗口最小化按还原处理");
    Check(!IsPositive(minimized) && !IsNegative(minimized), "会话还原不产生正向或负向");

    // cloaked 同样按还原处理
    evidence.foreground.primary.minimized = false;
    evidence.foreground.primary.cloaked = true;
    evidence.session_window.minimized = false;
    evidence.session_window.cloaked = true;
    Check(HasNeutralReason(EvaluateImmersive(evidence), ImmersiveNeutralReason::SessionRestore),
          "会话窗口 cloaked 按还原处理");

    // 前台未知时同样按还原处理
    evidence.foreground.known = false;
    evidence.session_in_foreground_chain = false;
    Check(HasNeutralReason(EvaluateImmersive(evidence), ImmersiveNeutralReason::SessionRestore),
          "空前台时会话还原仍成立");

    // 前台是其他窗口时不按还原处理
    evidence.foreground.known = true;
    evidence.session_in_foreground_chain = false;
    evidence.foreground.primary = FullScreenSurface();
    evidence.foreground.primary.frame = Rect(100, 100, 900, 700);
    Check(IsNegative(EvaluateImmersive(evidence)),
          "会话窗口不在前台链路时按负向处理");

    // 会话窗口仍可见但不覆盖：真实退出，不按还原处理
    evidence.session_in_foreground_chain = true;
    evidence.session_window.cloaked = false;
    evidence.session_window.minimized = false;
    evidence.session_window.frame = Rect(100, 100, 900, 700);
    evidence.foreground.primary = FullScreenSurface();
    evidence.foreground.primary.frame = Rect(100, 100, 900, 700);
    Check(IsNegative(EvaluateImmersive(evidence)), "窗口化还原按负向处理");

    // 状态机：还原中性有上限，上限后按负向进入结算与保持
    ImmersiveStateMachine machine;
    uint64_t wake = 0;
    machine.Update(PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen)), 0, kSwitchTiming,
                   &wake);
    const ImmersiveVerdict restore = RestoreNeutralVerdict();
    machine.Update(restore, 1000, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 5000, "会话还原中性报告上限唤醒");
    machine.Update(restore, 4999, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 5000, "上限前保持中性");
    machine.Update(restore, 5000, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 6200, "超过上限按负向建立结算");
    machine.Update(restore, 6200, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 6800, "上限耗尽后同一还原证据不再重新起算");
    machine.Update(restore, 6800, kSwitchTiming, &wake);
    Check(!machine.suppressed(), "同一还原证据持续时仍有界退出");

    // 还原为全屏时立即恢复正向并清空计时
    machine.Update(PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen)), 7000, kSwitchTiming,
                   &wake);
    machine.Update(restore, 8000, kSwitchTiming, &wake);
    Check(machine.suppressed() && wake == 12000, "证据改变后还原上限重新计时");
    machine.Update(PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen)), 8500, kSwitchTiming,
                   &wake);
    Check(machine.suppressed() && wake == 0, "还原为全屏立即恢复正向");
}

void TestSessionOccupation() {
    using namespace gw;
    // 前台在副屏、会话窗口仍覆盖主屏：保持沉浸会话
    ImmersiveEvidence evidence = BaseEvidence(kQunsAccepts);
    evidence.foreground.known = true;
    evidence.foreground.on_target_monitor = false;
    evidence.foreground.primary = FullScreenSurface();
    evidence.foreground.primary.frame = Rect(1920, 0, 3840, 1080);
    evidence.session_known = true;
    evidence.session_window = FullScreenSurface();
    const ImmersiveVerdict verdict = EvaluateImmersive(evidence);
    Check(IsPositive(verdict), "副屏前台时主屏会话仍正向");
    Check((verdict.reasons & Bit(ImmersiveReason::SessionOccupation)) != 0,
          "副屏前台置会话占用原因位");
    Check(verdict.session_occluding && !verdict.foreground_fullscreen,
          "会话占用标记实时占用但不标记前台全屏");

    // 会话窗口最小化后不再构成占用
    evidence.session_window.minimized = true;
    Check(!IsPositive(EvaluateImmersive(evidence)), "会话窗口最小化后不构成占用");

    // 前台本身就在主屏时不触发会话占用原因位
    evidence.session_window.minimized = false;
    evidence.foreground.on_target_monitor = true;
    const ImmersiveVerdict on_target = EvaluateImmersive(evidence);
    Check(!((on_target.reasons & Bit(ImmersiveReason::SessionOccupation)) != 0),
          "前台在主屏时不使用会话占用原因位");
}

void TestOverlayPredicates() {
    using namespace gw;
    // 覆盖层候选：可见、未 cloak、非本进程、有外框，且自身为前台或修饰键按下
    SwitchOverlayFacts facts;
    facts.valid = true;
    facts.visible = true;
    facts.has_frame = true;
    facts.is_foreground = true;
    Check(AcceptSwitchOverlay(facts, false), "前台覆盖层候选成立");
    facts.is_foreground = false;
    Check(!AcceptSwitchOverlay(facts, false), "非前台且无修饰键不成立");
    Check(AcceptSwitchOverlay(facts, true), "修饰键按下时覆盖层成立");
    SwitchOverlayFacts excluded = facts;
    excluded.visible = false;
    Check(!AcceptSwitchOverlay(excluded, true), "不可见覆盖层不成立");
    excluded = facts;
    excluded.cloaked = true;
    Check(!AcceptSwitchOverlay(excluded, true), "cloaked 覆盖层不成立");
    excluded = facts;
    excluded.own_process = true;
    Check(!AcceptSwitchOverlay(excluded, true), "本进程窗口不成立");
    excluded = facts;
    excluded.has_frame = false;
    Check(!AcceptSwitchOverlay(excluded, true), "无有效外框不成立");
    excluded = facts;
    excluded.valid = false;
    Check(!AcceptSwitchOverlay(excluded, true), "无效窗口不成立");

    // 条件重扫：修饰键按下或前台不构成正向
    Check(ShouldRescanSwitchOverlay(true, true), "修饰键按下允许重扫");
    Check(ShouldRescanSwitchOverlay(true, false), "修饰键按下且无正向允许重扫");
    Check(!ShouldRescanSwitchOverlay(false, true), "正常正向前台不重扫");
    Check(ShouldRescanSwitchOverlay(false, false), "无正向时允许重扫");

    // 缓存可用性：句柄存活且进程一致
    Check(SwitchOverlayCacheUsable(true, 0, 123), "未记录进程时缓存可用");
    Check(SwitchOverlayCacheUsable(true, 123, 123), "进程一致时缓存可用");
    Check(!SwitchOverlayCacheUsable(true, 123, 456), "进程变化时缓存失效");
    Check(!SwitchOverlayCacheUsable(false, 123, 123), "句柄失效时缓存不可用");

    // 会话窗口覆盖判定：2px 容差
    WindowSurfaceFacts surface = FullScreenSurface();
    const ScreenRect monitor = Rect(0, 0, 1920, 1080);
    Check(ImmersiveSurfaceCoversMonitor(surface, monitor), "完整覆盖成立");
    surface.frame = Rect(-2, -2, 1922, 1082);
    Check(ImmersiveSurfaceCoversMonitor(surface, monitor), "外扩 2px 仍覆盖");
    surface.frame = Rect(2, 2, 1918, 1078);
    Check(ImmersiveSurfaceCoversMonitor(surface, monitor), "四边内缩 2px 仍覆盖");
    surface.frame = Rect(3, 0, 1923, 1080);
    Check(!ImmersiveSurfaceCoversMonitor(surface, monitor), "单边内缩 3px 不覆盖");
    surface.frame = Rect(100, 100, 900, 700);
    Check(!ImmersiveSurfaceCoversMonitor(surface, monitor), "窗口化外框不覆盖");
    Check(!ImmersiveSurfaceCoversMonitor(surface, Rect(0, 0, 0, 0)), "无效目标显示器不覆盖");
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
    const ImmersiveVerdict owner_positive = EvaluateImmersive(evidence);
    Check(IsPositive(owner_positive), "第 2 层 owner 全屏触发抑制");
    Check(owner_positive.session_index == 2, "第 2 层 owner 返回正确会话序号");

    // 第 4 层 owner 全屏覆盖
    evidence.foreground.owners[1] = WindowSurfaceFacts{};
    evidence.foreground.owners[3] = FullScreenSurface();
    const ImmersiveVerdict deep_owner_positive = EvaluateImmersive(evidence);
    Check(IsPositive(deep_owner_positive), "第 4 层 owner 全屏触发抑制");
    Check(deep_owner_positive.session_index == 4, "第 4 层 owner 返回正确会话序号");

    // 无可覆盖 owner
    evidence.foreground.owners[3] = WindowSurfaceFacts{};
    Check(!IsPositive(EvaluateImmersive(evidence)), "无覆盖 owner 不抑制");

    // 不可见/cloak/外壳 owner 被跳过
    evidence.foreground.owners[0] = FullScreenSurface();
    evidence.foreground.owners[0].visible = false;
    evidence.foreground.owners[1] = FullScreenSurface();
    evidence.foreground.owners[1].cloaked = true;
    evidence.foreground.owners[2] = FullScreenSurface();
    evidence.foreground.owners[2].shell_window = true;
    Check(!IsPositive(EvaluateImmersive(evidence)), "被排除 owner 跳过");

    // 超过 4 层不参与：只检查 4 层数组范围
    evidence.foreground.owners[2] = WindowSurfaceFacts{};
    evidence.foreground.owner_count = 5;
    Check(!IsPositive(EvaluateImmersive(evidence)), "超出 4 层 owner 不参与判定");

    // 主候选全屏时序号为 0
    const ImmersiveVerdict primary = EvaluateImmersive(WithFullscreenForeground(kQunsAccepts));
    Check(primary.session_index == 0, "主候选全屏返回序号 0");
    Check(EvaluateImmersive(BaseEvidence(kQunsPresentation)).session_index == -1,
          "演示模式无会话窗口序号");
}

void TestReasonsAndOcclusion() {
    using namespace gw;
    // 多原因叠加稳定且幂等
    ImmersiveEvidence all = WithFullscreenForeground(kQunsPresentation);
    // 演示模式与几何同时命中
    ImmersiveVerdict first = EvaluateImmersive(all);
    Check(IsPositive(first) &&
              (first.reasons & Bit(ImmersiveReason::PresentationMode)) != 0 &&
              (first.reasons & Bit(ImmersiveReason::GeometricFullscreen)) != 0,
          "演示与几何原因同时置位");
    Check((first.reasons & Bit(ImmersiveReason::D3dFullscreen)) == 0,
          "非 D3D 状态不置 D3D 位");
    const ImmersiveVerdict second = EvaluateImmersive(all);
    Check(IsPositive(second) == IsPositive(first) && first.reasons == second.reasons &&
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
    ImmersiveVerdict positive =
        PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen) |
                        Bit(ImmersiveReason::D3dFullscreen));
    ImmersiveVerdict negative;
    uint64_t wake = 0;
    machine.Update(positive, 0, kHoldTiming, &wake);
    const uint32_t entered_reasons = machine.reasons();
    machine.Update(negative, 100, kHoldTiming, &wake);
    Check(machine.suppressed() && machine.reasons() == entered_reasons,
          "退出保持期保留进入原因位");
    ImmersiveVerdict presentation_positive =
        PositiveVerdict(Bit(ImmersiveReason::PresentationMode));
    machine.Update(presentation_positive, 200, kHoldTiming, &wake);
    Check(machine.suppressed() && machine.reasons() == entered_reasons,
          "保持期原因变化不覆盖冻结原因位");
}

void TestStateMachine() {
    using namespace gw;
    ImmersiveStateMachine machine;
    ImmersiveVerdict positive = PositiveVerdict(Bit(ImmersiveReason::GeometricFullscreen));
    ImmersiveVerdict negative;

    uint64_t wake = 12345;
    Check(machine.Update(positive, 100, kHoldTiming, &wake), "首帧正向立即进入");
    Check(machine.suppressed() && machine.reasons() == positive.reasons && wake == 0,
          "进入后记录原因且无待唤醒");

    Check(machine.Update(negative, 1000, kHoldTiming, &wake), "单次负向未满保持期保持抑制");
    Check(wake == 1600, "退出唤醒时刻精确等于截止时间");
    Check(machine.Update(negative, 1599, kHoldTiming, &wake) && wake == 1600,
          "未到期前保持并持续报告截止时刻");
    Check(!machine.Update(negative, 1600, kHoldTiming, &wake), "满保持期到期退出");
    Check(!machine.suppressed() && machine.reasons() == 0 && wake == 0, "退出清空原因");

    // hold=0 立即退出
    machine.Update(positive, 2000, kHoldTiming, &wake);
    Check(!machine.Update(negative, 2100, ImmersiveTiming{0, 0, 4000}, &wake) &&
              !machine.suppressed(),
          "hold 为 0 时负向立即退出");

    // 保持期再次正向取消退出计时并重新起算
    machine.Update(positive, 3000, kHoldTiming, &wake);
    machine.Update(negative, 4000, kHoldTiming, &wake);
    Check(wake == 4600, "开始退出保持");
    Check(machine.Update(positive, 4200, kHoldTiming, &wake) && wake == 0,
          "保持期再次正向取消退出计时");
    machine.Update(negative, 4300, kHoldTiming, &wake);
    Check(wake == 4900, "取消后新的负向重新起算完整保持期");

    // 同一时刻重复调用幂等
    uint64_t wake_same = 0;
    machine.Update(negative, 4300, kHoldTiming, &wake_same);
    Check(machine.suppressed() && wake_same == 4900, "同一时刻重复调用幂等");

    // 时间倒退不产生无符号下溢并重新计时
    machine.Update(negative, 3500, kHoldTiming, &wake);
    Check(machine.suppressed() && wake == 4100, "时间倒退重新计时且无下溢");
    machine.Update(negative, 3500, kHoldTiming, &wake);
    Check(wake == 4100, "倒退后同一时刻重复调用幂等");

    // RestartExitHold 在保持期从调用时刻重算；正向/未抑制无操作
    machine.Reset();
    machine.Update(positive, 0, kHoldTiming, &wake);
    machine.Update(negative, 1000, kHoldTiming, &wake);
    Check(wake == 1600, "退出保持建立");
    machine.RestartExitHold(1200, kHoldTiming);
    machine.Update(negative, 1200, kHoldTiming, &wake);
    Check(wake == 1800, "RestartExitHold 将截止时刻重置为调用时刻加保持时长");
    Check(machine.suppressed() && machine.reasons() == positive.reasons,
          "RestartExitHold 不改变抑制态与原因位");
    machine.RestartExitHold(1300, kHoldTiming);
    machine.Update(negative, 1300, kHoldTiming, &wake);
    Check(wake == 1900, "连续 RestartExitHold 从最新调用时刻计时");
    machine.RestartExitHold(0, kHoldTiming);
    machine.Update(negative, 1900, kHoldTiming, &wake);
    Check(!machine.suppressed(), "重置后满保持期仍可退出");

    machine.Update(positive, 0, kHoldTiming, &wake);
    machine.RestartExitHold(9999, kHoldTiming);
    machine.Update(negative, 5000, kHoldTiming, &wake);
    Check(wake == 5600, "正向抑制时 RestartExitHold 无操作");

    // 未抑制时 RestartExitHold 无操作
    machine.Reset();
    machine.RestartExitHold(100, kHoldTiming);
    machine.Update(positive, 200, kHoldTiming, &wake);
    Check(machine.suppressed() && machine.reasons() == positive.reasons,
          "Reset 后重新进入正常");

    // 不可判定保持状态并清除退出计时
    machine.Update(positive, 0, kHoldTiming, &wake);
    machine.Update(negative, 1000, kHoldTiming, &wake);
    machine.Update(UnavailableNeutralVerdict(), 1700, kHoldTiming, &wake);
    Check(machine.suppressed() && wake == 0, "不可判定保持抑制且不报告唤醒");
    machine.Update(negative, 1800, kHoldTiming, &wake);
    Check(wake == 2400, "不可判定清除旧保持计时并重新起算");

    // Reset 清空全部状态
    machine.Update(positive, 0, kHoldTiming, &wake);
    machine.Update(negative, 100, kHoldTiming, &wake);
    machine.Reset();
    Check(!machine.suppressed() && machine.reasons() == 0, "Reset 清空状态与原因");
    machine.Update(negative, 200, kHoldTiming, &wake);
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
}

}  // namespace

ImmersiveTestSummary RunImmersiveTests() {
    std::cout << "Immersive tests\n";
    TestQunsMapping();
    TestSecondaryAndD3d();
    TestGeometry();
    TestShellChromeClass();
    TestTaskSwitcherChromeClass();
    TestSwitchOverlayClass();
    TestOverlayPredicates();
    TestSwitchSessionHold();
    TestSwitchSettle();
    TestSessionRestore();
    TestSessionOccupation();
    TestOwnerChain();
    TestReasonsAndOcclusion();
    TestStateMachine();
    TestPresentation();
    TestImmersiveEntranceTimeline();
    ImmersiveTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    std::cout << "Immersive checks=" << g_checks << " failures=" << g_failures << "\n";
    return summary;
}
