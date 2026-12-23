#include "platform/shell/icon_cache.h"

#include "base/log.h"
#include "platform/shell/shell_icon.h"
#include "base/win_util.h"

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
    if (found == icons_.end()) {
        return nullptr;
    }
    found->second.used = ++use_clock_;
    return found->second.image;
}

ImageRef IconCache::Ensure(const std::wstring& key,
                           const std::wstring& source,
                           const std::wstring& aumid,
                           int size) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = icons_.find(key);
        if (found != icons_.end()) {
            found->second.used = ++use_clock_;
            return found->second.image;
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
            found->second.used = ++use_clock_;
            return found->second.image;
        }
        icons_.emplace(key, Entry{image, ++use_clock_});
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
    // 最近使用淘汰：按使用计数升序释放最久未用的条目，保留真正在用的图标。
    // 只在超过上限时释放少量条目，避免容量触顶就丢掉整批已提取好的位图。
    const std::size_t keep = std::max<std::size_t>(1, capacity_ - capacity_ / 8);
    std::vector<std::pair<uint64_t, std::wstring>> ordered;
    ordered.reserve(icons_.size());
    for (const auto& item : icons_) {
        ordered.emplace_back(item.second.used, item.first);
    }
    std::sort(ordered.begin(), ordered.end());
    const std::size_t release = ordered.size() > keep ? ordered.size() - keep : 0;
    for (std::size_t i = 0; i < release; ++i) {
        icons_.erase(ordered[i].second);
    }
}

}  // namespace gw
