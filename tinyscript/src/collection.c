#include "collection.h"

static uint32_t ta_key_hash(const ta_key *key)
{
    uint32_t hash = (2166136261u ^ key->type) * 16777619u;
    for (unsigned shift = 0; shift < 64; shift += 8)
        hash = (hash ^ (uint8_t)(key->bits >> shift)) * 16777619u;
    for (size_t i = 0; i < key->tail.length; ++i) hash = (hash ^ key->tail.data[i]) * 16777619u;
    return hash;
}

static uint32_t ta_key_find(const ta_ordered_table *set, const ta_key *key, uint32_t hash)
{
    if (set->size == 0) return 0;
    uint32_t slot = set->buckets[hash & (set->capacity - 1)];
    while (slot != 0) {
        const ta_key_entry *entry = &set->entries[slot - 1];
        if (entry->hash == hash && entry->key.type == key->type && entry->key.bits == key->bits &&
            ta_equal(entry->key.tail, key->tail)) return slot;
        slot = entry->next;
    }
    return 0;
}

static void ta_link_key(ta_ordered_table *set, ta_key_entry entry)
{
    uint32_t bucket = entry.hash & (set->capacity - 1);
    entry.next = set->buckets[bucket];
    set->entries[set->used] = entry;
    set->buckets[bucket] = ++set->used;
    ++set->size;
}

