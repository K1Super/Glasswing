#include "platform/capture/capture_notice.h"
#include "platform/capture/screenshot_index.h"
#include "ui/core/motion/logo_motion.h"
#include "ui/core/theme/theme.h"
#include "ui/island/island_layout.h"
#include "ui/island/island_signal.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

struct SignalTestSummary {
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

void CheckNearD(double actual, double expected, double tolerance, const char* message) {
    Check(std::abs(actual - expected) <= tolerance, message);
}

void WriteBe32(std::uint8_t* target, std::uint32_t value) {
    target[0] = static_cast<std::uint8_t>(value >> 24);
    target[1] = static_cast<std::uint8_t>(value >> 16);
    target[2] = static_cast<std::uint8_t>(value >> 8);
    target[3] = static_cast<std::uint8_t>(value);
}

std::vector<std::uint8_t> MakePngHeader(std::uint32_t width, std::uint32_t height) {
    std::vector<std::uint8_t> bytes(24, 0);
    const std::uint8_t signature[8] = {0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A};
    for (int i = 0; i < 8; ++i) {
        bytes[static_cast<size_t>(i)] = signature[i];
    }
    bytes[12] = 'I';
    bytes[13] = 'H';
    bytes[14] = 'D';
    bytes[15] = 'R';
    WriteBe32(bytes.data() + 16, width);
    WriteBe32(bytes.data() + 20, height);
    return bytes;
}

void TestSignalFormatting() {
    using namespace gw;
    CaptureNotice notice;
    notice.kind = CaptureKind::Text;
    SignalText text = FormatSignal(notice);
    Check(text.title == L"已复制" && text.detail.empty(), "文本复制只显示已复制");

    notice.kind = CaptureKind::Image;
    text = FormatSignal(notice);
    Check(text.title == L"已复制" && text.detail.empty(), "图片复制统一显示已复制");

    notice.kind = CaptureKind::Files;
    for (const int count : {0, 1, 999, 1000}) {
        notice.count = count;
        text = FormatSignal(notice);
        if (count <= 0) {
            Check(text.title.empty() && text.detail.empty(), "文件数量为零不产生通知");
        } else {
            Check(text.title == L"已复制" && text.detail.empty(),
                  "文件复制统一显示已复制且不展示数量与文件名");
        }
    }

    notice.kind = CaptureKind::Screenshot;
    notice.width = 2560;
    notice.height = 1440;
    text = FormatSignal(notice);
    Check(text.title == L"已截图" && text.detail.empty(), "截图统一显示已截图");
    notice.width = 0;
    notice.height = 0;
    text = FormatSignal(notice);
    Check(text.title == L"已截图" && text.detail.empty(), "截图尺寸未知仍显示已截图");
}

void TestClipboardSlotAndPngHeader() {
    using namespace gw;
    ClipboardGateInput gate;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::None, "空剪贴板闸门无槽位");
    gate.excluded = true;
    gate.has_parsable_files = true;
    gate.has_text = true;
    gate.has_readable_dib = true;
    gate.has_valid_png = true;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::None, "排除格式永不入队");
    gate.excluded = false;
    gate.own_copy = true;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::None, "自身复制永不入队");
    gate.own_copy = false;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::Files, "文件优先于文本与图片");
    gate.has_parsable_files = false;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::Text, "文本优先于图片");
    gate.has_text = false;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::Image, "可读 DIB 选择图片槽");
    gate.has_readable_dib = false;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::Image, "有效 PNG 选择图片槽");
    gate.has_valid_png = false;
    Check(SelectClipboardSlot(gate) == ClipboardSlot::None, "无有效负载不选槽");

    const std::vector<std::uint8_t> header = MakePngHeader(2560, 1440);
    int width = 0;
    int height = 0;
    Check(PngSizeFromBytes(header.data(), header.size(), &width, &height) &&
              width == 2560 && height == 1440,
          "PNG 头解析大端宽高");
    Check(!PngSizeFromBytes(header.data(), 23, &width, &height), "PNG 短数据拒绝");
    std::vector<std::uint8_t> bad = header;
    bad[0] = 0;
    Check(!PngSizeFromBytes(bad.data(), bad.size(), &width, &height), "PNG 坏签名拒绝");
    bad = header;
    bad[12] = 'X';
    Check(!PngSizeFromBytes(bad.data(), bad.size(), &width, &height), "PNG 非 IHDR 拒绝");
    bad = MakePngHeader(0, 100);
    Check(!PngSizeFromBytes(bad.data(), bad.size(), &width, &height), "PNG 零宽拒绝");
    bad = MakePngHeader(100, 0);
    Check(!PngSizeFromBytes(bad.data(), bad.size(), &width, &height), "PNG 零高拒绝");
    bad = MakePngHeader(32769, 100);
    Check(!PngSizeFromBytes(bad.data(), bad.size(), &width, &height), "PNG 超上限宽拒绝");
    bad = MakePngHeader(100, 32769);
    Check(!PngSizeFromBytes(bad.data(), bad.size(), &width, &height), "PNG 超上限高拒绝");
}

