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
    ta_key_entry *entries;
    uint32_t capacity;
    uint32_t used;
    uint32_t size;
} ta_ordered_set;

bool ta_set_copy(ta_ordered_set *empty, const ta_ordered_set *source, ta_arena *arena);
bool ta_set_add(ta_ordered_set *set, const ta_key *key, ta_arena *arena);
bool ta_set_has(const ta_ordered_set *set, const ta_key *key);
bool ta_set_delete(ta_ordered_set *set, const ta_key *key);
void ta_set_clear(ta_ordered_set *set);

#endif
