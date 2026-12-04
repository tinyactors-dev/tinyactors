#include "collection.h"

static uint32_t ta_key_hash(const ta_key *key)
{
    uint32_t hash = (2166136261u ^ key->type) * 16777619u;
    for (unsigned shift = 0; shift < 64; shift += 8)
        hash = (hash ^ (uint8_t)(key->bits >> shift)) * 16777619u;
    for (size_t i = 0; i < key->tail.length; ++i) hash = (hash ^ key->tail.data[i]) * 16777619u;
    return hash;
}

static uint32_t ta_key_find(const ta_ordered_set *set, const ta_key *key, uint32_t hash)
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

static void ta_link_key(ta_ordered_set *set, ta_key_entry entry)
{
    uint32_t bucket = entry.hash & (set->capacity - 1);
    entry.next = set->buckets[bucket];
    set->entries[set->used] = entry;
    set->buckets[bucket] = ++set->used;
    ++set->size;
}

static bool ta_set_allocate(ta_ordered_set *set, uint32_t capacity, ta_arena *arena)
{
    size_t available = arena->capacity - arena->used;
    if (capacity > available / (sizeof *set->entries + sizeof *set->buckets)) return false;
    size_t before = arena->used;
    ta_key_entry *entries = ta_allocate(arena, (size_t)capacity * sizeof *entries, _Alignof(ta_key_entry));
    uint32_t *buckets = ta_allocate(arena, (size_t)capacity * sizeof *buckets, _Alignof(uint32_t));
    if (entries == NULL || buckets == NULL) {
        arena->used = before;
        return false;
    }
    ta_zero(buckets, (size_t)capacity * sizeof *buckets);
    *set = (ta_ordered_set){.entries = entries, .buckets = buckets, .capacity = capacity};
    return true;
}

/* Source entries already carry their hashes and are unique. */
bool ta_set_copy(ta_ordered_set *empty, const ta_ordered_set *source, ta_arena *arena)
{
    if (source->size == 0) return true;
    uint32_t capacity = 8;
    while (capacity < source->size) capacity *= 2;
    if (!ta_set_allocate(empty, capacity, arena)) return false;
    for (uint32_t i = 0; i < source->used; ++i)
        if (source->entries[i].key.type != 0) ta_link_key(empty, source->entries[i]);
    return true;
}

/* Rebuild in insertion order. Compact in place when deletions have freed
 * enough entries, so repeated delete/add cycles reuse invocation storage. */
static bool ta_reserve_key(ta_ordered_set *set, ta_arena *arena)
{
    ta_ordered_set old = *set;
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
        if (old.entries[i].key.type != 0) ta_link_key(set, old.entries[i]);
    return true;
}

bool ta_set_add(ta_ordered_set *set, const ta_key *key, ta_arena *arena)
{
    uint32_t hash = ta_key_hash(key);
    if (ta_key_find(set, key, hash) != 0) return true;
    if (set->used == set->capacity && !ta_reserve_key(set, arena)) return false;
    ta_link_key(set, (ta_key_entry){.key = *key, .hash = hash});
    return true;
}

bool ta_set_has(const ta_ordered_set *set, const ta_key *key)
{
    return ta_key_find(set, key, ta_key_hash(key)) != 0;
}

bool ta_set_delete(ta_ordered_set *set, const ta_key *key)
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

void ta_set_clear(ta_ordered_set *set)
{
    ta_zero(set->buckets, (size_t)set->capacity * sizeof *set->buckets);
    set->used = 0;
    set->size = 0;
}
