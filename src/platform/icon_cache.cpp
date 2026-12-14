#include "platform/icon_cache.h"

#include "platform/log.h"
#include "platform/shell_icon.h"
#include "platform/win_util.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace gw {
namespace {

constexpr uint64_t kFailureCooldownMs = 30000;

}  // namespace

ImageRef IconCache::Peek(const std::wstring& key) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = icons_.find(key);
    return found != icons_.end() ? found->second : nullptr;
}

ImageRef IconCache::Ensure(const std::wstring& key,
                           const std::wstring& source,
                           const std::wstring& aumid,
                           int size) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = icons_.find(key);
        if (found != icons_.end()) {
            return found->second;
        }
        const auto failed = failed_.find(key);
        if (failed != failed_.end()) {
            if (GetTickCount64() - failed->second < kFailureCooldownMs) {
                return nullptr;
            }
            failed_.erase(failed);
        }
    }
    ImageRef image = ExtractShellIcon(source, aumid, size);
    if (!image) {
        std::lock_guard<std::mutex> lock(mutex_);
        failed_[key] = GetTickCount64();
        PruneLocked();
        Log::Warn("图标提取失败: " + WideToUtf8(aumid.empty() ? source : aumid));
        return nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = icons_.find(key);
        if (found != icons_.end()) {
            return found->second;
        }
        icons_.emplace(key, image);
        failed_.erase(key);
        PruneLocked();
    }
    // 即使缓存淘汰了刚插入的项，调用方仍持有这一份有效位图。
    return image;
}

void IconCache::PruneLocked() {
    if (failed_.size() > capacity_) {
        // 失败表超过容量时按时间戳淘汰最旧的一半，避免瞬时故障长期占据
        std::vector<std::pair<uint64_t, std::wstring>> ordered;
        ordered.reserve(failed_.size());
        for (const auto& item : failed_) {
            ordered.emplace_back(item.second, item.first);
        }
        std::sort(ordered.begin(), ordered.end());
        for (std::size_t i = 0; i < ordered.size() / 2; ++i) {
            failed_.erase(ordered[i].second);
        }
    }
    if (icons_.size() <= capacity_) {
        return;
    }
    // 简单淘汰：保留最近插入的一半，避免无界增长；下一次使用会重新提取。
    std::size_t target = capacity_ / 2;
    while (icons_.size() > target && !icons_.empty()) {
        icons_.erase(icons_.begin());
    }
}

}  // namespace gw
