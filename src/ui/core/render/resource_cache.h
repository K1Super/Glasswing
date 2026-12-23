#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace gw {

// 分桶 LRU 资源缓存：每种资源类型一个实例（分桶），桶内按最近使用淘汰。
// 容量触顶时只释放最旧的约 1/8，命中率不会在每次触顶时归零。
// 键必须包含资源的全部可见维度；值类型需可移动。
template <typename Key, typename Value, typename Hash = std::hash<Key>>
class ResourceCache {
public:
    explicit ResourceCache(std::size_t capacity = 128) : capacity_(capacity == 0 ? 1 : capacity) {}

    Value* Find(const Key& key) {
        const auto found = entries_.find(key);
        if (found == entries_.end()) {
            return nullptr;
        }
        found->second.used = ++clock_;
        // 取址必须绕过值类型重载的 operator&：WRL ComPtr 的 & 返回代理对象，
        // 转成指针时会把被取址的 ComPtr 置空，缓存命中即自毁资源。
        return std::addressof(found->second.value);
    }

    const Value* Peek(const Key& key) const {
        const auto found = entries_.find(key);
        return found == entries_.end() ? nullptr : std::addressof(found->second.value);
    }

    // 插入并返回条目指针；同键覆盖不触发淘汰，新键触顶时先按最旧 1/8 释放
    Value* Insert(const Key& key, Value value) {
        const auto existing = entries_.find(key);
        if (existing != entries_.end()) {
            existing->second.value = std::move(value);
            existing->second.used = ++clock_;
            return std::addressof(existing->second.value);
        }
        Trim();
        Entry entry;
        entry.value = std::move(value);
        entry.used = ++clock_;
        auto inserted = entries_.emplace(key, std::move(entry));
        return std::addressof(inserted.first->second.value);
    }

    void Clear() {
        entries_.clear();
        clock_ = 0;
    }

    std::size_t size() const { return entries_.size(); }
    std::size_t capacity() const { return capacity_; }

    void SetCapacity(std::size_t capacity) {
        capacity_ = capacity == 0 ? 1 : capacity;
        Trim();
    }

private:
    struct Entry {
        Value value{};
        std::uint64_t used{0};
    };

    void Trim() {
        if (entries_.size() < capacity_) {
            return;
        }
        std::vector<std::uint64_t> stamps;
        stamps.reserve(entries_.size());
        for (const auto& item : entries_) {
            stamps.push_back(item.second.used);
        }
        std::sort(stamps.begin(), stamps.end());
        const std::size_t keep = std::max<std::size_t>(1, capacity_ - capacity_ / 8);
        const std::uint64_t threshold = stamps[stamps.size() - keep];
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (it->second.used < threshold) {
                it = entries_.erase(it);
            } else {
                ++it;
            }
        }
    }

    std::unordered_map<Key, Entry, Hash> entries_;
    std::size_t capacity_{128};
    std::uint64_t clock_{0};
};

}  // namespace gw
