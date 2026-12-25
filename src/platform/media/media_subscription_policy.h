#pragma once

// 媒体会话订阅治理：重试时机、事件种类与自愈延迟的纯函数，不依赖 WinRT 与会话状态。
// 订阅失败后按冷却重试，服务恢复后能自动回到事件驱动，同时避免故障期反复注册处理器。
#include <algorithm>
#include <cstdint>

namespace gw {

// 冷却到期才允许再次尝试订阅；retry_at 为 0 表示没有待冷却的失败。
inline bool SubscriptionRetryDue(std::uint64_t now_ms, std::uint64_t retry_at_ms) {
    return now_ms >= retry_at_ms;
}

// 媒体事件种类：完整事件要重读元数据与封面，传输态事件只回读播放态与时间轴。
// 时间轴只在换位/拖动时变化，用它替代周期刷新来对齐外部 seek。
enum class MediaEventKind { Full, Transport };

// 事件种类的 wparam 编码：只有传输态占用非零值，与消息头约定的取值一致。
inline constexpr std::uintptr_t kMediaEventWparamTransport = 1;

// 事件种类只由 wparam 承载：约定的传输态取值走轻量采集，其余一律按完整事件处理，
// 未知取值退化为完整采集，宁可多读一次也不丢状态。
inline MediaEventKind MediaEventKindFromWparam(std::uintptr_t wparam) {
    return wparam == kMediaEventWparamTransport ? MediaEventKind::Transport
                                                : MediaEventKind::Full;
}

// 同一合并窗口内的两类事件合并：只要有一条完整事件就按完整采集处理，
// 避免标题与封面落后于已经到达的传输态变化。
inline MediaEventKind MergeMediaEventKind(MediaEventKind pending, MediaEventKind next) {
    return pending == MediaEventKind::Full || next == MediaEventKind::Full
               ? MediaEventKind::Full
               : MediaEventKind::Transport;
}

// 传输态刷新是否必须升级为完整采集：待执行的完整刷新意图优先于轻量路径，
// 没有在场快照时传输态也无法独立成立。刷新槽只保留最新一次提交，
// 靠这个意图位保证被覆盖的完整刷新不会静默丢失。
inline bool TransportRefreshNeedsFull(bool full_refresh_pending, bool has_snapshot) {
    return full_refresh_pending || !has_snapshot;
}

// 自愈延迟夹取：工作线程只给建议值，界面定时器必须收在可承受的上下界内。
inline std::uint64_t ClampRecoverDelayMs(std::uint64_t delay_ms,
                                         std::uint64_t min_ms,
                                         std::uint64_t max_ms) {
    if (max_ms < min_ms) {
        return min_ms;
    }
    return std::clamp(delay_ms, min_ms, max_ms);
}

}  // namespace gw
