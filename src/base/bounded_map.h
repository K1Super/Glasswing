#pragma once

// 有界会话缓存修剪：容量触顶时按调用方给出的时间戳淘汰最旧条目。
// 只在越界时做一次 O(n) 扫描，适用于条目少、写入不频繁的会话表。
#include <cstddef>

namespace gw {

template <typename Map, typename Age>
void TrimBoundedMap(Map* map, std::size_t capacity, Age age) {
    if (map == nullptr || capacity == 0) {
        return;
    }
    while (map->size() > capacity) {
        auto oldest = map->begin();
        for (auto it = map->begin(); it != map->end(); ++it) {
            if (age(it->second) < age(oldest->second)) {
                oldest = it;
            }
        }
        map->erase(oldest);
    }
}

}  // namespace gw
