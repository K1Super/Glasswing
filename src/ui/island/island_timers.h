#pragma once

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
// 条带淡出遮罩效果工厂编译期间的短轮询：就绪或失败后立即停表
inline constexpr UINT kStripPoll = 0x4958;

// 条带效果工厂编译期间的轮询间隔
inline constexpr unsigned kStripFactoryPollMs = 20;
// 点击空白观察的按压轮询兜底间隔
inline constexpr unsigned kClickAwayPollFallbackMs = 60;

// 进入沉浸抑制的视觉收回压缩系数：保留收回观感同时尽快释放屏幕
inline constexpr float kImmersiveExitTimeScale = 0.45f;
// 顶部入场行程：壳体滑动时长；岛屿高度加顶距确保起点完全在屏幕外
inline constexpr float kIslandEnterShellSeconds = 0.45f;
inline constexpr float kIslandExitShellSeconds = 0.32f;

}  // namespace gw::island_timers

namespace gw::island_timing {

constexpr float kExpandSeconds = 0.34f;
constexpr float kPeekSeconds = 0.32f;
constexpr float kCompactSeconds = 0.26f;
constexpr float kCollapseSeconds = 0.30f;
constexpr float kTabTransitionSeconds = 0.14f;
constexpr float kToastSeconds = 1.8f;
constexpr float kToastInSeconds = 0.16f;
constexpr float kToastOutSeconds = 0.22f;
// 按下后移动超过该距离才进入滚动，避免点击时的手抖被识别成拖动

// 拖出的出界位移门槛：格子内任意点距面板边缘至少 18dip，
// 因此"离开面板"本身已满足该门槛，它只用于兜住几何变更后的假出界

// 滚动中转出：离开面板后还需继续外移的径向距离；
// 常规滚动在面板内完成，不会达到该门槛


constexpr int kPeekIntentMs = 160;
constexpr int kPeekLeaveMs = 160;
// 指针抖动容差：意图计时内小于该位移不重置，避免持续微动饿死悬停展开

// 最长悬停兜底：持续在岛内移动超过该时长仍进入速览，避免抖动无限推迟
constexpr int kHoverMaxDwellMs = 600;
// 悬停巡检周期：胶囊期防止漏发离开导致抑制残留，速览期负责自愈收起
constexpr int kHoverAuditMs = 120;

// 自动隐藏：闲置后整体上移，只在屏幕顶端保留一条玻璃边缘条。
// 媒体播放期不自动收起（正在播放的信息本身就是常驻展示目的），
// 暂停后按同一阈值重新计时，因此不需要媒体专用的延长阈值。
constexpr int kAutoHideMs = 5000;


// 复制成功后的提示展示时长
constexpr float kCopiedFeedbackSeconds = 1.2f;

// 封面槽出现或消失的过渡时长：标题让位/回收必须连续，不能跳字
constexpr float kArtworkSpanSeconds = 0.18f;

// 媒体在场相位：出现从容、消失干脆；换曲交叉淡化复用消失级的短节奏
constexpr float kMediaPresenceInSeconds = 0.22f;
constexpr float kMediaPresenceOutSeconds = 0.18f;
constexpr float kMediaSwapSeconds = 0.18f;

// 频谱指示的跳动能量交接：跳动与静止在同一条进度轴上收敛，
// 与换曲交叉淡化同节奏，避免两套节奏在同一枚指示里并存
constexpr float kPlayVisualSeconds = 0.18f;

// 长标题轮播：横向速度与两份内容间隔。
// 运动由合成器条带按速度与周期推进，体系内不存在重绘帧率与循环预算。

// 单份文字与下一份之间的间隔：周期 = 实测文字宽 + 间隔


}  // namespace gw::island_timing
