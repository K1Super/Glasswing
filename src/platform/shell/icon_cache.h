#pragma once

#include "base/image.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gw {

// 应用图标统一提取尺寸：提取键、缓存与各视口必须共用同一值，
// 任何一处尺寸漂移都会让同一应用重复提取，或读不到已经缓存好的位图。
inline constexpr int kShellIconBitmapSize = 96;

// 失败冷却默认值：高频轮询的调用方用它避免对持续失败的目标反复发起外壳调用；
// 自带走退避策略的调用方传 0，由自己的状态机独占重试节奏。
inline constexpr std::uint64_t kIconDefaultFailureCooldownMs = 30000;

// 图标缓存：工作线程阻塞提取，UI 线程只做无锁快速读取语义的 Peek。
// 同一路径/图标尺寸只提取一次，设备丢失或主题切换都不会触发重新提取。
class IconCache {
public:
    ImageRef Peek(const std::wstring& key);
    // failure_cooldown_ms 为 0 表示不做失败冷却：调用方需要立即拿到本次真实结果。
    ImageRef Ensure(const std::wstring& key,
                    const std::wstring& source,
                    const std::wstring& aumid,
                    int size,
                    std::uint64_t failure_cooldown_ms = kIconDefaultFailureCooldownMs);

private:
    void PruneLocked();

    struct Entry {
        ImageRef image;
        // 最近一次被读取时的使用计数：淘汰按它排序，而非哈希桶顺序
        std::uint64_t used{0};
    };

    std::mutex mutex_;
    std::unordered_map<std::wstring, Entry> icons_;
    // 单调使用计数：命中即刷新，容量触顶时只淘汰最久未用的一半以下
    std::uint64_t use_clock_{0};
    // 失败记录带时间戳：瞬时失败（安装升级、Shell 短暂不可用、网络盘未就绪）
    // 在冷却期后允许重试，而不是整个会话永久缺图标
    std::unordered_map<std::wstring, std::uint64_t> failed_;
    std::size_t capacity_{256};
};

}  // namespace gw