gw::SignalActiveInput NormalActive(float elapsed, gw::CaptureKind kind) {
    gw::SignalActiveInput input;
    input.enter_elapsed = elapsed;
    input.text_elapsed = elapsed;
    input.kind = kind;
    return input;
}

void TestSignalActiveSampling() {
    using namespace gw;
    const SignalFrame start = SampleSignalActive(NormalActive(0.0f, CaptureKind::Text));
    CheckNear(start.resident_alpha, 1.0f, 0.0001f, "入场起点常驻内容可见");
    CheckNear(start.title_alpha, 0.0f, 0.0001f, "入场起点主文不可见");
    const SignalFrame settled = SampleSignalActive(NormalActive(0.34f, CaptureKind::Text));
    CheckNear(settled.resident_alpha, 0.0f, 0.0001f, "常驻内容 0.08s 退净");
    CheckNear(settled.title_alpha, 1.0f, 0.0001f, "文本主文窗口终点完全可见");
    CheckNear(settled.detail_alpha, 1.0f, 0.0001f, "文本辅文窗口终点完全可见");
    CheckNear(settled.title_shift, 0.0f, 0.0001f, "主文落位零位移");
    CheckNear(settled.detail_shift, 0.0f, 0.0001f, "辅文落位零位移");

    for (int i = 0; i <= 20; ++i) {
        const float elapsed = static_cast<float>(i) * 0.017f;
        const SignalFrame frame = SampleSignalActive(NormalActive(elapsed, CaptureKind::Text));
        if (elapsed >= 0.08f) {
            CheckNear(frame.resident_alpha, 0.0f, 0.0001f, "0.08s 后常驻恒为零");
        }
    }

    const SignalFrame before_title = SampleSignalActive(NormalActive(0.08f, CaptureKind::Text));
    CheckNear(before_title.title_alpha, 0.0f, 0.0001f, "主文起点前不可见");
    CheckNear(before_title.resident_alpha, 0.0f, 0.0001f, "主文起点与常驻零重叠");
    const SignalFrame after_title = SampleSignalActive(NormalActive(0.22f, CaptureKind::Text));
    CheckNear(after_title.title_alpha, 1.0f, 0.0001f, "主文终点完全可见");
    const SignalFrame before_copy_detail =
        SampleSignalActive(NormalActive(0.14f, CaptureKind::Text));
    CheckNear(before_copy_detail.detail_alpha, 0.0f, 0.0001f, "复制辅文起点前不可见");
    const SignalFrame after_copy_detail =
        SampleSignalActive(NormalActive(0.26f, CaptureKind::Text));
    CheckNear(after_copy_detail.detail_alpha, 1.0f, 0.0001f, "复制辅文终点完全可见");
    const SignalFrame before_shot_detail =
        SampleSignalActive(NormalActive(0.30f, CaptureKind::Screenshot));
    CheckNear(before_shot_detail.detail_alpha, 0.0f, 0.0001f, "截图辅文起点前不可见");
    const SignalFrame after_shot_detail =
        SampleSignalActive(NormalActive(0.44f, CaptureKind::Screenshot));
    CheckNear(after_shot_detail.detail_alpha, 1.0f, 0.0001f, "截图辅文终点完全可见");

    Check(SignalActiveSettled(0.34f, 0.34f, CaptureKind::Text), "文本入场 0.34s 落定");
    Check(SignalActiveSettled(0.44f, 0.44f, CaptureKind::Screenshot), "截图入场 0.44s 落定");
    Check(!SignalActiveSettled(0.34f, 0.20f, CaptureKind::Screenshot),
          "截图辅文未落定不算收敛");
    Check(!SignalActiveSettled(0.43f, 0.43f, CaptureKind::Screenshot),
          "截图 0.43s 尚未收敛");
    CheckNear(SignalSettleSeconds(CaptureKind::Text), 0.34f, 0.0001f, "文本落定时长");
    CheckNear(SignalSettleSeconds(CaptureKind::Screenshot), 0.44f, 0.0001f, "截图落定时长");
    CheckNear(SignalEnterTotalSeconds(0.0f, CaptureKind::Text), 0.34f, 0.0001f,
              "入场总时长偏移为零");
    CheckNear(SignalEnterTotalSeconds(0.2f, CaptureKind::Screenshot), 0.64f, 0.0001f,
              "换字后入场总时长按偏移推导");

    const IslandMetrics compact = MetricsFor(IslandState::Compact);
    CheckNear(compact.width, 156.0f, 0.001f, "紧凑提示保持紧凑宽度 156dip 不自呼吸");
    CheckNear(compact.height, 36.0f, 0.001f, "提示全程保持 36dip 高");
    CheckNear(compact.radius, 18.0f, 0.001f, "提示全程保持 18dip 圆角");
    for (float t = 0.0f; t <= 1.0f; t += 0.25f) {
        const IslandMetrics metrics = InterpolateMetrics(compact, compact, t);
        CheckNear(metrics.width, 156.0f, 0.001f, "提示全相位宽度不变");
    }
}

