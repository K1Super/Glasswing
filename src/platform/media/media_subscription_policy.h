#pragma once

// 媒体会话订阅治理：重试时机判定的纯函数，不依赖 WinRT 与会话状态。
// 订阅失败后按冷却重试，服务恢复后能自动回到事件驱动，同时避免故障期反复注册处理器。
#include <cstdint>

namespace gw {

// 冷却到期才允许再次尝试订阅；retry_at 为 0 表示没有待冷却的失败。
inline bool SubscriptionRetryDue(std::uint64_t now_ms, std::uint64_t retry_at_ms) {
    return now_ms >= retry_at_ms;
}

}  // namespace gw
