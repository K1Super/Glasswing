#pragma once

// 应用层定时器 ID 与预算常量：由 App 与各友元模块共用，值与原实现逐项一致。
#include <windows.h>

#include <cstdint>

namespace gw {

inline constexpr UINT kPollTimer = 1;
inline constexpr UINT kCatalogSettleTimer = 2;
inline constexpr UINT kEntranceDockTimer = 3;
inline constexpr UINT kIslandExitTimer = 4;
inline constexpr UINT kDisplayChangeTimer = 5;
inline constexpr UINT kDisplayChangeCoalesceMs = 100;
inline constexpr uint32_t kStartupImmersiveWaitMs = 150;
// 开机入场编排：灵动岛先出现，任务栏错峰跟进
inline constexpr UINT kEntranceDockDelayMs = 90;
// 退出编排：任务栏先收回，灵动岛错峰跟进
inline constexpr UINT kIslandExitDelayMs = 60;
// 退出与关机的有界等待预算：预算内泵消息推进动画，超出直接放行
// 退出退场为「任务栏 340ms + 灵动岛错峰 60ms 后 375ms」，预算取整加余量
inline constexpr uint32_t kExitWaitBudgetMs = 460;
inline constexpr uint32_t kShutdownWaitBudgetMs = 180;
inline constexpr uint32_t kBootSettleMs = 120;
inline constexpr uint32_t kBootSettleMaxMs = 1200;
// 事件后的复核延迟：窗口显示、标题与可见性通常在事件后数十毫秒内稳定
inline constexpr UINT kCatalogSettleDelayMs = 160;
// 事件驱动立即刷新的最短间隔：同批事件合并成一次全量枚举
inline constexpr uint64_t kCatalogRefreshMinGapMs = 80;
// 事件订阅可用时的兜底轮询周期（以秒级定时器计数换算）
inline constexpr int kCatalogFallbackTicks = 5;
inline constexpr UINT kTrayIconId = 1;
inline constexpr int kTrayCommandIsland = 1;
inline constexpr int kTrayCommandDock = 2;
inline constexpr int kTrayCommandAutostart = 3;
inline constexpr int kTrayCommandExit = 4;
inline constexpr int kTrayCommandThemeGlass = 5;
inline constexpr int kTrayCommandThemeFrost = 6;
inline constexpr int kTrayCommandThemeReflection = 7;
inline constexpr int kTrayCommandThemeAdaptive = 8;
inline constexpr int kTrayCommandThemePrism = 9;
// 环境光采样：事件统一置脏后合并一次请求，兜底周期按输入活跃度自适应
inline constexpr UINT kSceneTimer = 6;
inline constexpr UINT kSceneCoalesceMs = 100;
inline constexpr uint64_t kSceneActiveFallbackMs = 2000;
inline constexpr uint64_t kSceneIdleFallbackMs = 30000;
inline constexpr uint32_t kSceneIdleInputMs = 30000;
inline constexpr uint64_t kSceneReportIntervalMs = 60000;
inline constexpr uint32_t kSceneReportCommitThreshold = 4;
// 媒体会话事件合并：同一动作的多条事件折叠成一次强制刷新
inline constexpr UINT kMediaEventTimer = 7;
inline constexpr UINT kMediaEventCoalesceMs = 80;
inline constexpr uint64_t kIconRetryCooldownMs = 30000;

}  // namespace gw
