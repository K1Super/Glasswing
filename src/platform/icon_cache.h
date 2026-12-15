#pragma once

#include "ui/core/image.h"

#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>

namespace gw {

// 图标缓存：工作线程阻塞提取，UI 线程只做无锁快速读取语义的 Peek。
// 同一路径/图标尺寸只提取一次，设备丢失或主题切换都不会触发重新提取。
class IconCache {
public:
    ImageRef Peek(const std::wstring& key);
    ImageRef Ensure(const std::wstring& key,
                    const std::wstring& source,
                    const std::wstring& aumid,
                    int size);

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
    std::unordered_map<std::wstring, uint64_t> failed_;
    std::size_t capacity_{256};
};

}  // namespace gw
