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
} ta_key;

typedef struct {
    ta_key key;
    uint32_t hash;
    uint32_t next;
} ta_key_entry;

typedef struct {
    uint32_t *buckets;
    uint64_t *values; /* Allocated only for Map. Indexed alongside entries. */
    bool mapped;
    bool dense; /* Entries 0..size-1, in insertion order. Only values exist. */
    ta_key_entry *entries;
    uint32_t capacity;
    uint32_t used;
    uint32_t size;
} ta_ordered_table;

typedef struct { ta_key key; uint64_t value; } ta_map_pair;

bool ta_map_put(ta_ordered_table *map, const ta_map_pair *pair, ta_arena *arena);
/* -1 on allocation failure, otherwise the JavaScript deletion result. */
int ta_map_delete(ta_ordered_table *map, const ta_key *key, ta_arena *arena);
bool ta_map_get(const ta_ordered_table *map, const ta_key *key, uint64_t *value);
bool ta_set_copy(ta_ordered_table *empty, const ta_ordered_table *source, ta_arena *arena);
bool ta_set_add(ta_ordered_table *set, const ta_key *key, ta_arena *arena);
bool ta_set_has(const ta_ordered_table *set, const ta_key *key);
bool ta_set_delete(ta_ordered_table *set, const ta_key *key);
void ta_set_clear(ta_ordered_table *set);

#endif