void TestSwapAndResumeContinuity() {
    using namespace gw;
    SignalActiveInput swap;
    swap.enter_elapsed = 0.20f;
    swap.text_elapsed = 0.0f;
    swap.prev_title_alpha = 0.4f;
    swap.prev_detail_alpha = 0.286f;
    swap.prev_title_shift = 4.0f;
    swap.prev_detail_shift = 3.0f;
    const SignalFrame at_swap = SampleSignalActive(swap);
    CheckNear(at_swap.prev_title_alpha, 0.4f, 0.0001f, "换字瞬间旧主文 alpha 连续");
    CheckNear(at_swap.prev_detail_alpha, 0.286f, 0.0001f, "换字瞬间旧辅文 alpha 连续");
    CheckNear(at_swap.prev_title_shift, 4.0f, 0.0001f, "换字瞬间旧主文位移无瞬跳");
    CheckNear(at_swap.prev_detail_shift, 3.0f, 0.0001f, "换字瞬间旧辅文位移无瞬跳");
    CheckNear(at_swap.title_alpha, 0.0f, 0.0001f, "换字瞬间新主文不可见");
    CheckNear(at_swap.detail_alpha, 0.0f, 0.0001f, "换字瞬间新辅文不可见");

    swap.prev_title_alpha = 0.057f;
    swap.prev_title_shift = 2.0f;
    swap.prev_detail_shift = 1.0f;
    const SignalFrame low_swap = SampleSignalActive(swap);
    CheckNear(low_swap.prev_title_alpha, 0.057f, 0.0001f, "低 alpha 换字起点连续");
    CheckNear(low_swap.prev_title_shift, 2.0f, 0.0001f, "低位移换字起点连续");
    CheckNear(low_swap.prev_detail_shift, 1.0f, 0.0001f, "辅文位移起点连续");

    swap.text_elapsed = 0.08f;
    const SignalFrame at_swap_out = SampleSignalActive(swap);
    CheckNear(at_swap_out.prev_title_alpha, 0.0f, 0.0001f, "换字 0.08s 旧主文退净");
    CheckNear(at_swap_out.prev_detail_alpha, 0.0f, 0.0001f, "换字 0.08s 旧辅文退净");
    CheckNear(at_swap_out.title_alpha, 0.0f, 0.0001f, "换字 0.08s 新主文尚未起步");
    CheckNear(at_swap_out.prev_title_shift, -3.0f, 0.0001f, "旧主文位移平滑过渡到 -3dip");
    CheckNear(at_swap_out.prev_detail_shift, -3.0f, 0.0001f, "旧辅文位移平滑过渡到 -3dip");
    swap.text_elapsed = 0.22f;
    const SignalFrame swapped = SampleSignalActive(swap);
    CheckNear(swapped.title_alpha, 1.0f, 0.0001f, "换字后新主文恢复完全可见");

    const SignalFrame stable_exit{};
    for (const float exit_time : {0.02f, 0.10f, 0.20f}) {
        const SignalFrame exit_frame = SampleSignalExit(exit_time, stable_exit, true);
        if (exit_time == 0.02f) {
            Check(exit_frame.title_alpha > 0.01f && exit_frame.detail_alpha > 0.01f,
                  "退场 0.02s 文案仍非零");
        }
        if (exit_time == 0.20f) {
            Check(exit_frame.resident_alpha > 0.01f, "退场 0.20s 常驻内容已回归");
        }
        SignalActiveInput resume;
        resume.enter_elapsed = 0.0f;
        resume.resident_from_alpha = exit_frame.resident_alpha;
        resume.text_elapsed = 0.0f;
        resume.prev_title_alpha = exit_frame.title_alpha;
        resume.prev_detail_alpha = exit_frame.detail_alpha;
        resume.prev_title_shift = exit_frame.title_shift;
        resume.prev_detail_shift = exit_frame.detail_shift;
        resume.kind = CaptureKind::Screenshot;
        const SignalFrame at_resume = SampleSignalActive(resume);
        CheckNear(at_resume.resident_alpha, exit_frame.resident_alpha, 1e-5f,
                  "退场再入常驻透明度连续");
        CheckNear(at_resume.prev_title_alpha, exit_frame.title_alpha, 1e-5f,
                  "退场再入旧主文 alpha 连续");
        CheckNear(at_resume.prev_detail_alpha, exit_frame.detail_alpha, 1e-5f,
                  "退场再入旧辅文 alpha 连续");
        CheckNear(at_resume.prev_title_shift, exit_frame.title_shift, 1e-5f,
                  "退场再入旧主文位移连续");
        CheckNear(at_resume.prev_detail_shift, exit_frame.detail_shift, 1e-5f,
                  "退场再入旧辅文位移连续");
        resume.text_elapsed = 0.08f;
        const SignalFrame out = SampleSignalActive(resume);
        CheckNear(out.prev_title_alpha, 0.0f, 1e-5f, "退场再入 0.08s 旧主文退净");
        CheckNear(out.prev_detail_alpha, 0.0f, 1e-5f, "退场再入 0.08s 旧辅文退净");
        CheckNear(out.prev_title_shift, -3.0f, 1e-5f, "退场再入旧主文位移到 -3dip");
        resume.enter_elapsed = 0.44f;
        resume.text_elapsed = 0.44f;
        const SignalFrame end = SampleSignalActive(resume);
        Check(SignalActiveSettled(resume.enter_elapsed, resume.text_elapsed,
                                  CaptureKind::Screenshot),
              "退场再入 0.44s 收敛");
        CheckNear(end.title_alpha, 1.0f, 0.0001f, "退场再入主文完全可见");
        CheckNear(end.detail_alpha, 1.0f, 0.0001f, "退场再入辅文完全可见");
    }
}

