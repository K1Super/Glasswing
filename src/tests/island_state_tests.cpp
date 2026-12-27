// 灵动岛十域状态测试：复位变体与延迟命令队列的纯函数断言。
// 不创建窗口、不依赖消息循环；字段清单由状态对象自身维护。
#include "ui/island/island_state.h"
#include "ui/island/island_presentation.h"
#include "ui/island/island_signal.h"

#include <iostream>
#include <memory>

using namespace gw;

struct IslandStateTestSummary {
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

void TestDeferredQueueRules() {
    DeferredQueue queue;
    queue.Push({DeferredCommand::Kind::PlainHide, 0.5f});
    queue.Push({DeferredCommand::Kind::Restore, 1.0f});
    DeferredCommand command;
    Check(queue.Resolve(&command), "恢复命令可结算");
    Check(command.kind == DeferredCommand::Kind::Restore, "恢复取消此前的普通隐藏");
    Check(queue.empty(), "结算后队列清空");

    queue.Push({DeferredCommand::Kind::Restore, 1.0f});
    queue.Push({DeferredCommand::Kind::PlainHide, 0.2f});
    Check(queue.Resolve(&command), "隐藏命令可结算");
    Check(command.kind == DeferredCommand::Kind::PlainHide, "后到隐藏覆盖待定恢复");
    Check(command.time_scale == 0.2f, "隐藏保留最后压缩系数");

    queue.Push({DeferredCommand::Kind::PlainHide, 1.0f});
    queue.Push({DeferredCommand::Kind::HardHide, 1.0f});
    queue.Push({DeferredCommand::Kind::Restore, 1.0f});
    Check(queue.Resolve(&command), "硬隐藏后仍可结算");
    Check(command.kind == DeferredCommand::Kind::HardHide, "硬隐藏清空此前边沿并拒绝恢复");

    queue.Push({DeferredCommand::Kind::ImmersionHide, 1.0f});
    queue.Push({DeferredCommand::Kind::PlainHide, 1.0f});
    Check(queue.Resolve(&command), "多命令同时待定");
    Check(command.kind == DeferredCommand::Kind::PlainHide, "隐藏优先于抑制隐藏");

    queue.Push({DeferredCommand::Kind::ImmersionHide, 1.0f});
    queue.Push({DeferredCommand::Kind::Restore, 1.0f});
    Check(queue.Resolve(&command), "抑制与恢复同时待定");
    Check(command.kind == DeferredCommand::Kind::Restore, "恢复取消此前的抑制隐藏");

    Check(!queue.Resolve(&command), "空队列返回 false");
}

void TestPresentationReset() {
    PresentationState state;
    state.state_ = IslandState::Expanded;
    state.to_state_ = IslandState::Expanded;
    state.morphing_ = true;
    state.morph_t_ = 0.3f;
    state.dock_hidden_ = 0.8f;
    state.dock_hidden_target_ = 1.0f;
    state.visible_ = true;
    state.Reset(ResetKind::Compact);
    Check(state.state_ == IslandState::Compact, "紧凑复位回到 Compact");
    Check(!state.morphing_ && state.morph_t_ == 1.0f, "紧凑复位结束形变");
    Check(state.dock_hidden_ == 0.0f && state.dock_hidden_target_ == 0.0f, "紧凑复位回到完整位置");
    Check(state.visible_, "紧凑复位保持可见");
    Check(state.metrics_.width > 0.0f, "紧凑复位写入紧凑度量");

    PresentationState hidden;
    hidden.visible_ = true;
    hidden.exit_slide_pending_ = true;
    hidden.entrance_.Start(EntranceDirection::Enter, 0.0, true);
    hidden.Reset(ResetKind::Hidden);
    Check(!hidden.visible_, "硬隐藏复位清除可见标志");
    Check(!hidden.exit_slide_pending_, "硬隐藏复位清除退场滑动待定");
    Check(!hidden.entrance_.active(), "硬隐藏复位停止入场时间线");

    PresentationState modal;
    modal.visible_ = true;
    modal.Reset(ResetKind::Modal);
    Check(modal.visible_, "抑制复位不清除可见标志");
}

void TestGestureReset() {
    GestureState state;
    state.pressed_ = true;
    state.pressed_hit_ = IslandHit{};
    state.pressed_hit_.kind = IslandHit::Kind::Tab;
    state.pressed_file_ = L"staged.txt";
    state.dragging_scroll_ = true;
    state.seeking_ = true;
    state.hover_id_ = 3;
    state.hover_row_ = 2;
    state.cursor_inside_ = true;
    state.hover_intent_valid_ = true;
    state.top_hot_zone_ = true;
    state.Reset(ResetKind::Compact);
    Check(!state.pressed_, "复位清除按压");
    Check(state.pressed_hit_.kind == IslandHit::Kind::None, "复位清除按下命中");
    Check(state.pressed_file_.empty(), "复位清除按下路径快照");
    Check(!state.dragging_scroll_ && !state.seeking_, "复位清除拖动与 seek");
    Check(state.hover_id_ == -1 && state.hover_row_ == -1, "复位清除悬停目标");
    Check(!state.cursor_inside_ && !state.hover_intent_valid_, "复位清除光标与悬停意图");
    Check(!state.top_hot_zone_, "复位清除顶端热区");
}

void TestSignalAndFeedbackReset() {
    SignalState signal;
    signal.signal_phase_ = SignalPhase::Holding;
    signal.signal_text_.title = L"已复制";
    signal.signal_has_pending_ = true;
    signal.has_pending_state_after_handoff_ = true;
    signal.Reset(ResetKind::Compact);
    Check(signal.signal_phase_ == SignalPhase::Idle, "信号复位回到空闲");
    Check(signal.signal_text_.title.empty(), "信号复位清空文案");
    Check(!signal.signal_has_pending_, "信号复位清空待定标志");
    Check(!signal.has_pending_state_after_handoff_, "信号复位清空交接队列");

    FeedbackState feedback;
    feedback.copied_id_ = 7;
    feedback.copied_shot_id_ = 9;
    feedback.copied_until_ = 12.0;
    feedback.Reset(ResetKind::Compact);
    Check(feedback.copied_id_ == 0 && feedback.copied_shot_id_ == 0, "反馈复位清空复制目标");
    Check(feedback.copied_until_ == 0.0, "反馈复位清空复制截止");
}

void TestContentDropMediaReset() {
    ContentState content;
    content.scroll_[0] = 40.0f;
    content.scroll_target_[0] = 60.0f;
    content.scroll_velocity_ = 3.0f;
    content.tab_transition_active_ = true;
    content.tab_ = IslandTab::Files;
    content.Reset(ResetKind::Compact);
    Check(content.scroll_[0] == 0.0f && content.scroll_target_[0] == 0.0f, "内容复位清零滚动");
    Check(content.scroll_velocity_ == 0.0f && !content.tab_transition_active_, "内容复位停止滚动动画");
    Check(content.tab_ == IslandTab::Files, "内容复位保留当前页签");

    DropState drop;
    drop.drop_active_ = true;
    drop.drop_acceptable_ = true;
    drop.drop_paths_.push_back(L"a.txt");
    drop.drag_out_blocked_ = true;
    drop.drag_tab_switched_ = true;
    drop.Reset(ResetKind::Compact);
    Check(drop.drop_active_ && drop.drop_paths_.size() == 1, "紧凑复位保留进行中的外部拖入");
    Check(!drop.drag_out_blocked_ && !drop.drag_tab_switched_, "紧凑复位清除拖出否决与临时切页");
    drop.Reset(ResetKind::Modal);
    Check(!drop.drop_active_ && drop.drop_paths_.empty(), "抑制复位作废外部拖入");

    MediaState media;
    media.artwork_span_ = 0.0f;
    media.presence_ = 0.0f;
    media.pending_seek_seconds_ = 12.0;
    media.Reset(ResetKind::Compact, true, true);
    Check(media.artwork_span_ == 1.0f, "封面复位按快照吸附");
    Check(media.presence_ == 1.0f && media.presence_target_ == 1.0f,
          "媒体在场复位按快照吸附");
    Check(media.pending_seek_seconds_ < 0.0, "媒体复位清除 seek 提交窗口");
    media.presence_ = 0.4f;
    media.Reset(ResetKind::Compact, false, false);
    Check(media.presence_ == 0.0f && media.presence_target_ == 0.0f,
          "无媒体复位吸附到不在场");
    Check(media.outgoing_snapshot_.snapshot == nullptr &&
              media.swap_snapshot_.snapshot == nullptr && media.content_swap_ == 1.0f,
          "媒体复位清空退场与换曲快照");
    media.artwork_span_ = 0.4f;
    media.presence_ = 0.4f;
    media.Reset(ResetKind::Modal, true, true);
    Check(media.artwork_span_ == 0.4f, "抑制复位不改动封面接管进度");
    Check(media.presence_ == 0.4f, "抑制复位不改动在场相位");

    // 唤醒收敛：不按睡眠时长补间，幽灵播放与跨睡眠 seek 回执作废
    MediaState resumed;
    resumed.presence_ = 0.2f;
    resumed.presence_target_ = 1.0f;
    resumed.presence_handoff_ = true;
    resumed.content_swap_ = 0.3f;
    resumed.artwork_span_ = 0.2f;
    resumed.artwork_span_target_ = 1.0f;
    resumed.optimistic_active_ = true;
    resumed.optimistic_until_ = 999.0;
    resumed.pending_seek_seconds_ = 42.0;
    resumed.pending_seek_until_ = 999.0;
    resumed.outgoing_snapshot_.snapshot = std::make_shared<MediaSnapshot>();
    resumed.SettleAfterResume(7.0);
    Check(resumed.presence_ == 1.0f && !resumed.presence_handoff_,
          "唤醒后在场相位直接落到目标态");
    Check(resumed.content_swap_ == 1.0f && resumed.swap_snapshot_.snapshot == nullptr,
          "唤醒后换曲过渡直接结束");
    Check(resumed.artwork_span_ == 1.0f, "唤醒后封面接管进度落到目标态");
    Check(!resumed.optimistic_active_ && resumed.optimistic_until_ == 0.0,
          "唤醒后幽灵播放态清零");
    Check(resumed.pending_seek_seconds_ < 0.0 && resumed.pending_seek_until_ == 0.0,
          "唤醒后跨睡眠 seek 回执作废");
    Check(resumed.outgoing_snapshot_.snapshot == nullptr,
          "唤醒后释放退场保留快照");
    Check(resumed.presence_started_ == 7.0 && resumed.artwork_span_started_ == 7.0,
          "唤醒后过渡锚点重置为唤醒时刻");

    PresentationState presentation;
    presentation.exit_slide_pending_ = true;
    presentation.dock_hidden_ = 0.3f;
    presentation.dock_hidden_target_ = 1.0f;
    presentation.idle_from_ = 1.0;
    presentation.SettleAfterResume(9.0);
    Check(presentation.dock_hidden_ == 1.0f, "唤醒后收纳位移落到目标态");
    Check(!presentation.exit_slide_pending_, "唤醒后待定退场边沿作废");
    Check(presentation.idle_from_ == 9.0, "唤醒后闲置计时重新起算");
}

void TestSignalExitStartsFromCurrentFrame() {
    SignalActiveInput in;
    in.enter_elapsed = 10.0f;
    in.text_elapsed = 10.0f;
    in.kind = CaptureKind::Text;
    const SignalFrame active = SampleSignalActive(in);
    Check(active.title_alpha > 0.99f && active.detail_alpha > 0.99f, "稳定活动帧文案完全可见");
    const SignalFrame start = SignalExitStartFrame(active);
    Check(start.title_alpha > 0.99f && start.detail_alpha > 0.99f, "退场起点保留当前文案亮度");
    const SignalFrame first = SampleSignalExit(0.0f, start, true);
    Check(first.title_alpha > 0.99f && first.detail_alpha > 0.99f, "退场首帧不吞掉文案");
    const SignalFrame late = SampleSignalExit(kSignalExitSeconds, start, true);
    Check(late.title_alpha < 0.01f && late.detail_alpha < 0.01f, "退场结束文案淡出");
}

void TestHitUsesCurrentMetrics() {
    IslandMetrics metrics = MetricsFor(IslandState::Peek);
    metrics.width += 160.0f;
    const RectF play = HoverPlayButton(metrics);
    IslandHitInput input;
    input.state = IslandState::Peek;
    input.media_available = true;
    input.media_can_toggle = true;
    input.metrics = metrics;
    input.metrics_valid = true;
    input.x = (play.left + play.right) * 0.5f;
    input.y = (play.top + play.bottom) * 0.5f;
    Check(HitTestIsland(input).kind == IslandHit::Kind::PeekPlay,
          "形变期命中与绘制使用同一插值度量");
    input.metrics_valid = false;
    Check(HitTestIsland(input).kind != IslandHit::Kind::PeekPlay,
          "目标度量的播放键不在插值位置");
}

void TestVisibilitySingleSource() {
    Check(!ResolveIslandInteractive(false, true, true), "标志隐藏时不可交互");
    Check(!ResolveIslandInteractive(true, false, true), "未收敛时不可交互");
    Check(!ResolveIslandInteractive(true, true, false), "系统隐藏时不可交互");
    Check(ResolveIslandInteractive(true, true, true), "三源同时成立才可交互");
    for (int mask = 0; mask < 8; ++mask) {
        const bool visible = (mask & 1) != 0;
        const bool presented = (mask & 2) != 0;
        const bool os_visible = (mask & 4) != 0;
        const bool expected = visible && presented && os_visible;
        Check(ResolveIslandInteractive(visible, presented, os_visible) == expected,
              "可见性同源穷举一致");
    }
}

}  // namespace

IslandStateTestSummary RunIslandStateTests() {
    TestDeferredQueueRules();
    TestPresentationReset();
    TestGestureReset();
    TestSignalAndFeedbackReset();
    TestContentDropMediaReset();
    TestSignalExitStartsFromCurrentFrame();
    TestHitUsesCurrentMetrics();
    TestVisibilitySingleSource();
    IslandStateTestSummary summary;
    summary.checks = g_checks;
    summary.failures = g_failures;
    return summary;
}
