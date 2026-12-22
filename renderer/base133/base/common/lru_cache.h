// SPDX-FileCopyrightText: Copyright 2021 yuzu Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#if defined(T8_TEXCACHE_OPT) && T8_TEXCACHE_OPT
#include <limits>
#include <type_traits>
#include <utility>
#include <vector>
#else
#include <deque>
#include <type_traits>
#endif

#include "common/types.h"

namespace Common {

#if defined(T8_TEXCACHE_OPT) && T8_TEXCACHE_OPT
// Adapted from shadps4-emu/shadPS4 PR #5219 (raphaelthegreat, GPL-2.0-or-later):
// intrusive index-based doubly-linked LRU + free list backed by std::vector (no per-node allocs).
template <typename ObjectType, typename TickType>
class LeastRecentlyUsedCache {
    static constexpr size_t INVALID_INDEX = std::numeric_limits<size_t>::max();

    struct Item {
        ObjectType obj{};
        TickType tick{};
        size_t next = INVALID_INDEX;
        size_t prev = INVALID_INDEX;
    };

public:
    LeastRecentlyUsedCache() = default;
    ~LeastRecentlyUsedCache() = default;

    size_t Insert(ObjectType obj, TickType tick) {
        const size_t new_id = Build();
        auto& item = item_pool[new_id];
        item.obj = std::move(obj);
        item.tick = tick;
        Attach(new_id);
        return new_id;
    }

    void Touch(size_t id, TickType tick) {
        auto& item = item_pool[id];
        if (item.tick >= tick) {
            return;
        }
        item.tick = tick;
        if (id == last_item) {
            return;
        }
        Detach(id);
        Attach(id);
    }

    void Free(size_t id) {
        Detach(id);
        auto& item = item_pool[id];
        item.prev = INVALID_INDEX;
        item.next = free_list;
        free_list = id;
    }

    template <typename Func>
    void ForEachItemBelow(TickType tick, Func&& func) {
        static constexpr bool RETURNS_BOOL =
            std::is_same_v<std::invoke_result_t<Func, ObjectType>, bool>;
        size_t iterator = first_item;
        while (iterator != INVALID_INDEX) {
            auto& item = item_pool[iterator];
            if (static_cast<s64>(tick) - static_cast<s64>(item.tick) < 0) {
                return;
            }
            const size_t next = item.next;
            if constexpr (RETURNS_BOOL) {
                if (func(item.obj)) {
                    return;
                }
            } else {
                func(item.obj);
            }
            iterator = next;
        }
    }

private:
    size_t Build() {
        if (free_list == INVALID_INDEX) {
            const size_t item_id = item_pool.size();
            item_pool.emplace_back();
            return item_id;
        }
        const size_t item_id = free_list;
        auto& item = item_pool[item_id];
        free_list = item.next;
        item.next = INVALID_INDEX;
        item.prev = INVALID_INDEX;
        return item_id;
    }

    void Attach(size_t id) {
        auto& item = item_pool[id];
        item.next = INVALID_INDEX;
        if (first_item == INVALID_INDEX) {
            first_item = id;
        }
        if (last_item == INVALID_INDEX) {
            item.prev = INVALID_INDEX;
            last_item = id;
        } else {
            item.prev = last_item;
            item_pool[last_item].next = id;
            last_item = id;
        }
    }

    void Detach(size_t id) {
        auto& item = item_pool[id];
        if (item.prev != INVALID_INDEX) {
            item_pool[item.prev].next = item.next;
        }
        if (item.next != INVALID_INDEX) {
            item_pool[item.next].prev = item.prev;
        }
        if (id == first_item) {
            first_item = item.next;
            if (first_item != INVALID_INDEX) {
                item_pool[first_item].prev = INVALID_INDEX;
            }
        }
        if (id == last_item) {
            last_item = item.prev;
            if (last_item != INVALID_INDEX) {
                item_pool[last_item].next = INVALID_INDEX;
            }
        }
    }

    std::vector<Item> item_pool;
    size_t first_item = INVALID_INDEX;
    size_t last_item = INVALID_INDEX;
    size_t free_list = INVALID_INDEX;
};
#else
template <typename ObjectType, typename TickType>
class LeastRecentlyUsedCache {
    struct Item {
        ObjectType obj;
        TickType tick;
        Item* next{};
        Item* prev{};
    };

public:
    LeastRecentlyUsedCache() : first_item{}, last_item{} {}
    ~LeastRecentlyUsedCache() = default;

    size_t Insert(ObjectType obj, TickType tick) {
        const auto new_id = Build();
        auto& item = item_pool[new_id];
        item.obj = obj;
        item.tick = tick;
        Attach(item);
        return new_id;
    }

    void Touch(size_t id, TickType tick) {
        auto& item = item_pool[id];
        if (item.tick >= tick) {
            return;
        }
        item.tick = tick;
        if (&item == last_item) {
            return;
        }
        Detach(item);
        Attach(item);
    }

    void Free(size_t id) {
        auto& item = item_pool[id];
        Detach(item);
        item.prev = nullptr;
        item.next = nullptr;
        free_items.push_back(id);
    }

    template <typename Func>
    void ForEachItemBelow(TickType tick, Func&& func) {
        static constexpr bool RETURNS_BOOL =
            std::is_same_v<std::invoke_result<Func, ObjectType>, bool>;
        Item* iterator = first_item;
        while (iterator) {
            if (static_cast<s64>(tick) - static_cast<s64>(iterator->tick) < 0) {
                return;
            }
            Item* next = iterator->next;
            if constexpr (RETURNS_BOOL) {
                if (func(iterator->obj)) {
                    return;
                }
            } else {
                func(iterator->obj);
            }
            iterator = next;
        }
    }

private:
    size_t Build() {
        if (free_items.empty()) {
            const size_t item_id = item_pool.size();
            auto& item = item_pool.emplace_back();
            item.next = nullptr;
            item.prev = nullptr;
            return item_id;
        }
        const size_t item_id = free_items.front();
        free_items.pop_front();
        auto& item = item_pool[item_id];
        item.next = nullptr;
        item.prev = nullptr;
        return item_id;
    }

    void Attach(Item& item) {
        if (!first_item) {
            first_item = &item;
        }
        if (!last_item) {
            last_item = &item;
        } else {
            item.prev = last_item;
            last_item->next = &item;
            item.next = nullptr;
            last_item = &item;
        }
    }

    void Detach(Item& item) {
        if (item.prev) {
            item.prev->next = item.next;
        }
        if (item.next) {
            item.next->prev = item.prev;
        }
        if (&item == first_item) {
            first_item = item.next;
            if (first_item) {
                first_item->prev = nullptr;
            }
        }
        if (&item == last_item) {
            last_item = item.prev;
            if (last_item) {
                last_item->next = nullptr;
            }
        }
    }

    std::deque<Item> item_pool;
    std::deque<size_t> free_items;
    Item* first_item{};
    Item* last_item{};
};
#endif

} // namespace Common
