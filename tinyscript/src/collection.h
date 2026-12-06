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
    bool immutable_binding; /* const in a private script environment. */
    bool read_only; /* Non-writable data property, including through inheritance. */
    bool permanent; /* Non-configurable own property. */
    bool host_owned; /* Installed and updated only by the embedding application. */
    bool hidden; /* Non-enumerable own property. Not part of key identity. */
    bool private_name; /* A private name's element (ta_symbol): no reflection sees it. Not part of key identity. */
} ta_key;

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
