#pragma once

#include "ui/core/motion/motion_roles.h"

#include <windows.h>

namespace gw::island_timers {

// 灵动岛定时器 ID：窗口过程只按这些 ID 分发，禁止在 .cpp 内定义周期魔数。
inline constexpr UINT kHoverEnter = 0x4951;
inline constexpr UINT kHoverLeave = 0x4952;
inline constexpr UINT kClickAway = 0x4953;
inline constexpr UINT kTimeline = 0x4954;
inline constexpr UINT kFeedback = 0x4955;
// 暂存页可见期间的周期状态探测：外部删除文件后列表会在 TTL 内自行刷新
inline constexpr UINT kFilePoll = 0x4956;
inline constexpr UINT kHoverAudit = 0x4957;
// 条带接管补拍短轮询：静态回落与重建成功都按该间隔补一拍绘制
inline constexpr UINT kStripPoll = 0x4958;

// 条带效果工厂编译期间的轮询间隔：就绪或失败后立即停表
inline constexpr unsigned kStripFactoryPollMs = 20;
// 条带短轮询间隔：静态回落与重建成功都按该间隔补一拍绘制
inline constexpr unsigned kStripRepaintPollMs = 20;
// 点击空白观察的按压轮询兜底间隔
inline constexpr unsigned kClickAwayPollFallbackMs = 60;

// 进入沉浸抑制的视觉收回压缩系数：保留收回观感同时尽快释放屏幕
inline constexpr float kImmersiveExitTimeScale = 0.45f;
// 壳体滑动时长统一登记在动效令牌表
inline constexpr float kIslandEnterShellSeconds = motion::duration::kIslandEnterShellSeconds;
inline constexpr float kIslandExitShellSeconds = motion::duration::kIslandExitShellSeconds;

}  // namespace gw::island_timers

namespace gw::island_timing {

// 语义时长一律引用动效令牌表：模块内不得再写时长字面量。
inline constexpr float kExpandSeconds = motion::duration::kExpandSeconds;
inline constexpr float kPeekSeconds = motion::duration::kPeekSeconds;
inline constexpr float kCompactSeconds = motion::duration::kCompactSeconds;
inline constexpr float kCollapseSeconds = motion::duration::kCollapseSeconds;
inline constexpr float kTabTransitionSeconds = motion::duration::kTabTransitionSeconds;
inline constexpr float kToastSeconds = motion::dwell::kToastSeconds;
inline constexpr float kToastInSeconds = motion::duration::kToastInSeconds;
inline constexpr float kToastOutSeconds = motion::duration::kToastOutSeconds;
inline constexpr int kPeekIntentMs = motion::interaction::kPeekIntentMs;
inline constexpr int kPeekLeaveMs = motion::interaction::kPeekLeaveMs;
inline constexpr int kHoverMaxDwellMs = motion::interaction::kHoverMaxDwellMs;
inline constexpr int kHoverAuditMs = motion::interaction::kHoverAuditMs;
// 自动隐藏：闲置后整体上移，只在屏幕顶端保留一条玻璃边缘条。
// 媒体播放期不自动收起（正在播放的信息本身就是常驻展示目的），
// 暂停后按同一阈值重新计时，因此不需要媒体专用的延长阈值。
inline constexpr int kAutoHideMs = motion::interaction::kAutoHideMs;

// 复制成功后的提示展示时长
inline constexpr float kCopiedFeedbackSeconds = motion::dwell::kCopiedFeedbackSeconds;

// 封面接管身份槽的过渡时长：徽记与封面在槽位内交叉淡化，不能跳变
inline constexpr float kArtworkSpanSeconds = motion::duration::kArtworkSpanSeconds;

// 媒体在场相位：出现从容、消失干脆；换曲交叉淡化复用消失级的短节奏
inline constexpr float kMediaPresenceInSeconds = motion::duration::kMediaPresenceInSeconds;
inline constexpr float kMediaPresenceOutSeconds = motion::duration::kMediaPresenceOutSeconds;
inline constexpr float kMediaSwapSeconds = motion::duration::kMediaSwapSeconds;

// 频谱指示的跳动能量交接：跳动与静止在同一条进度轴上收敛，
// 与换曲交叉淡化同节奏，避免两套节奏在同一枚指示里并存
inline constexpr float kPlayVisualSeconds = motion::duration::kPlayVisualSeconds;

}  // namespace gw::island_timing
