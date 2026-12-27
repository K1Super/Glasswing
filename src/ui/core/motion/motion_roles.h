#pragma once

// 动效角色与交互时间令牌：全部界面时长在此登记一次，模块头只保留语义别名。
// 新增动效必须复用既有角色或登记新的语义令牌，禁止在模块内写时长字面量。
namespace gw::motion {

// 动效角色梯度（设计规范 2.5）：新增动效只能复用这四个角色。
enum class MotionRole { Instant, Fast, Base, Slow };

// 角色允许区间（秒）：登记值必须落在声明的角色区间内，由单元测试穷举校验。
inline constexpr float kInstantMaxSeconds = 0.08f;
inline constexpr float kFastMinSeconds = 0.10f;
inline constexpr float kFastMaxSeconds = 0.18f;
inline constexpr float kBaseMinSeconds = 0.18f;
inline constexpr float kBaseMaxSeconds = 0.28f;
inline constexpr float kSlowMinSeconds = 0.26f;
inline constexpr float kSlowMaxSeconds = 0.46f;

// 纯函数：角色是否接受该时长；区间外返回 false 供门禁用例断言。
constexpr bool RoleAccepts(MotionRole role, float seconds) {
    switch (role) {
        case MotionRole::Instant:
            return seconds >= 0.0f && seconds <= kInstantMaxSeconds;
        case MotionRole::Fast:
            return seconds >= kFastMinSeconds && seconds <= kFastMaxSeconds;
        case MotionRole::Base:
            return seconds >= kBaseMinSeconds && seconds <= kBaseMaxSeconds;
        case MotionRole::Slow:
            return seconds >= kSlowMinSeconds && seconds <= kSlowMaxSeconds;
    }
    return false;
}

// 动效时长单一登记表：名称、角色、取值。
// 生成常量与注册表共用同一张表，禁止在别处复制取值。
#define GW_MOTION_DURATIONS(VISIT)                                          \
    VISIT(kTabTransitionSeconds, MotionRole::Fast, 0.14f) /* 页签切换 */    \
    VISIT(kToastInSeconds, MotionRole::Fast, 0.16f) /* 提示淡入 */          \
    VISIT(kToastOutSeconds, MotionRole::Base, 0.22f) /* 提示淡出 */         \
    VISIT(kExpandSeconds, MotionRole::Slow, 0.34f) /* 展开形变 */           \
    VISIT(kPeekSeconds, MotionRole::Slow, 0.32f) /* 速览形变 */             \
    VISIT(kCompactSeconds, MotionRole::Slow, 0.26f) /* 收合形变 */          \
    VISIT(kCollapseSeconds, MotionRole::Slow, 0.30f) /* 收起形变 */         \
    VISIT(kArtworkSpanSeconds, MotionRole::Base, 0.18f) /* 封面接管槽位 */  \
    VISIT(kMediaPresenceInSeconds, MotionRole::Base, 0.22f) /* 媒体出现 */  \
    VISIT(kMediaPresenceOutSeconds, MotionRole::Base, 0.18f) /* 媒体消失 */ \
    VISIT(kMediaSwapSeconds, MotionRole::Base, 0.18f) /* 换曲交叉 */        \
    VISIT(kPlayVisualSeconds, MotionRole::Base, 0.18f) /* 播放指示交接 */   \
    VISIT(kIslandEnterShellSeconds, MotionRole::Slow, 0.45f) /* 岛滑入 */   \
    VISIT(kIslandExitShellSeconds, MotionRole::Slow, 0.32f) /* 岛滑出 */    \
    VISIT(kDockGrowSeconds, MotionRole::Base, 0.18f) /* 任务栏宽度 */       \
    VISIT(kDockEnterShellSeconds, MotionRole::Slow, 0.40f) /* 任务栏滑入 */ \
    VISIT(kDockExitShellSeconds, MotionRole::Slow, 0.28f) /* 任务栏滑出 */  \
    VISIT(kSignalWakeDockSeconds, MotionRole::Slow, 0.30f) /* 提示唤醒 */   \
    VISIT(kSignalEnterSeconds, MotionRole::Slow, 0.34f) /* 提示入场 */      \
    VISIT(kSignalExitSeconds, MotionRole::Base, 0.24f) /* 提示退场 */       \
    VISIT(kSignalResidentOutSeconds, MotionRole::Instant, 0.08f) /* 常驻让位 */ \
    VISIT(kSignalSwapOutSeconds, MotionRole::Instant, 0.08f) /* 提示换手 */ \
    VISIT(kSignalHandoffOutSeconds, MotionRole::Fast, 0.12f) /* 交接淡出 */ \
    VISIT(kSignalHandoffResidentDelay, MotionRole::Fast, 0.12f) /* 交接延迟 */ \
    VISIT(kSignalHandoffResidentDuration, MotionRole::Fast, 0.16f) /* 交接常驻 */

namespace duration {

#define GW_DECLARE_MOTION_DURATION(name, role, value) inline constexpr float name = value;
GW_MOTION_DURATIONS(GW_DECLARE_MOTION_DURATION)
#undef GW_DECLARE_MOTION_DURATION

struct DurationToken {
    const char* name;
    MotionRole role;
    float seconds;
};

inline constexpr DurationToken kDurations[] = {
#define GW_REGISTER_MOTION_DURATION(name, role, value) {#name, role, value},
    GW_MOTION_DURATIONS(GW_REGISTER_MOTION_DURATION)
#undef GW_REGISTER_MOTION_DURATION
};

}  // namespace duration

// 停留与交互时间：不属于动效角色梯度，但同样只能在此登记一次。
#define GW_MOTION_DWELL_TIMES(VISIT)                          \
    VISIT(kToastSeconds, 1.80f) /* 提示停留 */                \
    VISIT(kCopiedFeedbackSeconds, 1.20f) /* 复制反馈停留 */   \
    VISIT(kSignalHoldSeconds, 1.50f) /* 提示保持 */           \
    VISIT(kSignalRepeatGapSeconds, 0.30f) /* 提示重复间隔 */  \
    VISIT(kSignalPendingMaxSeconds, 1.20f) /* 待定提示上限 */ \
    VISIT(kPreviewDismissGraceSeconds, 0.90f) /* 预览关闭宽限 */

namespace dwell {

#define GW_DECLARE_MOTION_DWELL(name, value) inline constexpr float name = value;
GW_MOTION_DWELL_TIMES(GW_DECLARE_MOTION_DWELL)
#undef GW_DECLARE_MOTION_DWELL

struct DwellToken {
    const char* name;
    float seconds;
};

inline constexpr DwellToken kDwellTimes[] = {
#define GW_REGISTER_MOTION_DWELL(name, value) {#name, value},
    GW_MOTION_DWELL_TIMES(GW_REGISTER_MOTION_DWELL)
#undef GW_REGISTER_MOTION_DWELL
};

}  // namespace dwell

// 悬停与自动隐藏的意图计时（毫秒）：语义常量集中在同一处，模块只做别名。
#define GW_MOTION_INTERACTION_TIMES(VISIT)                       \
    VISIT(kPeekIntentMs, 160) /* 悬停进入意图 */                 \
    VISIT(kPeekLeaveMs, 160) /* 悬停离开宽限 */                  \
    VISIT(kHoverMaxDwellMs, 600) /* 悬停最长兜底 */              \
    VISIT(kHoverAuditMs, 120) /* 悬停巡检周期 */                 \
    VISIT(kAutoHideMs, 5000) /* 闲置自动隐藏 */

namespace interaction {

#define GW_DECLARE_MOTION_INTERACTION(name, value) inline constexpr int name = value;
GW_MOTION_INTERACTION_TIMES(GW_DECLARE_MOTION_INTERACTION)
#undef GW_DECLARE_MOTION_INTERACTION

struct InteractionToken {
    const char* name;
    int milliseconds;
};

inline constexpr InteractionToken kInteractionTimes[] = {
#define GW_REGISTER_MOTION_INTERACTION(name, value) {#name, value},
    GW_MOTION_INTERACTION_TIMES(GW_REGISTER_MOTION_INTERACTION)
#undef GW_REGISTER_MOTION_INTERACTION
};

}  // namespace interaction

// 生成宏只服务本头的常量与注册表：用完即清理，避免泄漏给所有包含者
#undef GW_MOTION_DURATIONS
#undef GW_MOTION_DWELL_TIMES
#undef GW_MOTION_INTERACTION_TIMES

}  // namespace gw::motion