void TestExitSampling() {
    using namespace gw;
    SignalFrame start;
    start.resident_alpha = 0.4f;
    start.title_alpha = 0.5f;
    start.detail_alpha = 0.3f;
    start.title_shift = 0.0f;
    start.detail_shift = 0.0f;
    const SignalFrame at_zero = SampleSignalExit(0.0f, start, true);
    CheckNear(at_zero.resident_alpha, 0.4f, 1e-5f, "退场起点精确等于传入常驻透明度");
    CheckNear(at_zero.title_alpha, 0.5f, 1e-5f, "退场起点精确等于传入主文透明度");
    CheckNear(at_zero.detail_alpha, 0.3f, 1e-5f, "退场起点精确等于传入辅文透明度");

    const SignalFrame at_title_zero = SampleSignalExit(0.101f, SignalFrame{}, true);
    CheckNear(at_title_zero.title_alpha, 0.0f, 1e-3f, "退场 0.101s 主文已归零");
    const SignalFrame at_title_tail = SampleSignalExit(0.100f, SignalFrame{}, true);
    Check(at_title_tail.title_alpha > 0.0f, "退场 0.100s 主文尚未归零");
    const SignalFrame at_resident_start = SampleSignalExit(0.108f, SignalFrame{}, true);
    CheckNear(at_resident_start.resident_alpha, 0.0f, 1e-5f, "退场 0.108s 常驻尚未回归");
    const SignalFrame at_resident_mid = SampleSignalExit(0.12f, SignalFrame{}, true);
    Check(at_resident_mid.resident_alpha > 0.0f, "退场 0.12s 常驻开始回归");
    const SignalFrame at_end = SampleSignalExit(0.24f, SignalFrame{}, true);
    CheckNear(at_end.title_alpha, 0.0f, 1e-5f, "退场末帧主文归零");
    CheckNear(at_end.detail_alpha, 0.0f, 1e-5f, "退场末帧辅文归零");
    CheckNear(at_end.resident_alpha, 1.0f, 1e-5f, "退场末帧常驻完全回归");
    CheckNear(at_end.prev_title_alpha, 0.0f, 1e-5f, "退场末帧旧主文归零");
    CheckNear(at_end.title_shift, 0.0f, 1e-5f, "退场末帧位移归零");

    const SignalFrame reduced_active = SampleSignalActive(
        SignalActiveInput{0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, CaptureKind::Text, false});
    CheckNear(reduced_active.resident_alpha, 0.0f, 1e-5f, "减少动效入场常驻直接退净");
    CheckNear(reduced_active.title_alpha, 1.0f, 1e-5f, "减少动效主文瞬时可见");
    const SignalFrame reduced_exit = SampleSignalExit(0.0f, start, false);
    CheckNear(reduced_exit.resident_alpha, 1.0f, 1e-5f, "减少动效常驻瞬时回归");
    CheckNear(reduced_exit.title_alpha, 0.0f, 1e-5f, "减少动效文案瞬时隐去");
}

