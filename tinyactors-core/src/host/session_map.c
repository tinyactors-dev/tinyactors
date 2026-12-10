/* host/session_map.c — see session_map.h. */
#include "host/session_map.h"
#include "base/memory.h"

enum { SESSION_MAP_MIN_CAPACITY = 64u };
static const uint64_t session_map_multiplier = 0x9E3779B97F4A7C15ull;

static uint32_t session_map_hash(uint64_t key, uint32_t capacity) {
    return (uint32_t)((key * session_map_multiplier) >> 32) & (capacity - 1u);
}

static uint32_t session_map_slot(const session_map *map, uint64_t key) {
    uint32_t mask = map->capacity - 1u;
    uint32_t slot = session_map_hash(key, map->capacity);
    while (map->keys[slot] && map->keys[slot] != key)
        slot = (slot + 1u) & mask;
    return slot;
}

static int session_map_rehash(session_map *map, uint32_t capacity, const ta_allocator *allocator) {
    uint64_t *keys = (uint64_t *)allocator->alloc(allocator->context, sizeof(uint64_t) * capacity, 8);
    uint32_t *values =
        keys ? (uint32_t *)allocator->alloc(allocator->context, sizeof(uint32_t) * capacity, 8) : NULL;
    if (!values) {
        if (keys) allocator->free(allocator->context, keys, sizeof(uint64_t) * capacity);
        return 0;
    }
    ta_memset(keys, 0, sizeof(uint64_t) * capacity);
    session_map old = *map;
    map->keys = keys;
    map->values = values;
    map->capacity = capacity;
    map->count = 0;
    for (uint32_t i = 0; i < old.capacity; i++)
        if (old.keys[i]) {
            uint32_t at = session_map_slot(map, old.keys[i]);
            map->keys[at] = old.keys[i];
            map->values[at] = old.values[i];
            map->count++;
        }
    session_map_free(&old, allocator);
    return 1;
}

int session_map_reserve(session_map *map, uint32_t extra, const ta_allocator *allocator) {
    if ((uint64_t)(map->count + extra) * 2u <= map->capacity) return 1;
    uint32_t capacity = SESSION_MAP_MIN_CAPACITY;
    while ((uint64_t)(map->count + extra) * 4u > capacity)
        capacity *= 2u;
    return session_map_rehash(map, capacity, allocator);
}

void session_map_remove_at(session_map *map, uint32_t hole) {
    uint32_t mask = map->capacity - 1u;
    for (uint32_t probe = (hole + 1u) & mask; map->keys[probe]; probe = (probe + 1u) & mask) {
        uint32_t home = session_map_hash(map->keys[probe], map->capacity);
        if (((probe - home) & mask) >= ((probe - hole) & mask)) {
            map->keys[hole] = map->keys[probe];
            map->values[hole] = map->values[probe];
            hole = probe;
        }
    }
    map->keys[hole] = 0;
    map->values[hole] = TA_NIL;
    map->count--;
}

void session_map_put(session_map *map, uint64_t key, uint32_t value) {
    if (!map->capacity) return; /* nothing reserved: nothing to remove */
    uint32_t slot = session_map_slot(map, key);
    if (map->keys[slot] == key) {
        if (value == TA_NIL)
            session_map_remove_at(map, slot);
        else
            map->values[slot] = value;
    } else if (value != TA_NIL) {
        map->keys[slot] = key;
        map->values[slot] = value;
        map->count++;
    }
}

uint32_t session_map_remove_value(session_map *map, uint32_t value) {
    if (!map->capacity) return 0;
    uint32_t removed = 0;
    for (uint32_t slot = 0; slot < map->capacity;) {
        if (map->keys[slot] && map->values[slot] == value) {
            session_map_remove_at(map, slot); /* re-check slot if an entry shifted into it */
            removed++;
        } else {
            slot++;
        }
    }
    return removed;
}

void session_map_trim(session_map *map, const ta_allocator *allocator) {
    if (!map->capacity) return;
    if (!map->count) {
        session_map_free(map, allocator);
        return;
    }
    if (map->capacity <= SESSION_MAP_MIN_CAPACITY || (uint64_t)map->count * 8u > map->capacity)
        return;
    uint32_t capacity = SESSION_MAP_MIN_CAPACITY;
    while ((uint64_t)map->count * 4u > capacity)
        capacity *= 2u;
    if (capacity < map->capacity) (void)session_map_rehash(map, capacity, allocator);
}

uint32_t session_map_get(const session_map *map, uint64_t key) {
    if (!map->capacity) return TA_NIL;
    uint32_t slot = session_map_slot(map, key);
    return map->keys[slot] == key ? map->values[slot] : TA_NIL;
}

uint32_t session_map_next(const session_map *map, uint32_t *cursor, uint64_t *key) {
    for (; *cursor < map->capacity; (*cursor)++)
        if (map->keys[*cursor]) {
            *key = map->keys[*cursor];
            return map->values[(*cursor)++];
        }
    return TA_NIL;
}

void session_map_free(session_map *map, const ta_allocator *allocator) {
    if (map->keys) allocator->free(allocator->context, map->keys, sizeof(uint64_t) * map->capacity);
    if (map->values)
        allocator->free(allocator->context, map->values, sizeof(uint32_t) * map->capacity);
    map->keys = NULL;
    map->values = NULL;
    map->capacity = map->count = 0;
}
