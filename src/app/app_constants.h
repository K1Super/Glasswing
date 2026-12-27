#pragma once

// 应用层定时器 ID 与预算常量：由 App 与各友元模块共用，值与原实现逐项一致。
#include <windows.h>

#include <cstddef>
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
// 全局唤出热键：Ctrl+Alt+Space，注册失败必须在启动时给出可见提示
inline constexpr int kIslandHotkeyId = 1;
inline constexpr int kTrayCommandIsland = 1;
inline constexpr int kTrayCommandDock = 2;
inline constexpr int kTrayCommandAutostart = 3;
inline constexpr int kTrayCommandExit = 4;
inline constexpr int kTrayCommandThemeGlass = 5;
inline constexpr int kTrayCommandThemeFrost = 6;
inline constexpr int kTrayCommandThemePrism = 7;
inline constexpr int kTrayCommandThemeReflection = 8;
// 语言源命令：跟随系统 / 中文 / English
inline constexpr int kTrayCommandLanguageSystem = 9;
inline constexpr int kTrayCommandLanguageChinese = 10;
inline constexpr int kTrayCommandLanguageEnglish = 11;
// 媒体会话事件合并：同一动作的多条事件折叠成一次刷新
inline constexpr UINT kMediaEventTimer = 7;
inline constexpr UINT kMediaEventCoalesceMs = 80;
// 媒体服务自愈：仅在订阅或封面未就绪时布防一次延迟重查，夹取到定时器可承受的上下界
inline constexpr UINT kMediaRecoverTimer = 8;
inline constexpr UINT kMediaRecoverMinMs = 1000;
inline constexpr UINT kMediaRecoverMaxMs = 60000;
// 图标提取失败重试：首次失败 2 秒后重试，逐次翻倍并封顶 60 秒。
// 只有真实提取失败进入退避；队列背压只安排下一轮立即重试，不抬高退避。
inline constexpr uint64_t kIconRetryInitialMs = 2000;
inline constexpr uint64_t kIconRetryMaxMs = 60000;
// 文件图标需求：暂存条目移走后不再收到请求，超期记录淘汰，集合规模与暂存条目数同级
inline constexpr uint64_t kFileIconNeedTtlMs = 120000;
inline constexpr std::size_t kFileIconNeedCapacity = 64;

}  // namespace gw