void TestPressEffectReplay() {
    using namespace gw;
    const SignalGestureSpec copy_spec = SignalGestureFor(CaptureKind::Text);
    CheckNear(copy_spec.title_start, 0.08f, 0.0001f, "复制主文揭示起点保持 0.08s");
    CheckNear(copy_spec.title_end, 0.22f, 0.0001f, "复制主文揭示终点保持 0.22s");
    CheckNear(copy_spec.settle(), 0.34f, 0.0001f, "复制入场落定 0.34s");
    const SignalGestureSpec shot_spec = SignalGestureFor(CaptureKind::Screenshot);
    CheckNear(shot_spec.detail_start, 0.30f, 0.0001f, "截图辅文揭示起点 0.30s");
    CheckNear(shot_spec.detail_end, 0.44f, 0.0001f, "截图辅文揭示终点 0.44s");
    CheckNear(shot_spec.settle(), 0.44f, 0.0001f, "截图入场落定 0.44s");

    // 自动按压必须与胶囊真实按下（点击脉冲 + 保持按压 + 释放）逐帧一致
    LogoMotion replay;
    LogoMotion manual;
    replay.Press(0.0);
    manual.Pulse(0.0, kLogoClickPulse);
    float peak = 0.0f;
    float minimum = 10.0f;
    for (int frame = 0; frame <= 180; ++frame) {
        const double t = static_cast<double>(frame) / 60.0;
        const bool held = t < static_cast<double>(kLogoPressHoldSeconds);
        const bool replay_busy = replay.Step(t, false, false, false);
        manual.Step(t, false, held, false);
        CheckNear(replay.energy(), manual.energy(), 1e-4f, "自动按压与手动按压逐帧一致");
        if (held) {
            Check(replay_busy, "按压保持阶段帧循环持续运行");
        }
        peak = std::max(peak, replay.energy());
        minimum = std::min(minimum, replay.energy());
    }
    Check(peak > 0.37f, "按压复现产生可见展翅");
    Check(minimum < -0.2f, "按压复现包含收翅下沉");
    Check(!replay.Step(3.0, false, false, false), "按压复现结束后自动停帧");
    CheckNear(replay.energy(), 0.0f, 0.01f, "按压复现结束回到静止");

    // 悬停/媒体立场上叠加按压保持连续且不超过钳制上限
    LogoMotion hover;
    for (int frame = 0; frame < 120; ++frame) {
        hover.Step(static_cast<double>(frame) / 60.0, true, false, false);
    }
    const float hover_before = hover.energy();
    hover.Press(2.0);
    float previous = hover_before;
    float max_step = 0.0f;
    for (int frame = 0; frame <= 120; ++frame) {
        const double t = 2.0 + static_cast<double>(frame) / 60.0;
        hover.Step(t, true, false, false);
        max_step = std::max(max_step, std::abs(hover.energy() - previous));
        previous = hover.energy();
        Check(hover.energy() <= 1.55f + 1e-4f, "悬停立场叠加按压不超过能量上限");
    }
    Check(max_step < 0.5f, "悬停立场叠加按压相邻帧连续");

    LogoMotion media;
    for (int frame = 0; frame < 120; ++frame) {
        media.Step(static_cast<double>(frame) / 60.0, false, false, true);
    }
    media.Press(2.0);
    previous = media.energy();
    max_step = 0.0f;
    for (int frame = 0; frame <= 120; ++frame) {
        const double t = 2.0 + static_cast<double>(frame) / 60.0;
        media.Step(t, false, false, true);
        max_step = std::max(max_step, std::abs(media.energy() - previous));
        previous = media.energy();
        Check(media.energy() <= 1.55f + 1e-4f, "媒体立场叠加按压不超过能量上限");
    }
    Check(max_step < 0.5f, "媒体立场叠加按压相邻帧连续");

    // 重置会取消尚未完成的按压复现
    LogoMotion cleared;
    cleared.Press(0.0);
    cleared.Step(0.05, false, false, false);
    cleared.Reset();
    Check(!cleared.Step(0.10, false, false, false), "Reset 清除未完成的按压复现");
    CheckNear(cleared.energy(), 0.0f, 0.0001f, "Reset 后能量归零");

    LogoMotion pulse_regression;
    pulse_regression.Pulse(0.0, kLogoClickPulse);
    float pulse_peak_value = 0.0f;
    for (int frame = 0; frame < 90; ++frame) {
        pulse_regression.Step(static_cast<double>(frame) / 60.0, false, false, false);
        pulse_peak_value = std::max(pulse_peak_value, pulse_regression.energy());
    }
    Check(pulse_peak_value > 0.2f, "既有点击脉冲回归");
}