static bool ta_set_allocate(ta_ordered_table *set, uint32_t capacity, ta_arena *arena)
{
    size_t available = arena->capacity - arena->used;
    size_t entry_bytes = sizeof *set->entries + sizeof *set->buckets + (set->mapped ? sizeof *set->values : 0);
    if (capacity > available / entry_bytes) return false;
    size_t before = arena->used;
    ta_key_entry *entries = ta_allocate(arena, (size_t)capacity * sizeof *entries, _Alignof(ta_key_entry));
    uint32_t *buckets = ta_allocate(arena, (size_t)capacity * sizeof *buckets, _Alignof(uint32_t));
    uint64_t *values = set->mapped ? ta_allocate(arena, (size_t)capacity * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (entries == NULL || buckets == NULL || (set->mapped && values == NULL)) {
        arena->used = before;
        return false;
    }
    ta_zero(buckets, (size_t)capacity * sizeof *buckets);
    *set = (ta_ordered_table){.entries = entries, .buckets = buckets, .capacity = capacity, .mapped = set->mapped, .values = values};
    return true;
}

/* Source entries already carry their hashes and are unique. */
bool ta_set_copy(ta_ordered_table *empty, const ta_ordered_table *source, ta_arena *arena)
{
    if (source->dense) {
        empty->dense = true;
        if (source->size == 0) return true;
        size_t bytes = (size_t)source->size * sizeof *source->values;
        empty->values = ta_allocate(arena, bytes, _Alignof(uint64_t));
        if (empty->values == NULL) return false;
        ta_copy(empty->values, source->values, bytes);
        empty->capacity = empty->used = empty->size = source->size;
        return true;
    }
    empty->dense = false;
    if (source->size == 0) return true;
    uint32_t capacity = 8;
    while (capacity < source->size) capacity *= 2;
    if (!ta_set_allocate(empty, capacity, arena)) return false;
    for (uint32_t i = 0; i < source->used; ++i)
        if (source->entries[i].key.type != 0) {
            if (empty->mapped) empty->values[empty->used] = source->values[i];
            ta_link_key(empty, source->entries[i]);
        }
    return true;
}

/* Rebuild in insertion order. Compact in place when deletions have freed
 * enough entries, so repeated delete/add cycles reuse invocation storage. */
static bool ta_reserve_key(ta_ordered_table *set, ta_arena *arena)
{
    ta_ordered_table old = *set;
    if (old.capacity != 0 && old.size < old.capacity / 2) {
        ta_zero(set->buckets, (size_t)set->capacity * sizeof *set->buckets);
        set->used = 0;
        set->size = 0;
    } else {
        if (old.capacity > UINT32_MAX / 2) return false;
        uint32_t capacity = old.capacity == 0 ? 8u : old.capacity * 2;
        if (!ta_set_allocate(set, capacity, arena)) return false;
    }
    for (uint32_t i = 0; i < old.used; ++i)
        if (old.entries[i].key.type != 0) {
            if (set->mapped) set->values[set->used] = old.values[i];
            ta_link_key(set, old.entries[i]);
        }
    return true;
}

/* Return the one-based slot so Map can replace a value without changing
 * insertion order or looking up the key a second time. */
static uint32_t ta_key_slot(ta_ordered_table *set, const ta_key *key, ta_arena *arena)
{
    uint32_t hash = ta_key_hash(key);
    uint32_t slot = ta_key_find(set, key, hash);
    if (slot != 0) return slot;
    if (set->used == set->capacity && !ta_reserve_key(set, arena)) return 0;
    ta_link_key(set, (ta_key_entry){.key = *key, .hash = hash});
    return set->used;
}

bool ta_set_add(ta_ordered_table *set, const ta_key *key, ta_arena *arena)
{
    return ta_key_slot(set, key, arena) != 0;
}

/* A dense Map has the same iteration order as an array of its values.
 * Materialize the hash index once a key breaks that invariant. */
static uint32_t ta_dense_index(const ta_key *key, uint32_t limit)
{
    if (key->type != TA_NUMBER || !(key->value >= 0 && key->value <= limit)) return UINT32_MAX;
    uint32_t index = (uint32_t)key->value;
    return (double)index == key->value ? index : UINT32_MAX;
}

static bool ta_map_materialize(ta_ordered_table *map, ta_arena *arena)
{
    ta_ordered_table next = {.mapped = true};
    uint32_t capacity = 8;
    while (capacity < map->size) {
        if (capacity > UINT32_MAX / 2) return false;
        capacity *= 2;
    }
    if (!ta_set_allocate(&next, capacity, arena)) return false;
    for (uint32_t i = 0; i < map->size; ++i) {
        ta_key key = {.type = TA_NUMBER, .value = i, .bits = (ta_binary64){.number = i}.bits};
        ta_link_key(&next, (ta_key_entry){.key = key, .hash = ta_key_hash(&key)});
        next.values[i] = map->values[i];
    }
    *map = next;
    return true;
}

static bool ta_dense_append(ta_ordered_table *map, uint64_t value, ta_arena *arena)
{
    if (map->size == map->capacity) {
        if (map->capacity > UINT32_MAX / 2) return false;
        uint32_t capacity = map->capacity ? map->capacity * 2 : 8;
        if (capacity > (arena->capacity - arena->used) / sizeof *map->values) return false;
        uint64_t *values = ta_allocate(arena, (size_t)capacity * sizeof *values, _Alignof(uint64_t));
        if (values == NULL) return false;
        ta_copy(values, map->values, (size_t)map->size * sizeof *values);
        map->values = values;
        map->capacity = capacity;
    }
    map->values[map->size++] = value;
    map->used = map->size;
    return true;
}

bool ta_map_put(ta_ordered_table *map, const ta_map_pair *pair, ta_arena *arena)
{
    if (map->dense) {
        uint32_t index = ta_dense_index(&pair->key, map->size);
        if (index < map->size) { map->values[index] = pair->value; return true; }
        if (index == map->size) return ta_dense_append(map, pair->value, arena);
        if (!ta_map_materialize(map, arena)) return false;
    }
    uint32_t slot = ta_key_slot(map, &pair->key, arena);
    if (slot == 0) return false;
    map->values[slot - 1] = pair->value;
    return true;
}

bool ta_map_get(const ta_ordered_table *map, const ta_key *key, uint64_t *value)
{
    if (map->dense) {
        uint32_t index = ta_dense_index(key, map->size);
        if (index >= map->size) return false;
        *value = map->values[index];
        return true;
    }
    uint32_t slot = ta_key_find(map, key, ta_key_hash(key));
    if (slot == 0) return false;
    *value = map->values[slot - 1];
    return true;
}

bool ta_set_has(const ta_ordered_table *set, const ta_key *key)
{
    if (set->dense) return ta_dense_index(key, set->size) < set->size;
    return ta_key_find(set, key, ta_key_hash(key)) != 0;
}

bool ta_set_delete(ta_ordered_table *set, const ta_key *key)
{
    uint32_t hash = ta_key_hash(key);
    uint32_t slot = ta_key_find(set, key, hash);
    if (slot == 0) return false;
    uint32_t *link = &set->buckets[hash & (set->capacity - 1)];
    while (*link != slot) link = &set->entries[*link - 1].next;
    *link = set->entries[slot - 1].next;
    set->entries[slot - 1] = (ta_key_entry){0};
    --set->size;
    return true;
}

int ta_map_delete(ta_ordered_table *map, const ta_key *key, ta_arena *arena)
{
    if (map->dense) {
        uint32_t index = ta_dense_index(key, map->size);
        if (index >= map->size) return 0;
        if (index == map->size - 1) {
            map->used = --map->size;
            return 1;
        }
        if (!ta_map_materialize(map, arena)) return -1;
    }
    return ta_set_delete(map, key);
}

void ta_set_clear(ta_ordered_table *set)
{
    if (!set->dense) ta_zero(set->buckets, (size_t)set->capacity * sizeof *set->buckets);
    set->used = 0;
    set->size = 0;
}
