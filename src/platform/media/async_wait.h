#pragma once

// WinRT 异步等待预算：媒体查询与命令下发必须有界返回，禁止无超时 get()。
// 头文件只依赖 Foundation 的状态枚举；operation 只需提供
// wait_for / GetResults / Cancel，便于假异步源单测。
#include <winrt/Windows.Foundation.h>

#include <chrono>
#include <cstdint>

namespace gw::media {

// 单次等待切片：超时后仍按切片轮询，兼顾及时取消与低忙等。
inline constexpr std::uint32_t kAsyncSliceMs = 200;
// 总预算：系统媒体会话在设备繁忙或服务重启时可能长时间不返回。
inline constexpr std::uint32_t kAsyncBudgetMs = 3000;

// 在给定预算内等待异步操作；预算耗尽时取消并返回 false。
template <typename Async, typename Result>
bool AwaitWithBudgetFor(Async& operation, std::chrono::milliseconds budget,
                        std::chrono::milliseconds slice, Result* out) {
    if (out == nullptr) {
        return false;
    }
    const auto deadline = std::chrono::steady_clock::now() + budget;
    while (std::chrono::steady_clock::now() < deadline) {
        const auto status = operation.wait_for(slice);
        if (status == winrt::Windows::Foundation::AsyncStatus::Completed) {
            *out = operation.GetResults();
            return true;
        }
        // 已失败或已取消：不再等到总预算耗尽
        if (status != winrt::Windows::Foundation::AsyncStatus::Started) {
            return false;
        }
    }
    operation.Cancel();
    return false;
}

// 生产路径：统一使用固定切片与总预算。
template <typename Async, typename Result>
bool AwaitWithBudget(Async& operation, Result* out) {
    return AwaitWithBudgetFor(operation, std::chrono::milliseconds(kAsyncBudgetMs),
                              std::chrono::milliseconds(kAsyncSliceMs), out);
}

}  // namespace gw::media