gw::SignalArrivalInput BenignArrival() {
    gw::SignalArrivalInput input;
    input.visible = true;
    input.presence = gw::SignalPresence::Shown;
    input.state = gw::IslandState::Compact;
    input.phase = gw::SignalPhase::Idle;
    return input;
}

void TestArrivalDecision() {
    using namespace gw;
    SignalArrival arrival = DecideSignalArrival(BenignArrival());
    Check(arrival.action == SignalAction::Start, "稳定可见胶囊直接 Start");

    SignalArrivalInput input = BenignArrival();
    input.visible = false;
    input.state = IslandState::Expanded;
    input.drop_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::Drop, "不可见优先于一切");
    input = BenignArrival();
    input.quitting = true;
    Check(DecideSignalArrival(input).action == SignalAction::Drop, "退出流程丢弃提示");
    input = BenignArrival();
    input.immersive_suppressed = true;
    Check(DecideSignalArrival(input).action == SignalAction::Drop, "沉浸抑制丢弃提示");
    input = BenignArrival();
    input.presence = SignalPresence::Hidden;
    Check(DecideSignalArrival(input).action == SignalAction::Drop, "隐藏呈现丢弃提示");
    input = BenignArrival();
    input.presence = SignalPresence::Leaving;
    Check(DecideSignalArrival(input).action == SignalAction::Drop, "退场呈现丢弃提示");

    input = BenignArrival();
    input.state = IslandState::Expanded;
    input.drag_out_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::Defer, "拖出优先于展开");
    input = BenignArrival();
    input.state = IslandState::Expanded;
    input.drop_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::DropInDrop, "展开拖入中仅手势");
    input = BenignArrival();
    input.state = IslandState::Expanded;
    input.failure_toast_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::HeaderGestureOnly,
          "失败提示期间仅手势");
    input = BenignArrival();
    input.state = IslandState::Expanded;
    Check(DecideSignalArrival(input).action == SignalAction::HeaderToast, "展开态显示页头提示");

    // 失败提示优先：胶囊态成功提示延后排队，提示退场中也不反向接续覆盖失败文案
    input = BenignArrival();
    input.failure_toast_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::Defer,
          "胶囊态失败提示期间成功提示延后");
    input = BenignArrival();
    input.failure_toast_active = true;
    input.phase = SignalPhase::Exiting;
    Check(DecideSignalArrival(input).action == SignalAction::Defer,
          "失败提示优先于提示退场反向接续");

    input = BenignArrival();
    input.phase = SignalPhase::Exiting;
    input.morphing = true;
    input.entrance_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::ResumeFromExit,
          "提示退场中直接反向接续");
    input = BenignArrival();
    input.state = IslandState::Peek;
    Check(DecideSignalArrival(input).action == SignalAction::Defer, "速览中延后呈现");
    input = BenignArrival();
    input.morphing = true;
    Check(DecideSignalArrival(input).action == SignalAction::Defer, "形变中延后呈现");
    input = BenignArrival();
    input.entrance_active = true;
    Check(DecideSignalArrival(input).action == SignalAction::Defer, "入场中延后呈现");
    input = BenignArrival();
    input.presence = SignalPresence::Appearing;
    Check(DecideSignalArrival(input).action == SignalAction::Defer, "呈现入场中延后呈现");

    for (const SignalPhase phase :
         {SignalPhase::Waking, SignalPhase::Entering, SignalPhase::Holding}) {
        input = BenignArrival();
        input.phase = phase;
        input.same_text = true;
        input.seconds_since_gesture = 0.299f;
        arrival = DecideSignalArrival(input);
        Check(arrival.action == SignalAction::MergeExtend && !arrival.light_pulse,
              "同文案间隔不足 0.30s 仅延长");
        input.seconds_since_gesture = 0.300f;
        arrival = DecideSignalArrival(input);
        Check(arrival.action == SignalAction::MergeExtend && arrival.light_pulse,
              "同文案间隔 0.300s 触发复拍");
        input.seconds_since_gesture = 0.500f;
        Check(DecideSignalArrival(input).light_pulse, "同文案间隔充足触发复拍");
        input.same_text = false;
        arrival = DecideSignalArrival(input);
        Check(arrival.action == SignalAction::MergeSwap && !arrival.light_pulse,
              "异文案进行中换字重演");
    }

    input = BenignArrival();
    input.hidden_dock = true;
    Check(DecideSignalArrival(input).action == SignalAction::Wake, "自动隐藏态收到信号唤醒");
    input.hidden_dock = false;
    Check(DecideSignalArrival(input).action == SignalAction::Start, "完整可见态正常开始");
}

