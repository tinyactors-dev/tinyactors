#ifndef TA_TINYSCRIPT_COLLECTION_H
#define TA_TINYSCRIPT_COLLECTION_H

#include "internal.h"

/* bits and tail are the canonical SameValueZero key. value is the original
 * JS representation, retained for iteration. Borrowed tails are immutable. */
typedef struct {
    uint64_t bits;
    ta_bytes tail;
    double value;
    uint8_t type;
    bool immutable_binding : 1; /* const in a private script environment. */
    bool read_only : 1; /* Non-writable data property, including through inheritance. */
    bool permanent : 1; /* Non-configurable own property. */
    bool host_owned : 1; /* Installed and updated only by the embedding application. */
    bool hidden : 1; /* Non-enumerable own property. Not part of key identity. */
    bool private_name : 1; /* A private name's element (ta_symbol): no reflection sees it. Not part of key identity. */
    uint32_t hash; /* Cached nonzero hash of (type, bits, tail); 0 when uncomputed. */
} ta_key;

_Static_assert(sizeof(ta_key) == 24 + 2 * sizeof(size_t), "ta_key stays 40 bytes on a 64-bit target");

static inline uint32_t ta_key_hash_scalar(uint8_t type, uint64_t bits)
{
    /* A product's low bits depend only on its operand's low bits, which are all zero in a small
     * integer's double: the high half is folded in first, so the buckets see the value. */
    uint64_t mixed = bits ^ ((uint64_t)type * UINT64_C(0x9e3779b97f4a7c15));
    mixed = (mixed ^ (mixed >> 32)) * UINT64_C(0xbf58476d1ce4e5b9);
    uint32_t hash = (uint32_t)(mixed ^ (mixed >> 32));
    return hash ? hash : 1u;
}

static inline uint32_t ta_key_hash_compute(const ta_key *key)
{
    uint32_t hash = ta_key_hash_scalar(key->type, key->bits);
    if (key->tail.length) {
        const uint8_t *data = key->tail.data;
        size_t i = 0, length = key->tail.length;
        for (; i + 4 <= length; i += 4) {
            uint32_t word = (uint32_t)data[i] | ((uint32_t)data[i + 1] << 8) |
                ((uint32_t)data[i + 2] << 16) | ((uint32_t)data[i + 3] << 24);
            hash = (hash ^ word) * UINT32_C(0x9e3779b1);
        }
        for (; i < length; ++i) hash = (hash ^ data[i]) * UINT32_C(16777619);
        hash ^= hash >> 16;
    }
    return hash ? hash : 1u;
}

static inline uint32_t ta_key_hash(const ta_key *key)
{
    return key->hash ? key->hash : ta_key_hash_compute(key);
}

typedef struct {
    ta_key key;
    uint32_t hash;
    uint32_t next;
} ta_key_entry;

typedef struct {
    uint64_t *ordinals; /* Lazily allocated when an iterator observes the table. */
    uint64_t last_ordinal;
    uint32_t *buckets;
    uint64_t *values; /* Allocated only for Map. Indexed alongside entries. */
    bool mapped;
    bool weak; /* Trace map values only while their keys are reachable. */
    bool dense; /* Entries 0..size-1, in insertion order. Only values exist. */
    uint32_t properties; /* A collection's own properties: the handle of a record beside it, 0 for none. */
    ta_key_entry *entries;
    uint32_t capacity;
    uint32_t used;
    uint32_t size;
} ta_ordered_table;

typedef struct { ta_key key; uint64_t value; } ta_map_pair;

/* The index a key names in a dense table of limit values, limit itself for the next one, or
 * UINT32_MAX when it names none of them. */
static inline uint32_t ta_dense_index(const ta_key *key, uint32_t limit)
{
    if (key->type != TA_NUMBER || !(key->value >= 0 && key->value <= limit)) return UINT32_MAX;
    uint32_t index = (uint32_t)key->value;
    return (double)index == key->value ? index : UINT32_MAX;
}

typedef struct { uint64_t after; uint32_t hint; } ta_table_cursor;

typedef struct { uint32_t indexed, extra; } ta_indexed_table_spec;

bool ta_table_observe(ta_ordered_table *table, ta_arena *arena);
/* Pre-allocates a non-dense mapped table with keys 0..spec.indexed-1 (values undefined) and room
 * for spec.extra additional keys, avoiding dense->table materialization and rehashing. */
bool ta_map_prepare_indexed(ta_ordered_table *map, ta_indexed_table_spec spec, ta_arena *arena);
/* One-based slot. Zero means the cursor reached the end. */
uint32_t ta_table_advance(const ta_ordered_table *table, ta_table_cursor *cursor);
/* Define storage and attributes together. Ordinary writes preserve the
 * attributes of an existing entry; a definition can replace them. */
bool ta_map_define(ta_ordered_table *map, const ta_map_pair *pair, ta_arena *arena);
bool ta_map_put(ta_ordered_table *map, const ta_map_pair *pair, ta_arena *arena);
/* -1 on allocation failure, otherwise the JavaScript deletion result. */
int ta_map_delete(ta_ordered_table *map, const ta_key *key, ta_arena *arena);
const ta_key *ta_stored_key(const ta_ordered_table *table, const ta_key *key);
bool ta_map_get(const ta_ordered_table *map, const ta_key *key, uint64_t *value);
bool ta_set_copy(ta_ordered_table *empty, const ta_ordered_table *source, ta_arena *arena);
bool ta_set_add(ta_ordered_table *set, const ta_key *key, ta_arena *arena);
bool ta_set_has(const ta_ordered_table *set, const ta_key *key);
bool ta_set_delete(ta_ordered_table *set, const ta_key *key);
void ta_set_clear(ta_ordered_table *set);

#endif