void TestPendingSlotAndRetract() {
    using namespace gw;
    Check(PendingSignalFresh(2.199, 1.0, 1.2f), "待呈现 1.199s 仍新鲜");
    Check(PendingSignalFresh(2.200, 1.0, 1.2f), "待呈现 1.200s 边界仍新鲜");
    Check(!PendingSignalFresh(2.201, 1.0, 1.2f), "待呈现 1.201s 过期");
    SignalPendingSlot slot;
    CaptureNotice notice;
    notice.kind = CaptureKind::Text;
    notice.captured_ms = 42;
    slot.Offer(notice, 5.0);
    Check(slot.has, "待呈现槽记录存在");
    CaptureNotice taken;
    slot.Offer(notice, 5.0);
    Check(slot.Take(6.0, 1.2f, &taken), "待呈现新槽可被取走");
    Check(taken.captured_ms == 42 && !slot.has, "待呈现取走即清空");
    Check(!slot.Take(6.0, 1.2f, &taken), "待呈现二次取走失败");
    slot.Offer(notice, 5.0);
    Check(!slot.Take(6.21, 1.2f, &taken), "待呈现过期拒绝");
    Check(!slot.has, "待呈现过期也清空");
    slot.Offer(notice, 5.0);
    slot.Clear();
    Check(!slot.has, "待呈现 Clear 清空");

    int accepted = 0;
    int total = 0;
    for (int mask = 0; mask < 32; ++mask) {
        const bool woke = (mask & 1) != 0;
        const bool interacted = (mask & 2) != 0;
        const bool inside = (mask & 4) != 0;
        const bool compact = (mask & 8) != 0;
        const bool media_resident = (mask & 16) != 0;
        ++total;
        const bool expected =
            woke && !interacted && !inside && compact && !media_resident;
        Check(ShouldQuickRetract(woke, interacted, inside, compact, media_resident) == expected,
              "回隐裁决穷举与真值一致");
        if (expected) {
            ++accepted;
        }
    }
    Check(total == 32 && accepted == 1, "回隐裁决仅唤醒无交互且非播放时成立");
}

void TestPeekAndHandoffPureFunctions() {
    using namespace gw;
    CheckNear(PeekFormProgress(156.0f, 156.0f, 332.0f), 0.0f, 0.0001f,
              "基宽等于当前宽度时进度为零");
    CheckNear(PeekFormProgress(332.0f, 156.0f, 332.0f), 1.0f, 0.0001f, "峰宽时进度为一");
    CheckNear(PeekFormProgress(244.0f, 156.0f, 332.0f), 0.5f, 0.001f, "速览形变进度中点");
    float previous = 0.0f;
    for (int i = 0; i <= 10; ++i) {
        const float width = 156.0f + static_cast<float>(i) * 17.6f;
        const float progress = PeekFormProgress(width, 156.0f, 332.0f);
        Check(progress + 0.0001f >= previous, "速览形变进度单调");
        previous = progress;
    }
    const float boundary = PeekFormProgress(332.0f, 332.0f, 332.0f);
    Check(std::isfinite(boundary) && boundary >= 0.0f && boundary <= 1.0f, "基宽峰宽边界安全");

    CheckNear(SignalHandoffOverlayAlpha(0.0f), 1.0f, 0.0001f, "交接文字淡出起点为 1");
    CheckNear(SignalHandoffOverlayAlpha(0.06f), 0.5f, 0.0001f, "交接文字淡出中点");
    CheckNear(SignalHandoffOverlayAlpha(0.12f), 0.0f, 0.0001f, "交接文字 0.12s 退净");
    CheckNear(SignalHandoffOverlayAlpha(0.30f), 0.0f, 0.0001f, "交接文字退净后保持零");
    CheckNear(SignalHandoffResidentAlpha(0.0f, 0.0f), 0.0f, 0.0001f, "交接常驻从零开始");
    CheckNear(SignalHandoffResidentAlpha(0.12f, 0.0f), 0.0f, 0.0001f, "交接常驻 0.12s 仍为零");
    CheckNear(SignalHandoffResidentAlpha(0.28f, 0.0f), 1.0f, 0.0001f, "交接常驻 0.28s 完全可见");
    CheckNear(SignalHandoffResidentAlpha(0.0f, 0.4f), 0.4f, 0.0001f,
              "交接常驻从实际透明度起步");
    Check(SignalHandoffResidentAlpha(0.14f, 0.4f) >= 0.4f - 0.0001f,
          "交接常驻不闪没");
    CheckNear(SignalHandoffResidentAlpha(1.0f, 0.4f), 1.0f, 0.0001f, "交接常驻最终完全可见");
    float resident_prev = 0.0f;
    for (int i = 0; i <= 30; ++i) {
        const float elapsed = static_cast<float>(i) * 0.01f;
        const float value = SignalHandoffResidentAlpha(elapsed, 0.4f);
        Check(value + 0.0001f >= resident_prev, "交接常驻单调不减");
        resident_prev = value;
    }
    CheckNear(CompensateMarqueeStart(10.0, 2.5), 7.5f, 0.0001f, "轮播起点补偿按设计值");
}

void TestScreenshotDedupeAndFreshness() {
    using namespace gw;
    ScreenshotSignalHistory history;
    Check(ShouldAcceptScreenshotNotice(history, 0xAA, 1000, kScreenshotNoticeCoalesceMs),
          "首次截图提示接受");
    Check(!ShouldAcceptScreenshotNotice(history, 0xAA, 2500, kScreenshotNoticeCoalesceMs),
          "同哈希 1.5s 内抑制");
    Check(!ShouldAcceptScreenshotNotice(history, 0xAA, 7000, kScreenshotNoticeCoalesceMs),
          "同哈希 6s 迟到抑制");
    Check(!ShouldAcceptScreenshotNotice(history, 0xAA, 9000, kScreenshotNoticeCoalesceMs),
          "同哈希恰好 8s 仍抑制");
    Check(ShouldAcceptScreenshotNotice(history, 0xAA, 9001, kScreenshotNoticeCoalesceMs),
          "同哈希 8001ms 恢复接受");
    Check(ShouldAcceptScreenshotNotice(history, 0xBB, 1001, kScreenshotNoticeCoalesceMs),
          "异像素哈希接受");

    ScreenshotSignalHistory sequence;
    Check(ShouldAcceptScreenshotNotice(sequence, 0xAA, 0, kScreenshotNoticeCoalesceMs),
          "A(0) 接受");
    Check(ShouldAcceptScreenshotNotice(sequence, 0xBB, 2000, kScreenshotNoticeCoalesceMs),
          "B(2s) 接受");
    Check(!ShouldAcceptScreenshotNotice(sequence, 0xAA, 6000, kScreenshotNoticeCoalesceMs),
          "A(6s) 仍抑制");

    ScreenshotSignalHistory capacity;
    for (std::uint64_t i = 1; i <= 16; ++i) {
        Check(ShouldAcceptScreenshotNotice(capacity, i, 100000 + i * 20000,
                                           kScreenshotNoticeCoalesceMs),
              "容量内记录接受");
    }
    Check(capacity.records().size() == 16, "去重历史容量为 16");
    Check(ShouldAcceptScreenshotNotice(capacity, 17, 500000, kScreenshotNoticeCoalesceMs),
          "第 17 条记录接受");
    Check(capacity.records().size() == 16, "超容量后仍保持 16 条");
    Check(ShouldAcceptScreenshotNotice(capacity, 1, 100020, kScreenshotNoticeCoalesceMs),
          "最旧记录已被淘汰");

    const std::uint64_t event = 1000000;
    Check(IsFreshScreenshotWrite(event - 15000, event, kScreenshotFileFreshMs),
          "写入时间恰为事件前 15s 接受");
    Check(!IsFreshScreenshotWrite(event - 15001, event, kScreenshotFileFreshMs),
          "写入时间早于事件 15s 以上拒绝");
    Check(IsFreshScreenshotWrite(event + 2000, event, kScreenshotFileFreshMs),
          "写入时间允许超前 2s");
    Check(!IsFreshScreenshotWrite(event + 2001, event, kScreenshotFileFreshMs),
          "写入时间超前超过 2s 拒绝");
    Check(IsFreshScreenshotWrite(event, event, kScreenshotFileFreshMs), "写入时间等于事件接受");

    const std::vector<MonitorSize> sizes = {{1920, 1080}, {2560, 1440}, {3840, 1080}};
    Check(MonitorSizesMatch(sizes, 1920, 1080), "单屏尺寸匹配");
    Check(MonitorSizesMatch(sizes, 3840, 1080), "显示器并集尺寸匹配");
    Check(!MonitorSizesMatch(sizes, 800, 600), "不匹配尺寸拒绝");
    Check(!MonitorSizesMatch(sizes, 0, 1080), "零宽尺寸拒绝");
}

}  // namespace

SignalTestSummary RunSignalTests() {
    g_checks = 0;
    g_failures = 0;
    TestSignalFormatting();
    TestClipboardSlotAndPngHeader();
    TestSignalActiveSampling();
    TestSwapAndResumeContinuity();
    TestExitSampling();
    TestPressEffectReplay();
    TestArrivalDecision();
    TestPendingSlotAndRetract();
    TestPeekAndHandoffPureFunctions();
    TestScreenshotDedupeAndFreshness();
    return SignalTestSummary{g_checks, g_failures};
}
