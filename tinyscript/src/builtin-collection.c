/* Built-in Map, Set, WeakMap, WeakSet and WeakRef: construction from iterables, weak-key checks
 * and their instructions. */
#include "builtin.h"

bool ta_can_be_held_weakly(ta_tinyscript_executor *state, const ta_key *key)
{
    if (ta_object_type(key->type)) return true;
    ta_symbol symbol;
    return key->type == TA_SYMBOL && ta_read_symbol(state, key->value, &symbol) && !symbol.registered;
}

bool ta_table_consume(ta_tinyscript_executor *state, ta_ordered_table *table, ta_binary64 element)
{
    ta_map_pair pair = {0};
    /* An index getter is a guest call (d-native-reentry). */
    if (ta_tag_kind(element.bits) == TA_ACCESSOR) return ta_unsupported(state, "a collection built from an index getter");
    if (table->mapped) {
        uint8_t kind = ta_tag_kind(element.bits);
        if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator value is not an entry object");
        double ref = ta_unpack_scalar(element);
        if (kind == TA_ARRAY) {
            const ta_array *entry = ta_array_at(state, ref);
            if (!entry) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            element.bits = ta_array_element(state, entry, 0);
            pair.value = ta_array_element(state, entry, 1);
            if (ta_tag_kind(element.bits) == TA_ACCESSOR || ta_tag_kind(pair.value) == TA_ACCESSOR)
                return ta_unsupported(state, "a Map entry with an index getter");
        } else if (kind == TA_RECORD) {
            const ta_record *record = ta_record_at(state, ref);
            if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_key zero = ta_index_key(0), one = ta_index_key(1);
            element.bits = pair.value = ta_tag_prefix(TA_VOID);
            if (ta_typed_indices(record)) { /* A typed array entry: its elements, a BigInt made for a BigInt type. */
                if (!ta_typed_get(state, (ta_typed_element){record, &zero}, &element.bits) || !ta_typed_get(state, (ta_typed_element){ta_record_at(state, ref), &one}, &pair.value))
                    return false;
            } else {
                ta_record_lookup(state, (ta_record_key){record, &zero}, &element.bits);
                ta_record_lookup(state, (ta_record_key){record, &one}, &pair.value);
            }
            if (ta_tag_kind(element.bits) == TA_ACCESSOR || ta_tag_kind(pair.value) == TA_ACCESSOR)
                return ta_unsupported(state, "a Map entry with an index getter");
        } else {
            ta_key identity = {.type = kind, .value = ref};
            if (!ta_make_key(state, &identity))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            element.bits = pair.value = ta_tag_prefix(TA_VOID);
        }
    }
    pair.key = (ta_key){.type = ta_tag_kind(element.bits), .value = ta_unpack_scalar(element)};
    if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (table->weak && !ta_can_be_held_weakly(state, &pair.key))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
    bool ok = table->mapped ? ta_map_put(table, &pair, ta_heap_arena(state)) : ta_set_add(table, &pair.key, ta_heap_arena(state));
    return ok || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static void ta_sift_index(uint32_t *indices, uint32_t count, uint32_t root)
{
    uint32_t value = indices[root];
    while (root < count / 2) {
        uint32_t child = root * 2 + 1;
        if (child + 1 < count && indices[child] < indices[child + 1]) ++child;
        if (value >= indices[child]) break;
        indices[root] = indices[child];
        root = child;
    }
    indices[root] = value;
}

static bool ta_array_index_in_span(const ta_key *key, uint32_t first, uint32_t length)
{
    return key->type == TA_NUMBER && key->value >= first && key->value < length &&
           (uint32_t)key->value == key->value;
}

/* Index data can be sparse at every level. Count and collect only inherited
 * indices in the uncovered range so billion-hole arrays stay cheap. */
/* The indices from first up an array's prototypes hold. */
typedef struct { const ta_array *array; uint32_t first; } ta_inherited_scan;

static size_t ta_inherited_array_indices(const ta_tinyscript_executor *state, ta_inherited_scan scan, uint32_t *indices)
{
    const ta_array *array = scan.array;
    uint32_t first = scan.first;
    size_t count = 0;
    ta_binary64 parent = array->prototype.bits ? array->prototype : ta_pack_value(TA_ARRAY, ta_implicit_array_prototype(state));
    for (; ta_tag_kind(parent.bits) != TA_NULL; parent = ta_parent_ref(state, parent)) {
        uint32_t ref = (uint32_t)parent.bits;
        if (!ref) continue; /* Virtual intrinsic prototypes have no indexed properties. */
        const ta_ordered_table *table;
        if (ta_tag_kind(parent.bits) == TA_ARRAY) {
            const ta_array *held = ta_array_at(state, ref);
            if (!held->sparse) {
                for (uint32_t i = first; i < held->count && i < array->length; ++i) {
                    if (indices) indices[count] = i;
                    ++count;
                }
                continue;
            }
            table = held->sparse;
        } else {
            const ta_record *record = ta_record_at(state, ref);
            /* Shared shapes contain only named string keys. */
            if (record->field_count == TA_RECORD_SHAPED) continue;
            if (record->field_count != TA_RECORD_TABLE) {
                for (uint32_t i = 0; i < record->field_count; ++i) {
                    const ta_key *key = &ta_record_pairs(record)[i].key;
                    if (!ta_array_index_in_span(key, first, array->length)) continue;
                    if (indices) indices[count] = (uint32_t)key->value;
                    ++count;
                }
                continue;
            }
            table = record->table;
        }
        for (uint32_t i = 0; i < table->used; ++i) {
            const ta_key *key = &table->entries[i].key;
            if (!ta_array_index_in_span(key, first, array->length)) continue;
            if (indices) indices[count] = (uint32_t)key->value;
            ++count;
        }
    }
    return count;
}

/* Array iteration visits numeric positions in ascending order. An entire
 * gap contributes one undefined Set key (or fails as a Map entry). */
static bool ta_array_into_table(ta_tinyscript_executor *state, ta_ordered_table *table, const ta_array *array)
{
    const ta_ordered_table *elements = array->sparse;
    ta_binary64 hole = {.bits = ta_tag_prefix(TA_VOID)};
    uint32_t first = 0;
    if (!elements) {
        for (; first < array->count; ++first)
            if (!ta_table_consume(state, table, (ta_binary64){.bits = array->values[first]})) return false;
        if (first == array->length) return true;
    }
    size_t inherited = ta_inherited_array_indices(state, (ta_inherited_scan){array, first}, NULL);
    if (!elements && !inherited) return ta_table_consume(state, table, hole);
    size_t own = elements ? elements->size : 0;
    /* Borrow scratch space at the far end of the invocation arena. */
    ta_arena *arena = ta_heap_arena(state);
    size_t capacity = arena->capacity;
    if (inherited > UINT32_MAX - own || own + inherited > ta_arena_room(arena) / sizeof(uint32_t))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    size_t bytes = (own + inherited) * sizeof(uint32_t);
    uint32_t *indices;
    bool at_top = bytes + _Alignof(uint32_t) <= capacity - arena->used;
    if (at_top) {
        uintptr_t end = (uintptr_t)(arena->data + capacity - bytes);
        end -= end % _Alignof(uint32_t);
        indices = (uint32_t *)end;
        arena->capacity = end - (uintptr_t)arena->data;
    } else {
        /* Beyond the gap: from the overflow path, kept until the next collection. */
        indices = ta_allocate(arena, bytes, _Alignof(uint32_t));
        if (!indices) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    uint32_t count = inherited ? (uint32_t)ta_inherited_array_indices(state, (ta_inherited_scan){array, first}, indices) : 0;
    if (elements) for (uint32_t i = 0; i < elements->used; ++i) {
        const ta_key *key = &elements->entries[i].key;
        if (ta_array_index_in_span(key, first, array->length)) indices[count++] = (uint32_t)key->value;
    }
    for (uint32_t i = count / 2; i > 0; --i) ta_sift_index(indices, count, i - 1);
    for (uint32_t i = count; i > 1; --i) {
        uint32_t top = indices[0];
        indices[0] = indices[i - 1];
        indices[i - 1] = top;
        ta_sift_index(indices, i - 1, 0);
    }
    bool ok = true;
    uint32_t next = first;
    for (uint32_t i = 0; i < count && ok; ++i) {
        uint32_t index = indices[i];
        if (index < next) continue;
        if (next != index) ok = ta_table_consume(state, table, hole);
        if (ok) ok = ta_table_consume(state, table, (ta_binary64){.bits = ta_array_element(state, array, index)});
        next = index + 1;
    }
    if (ok && next < array->length) ok = ta_table_consume(state, table, hole);
    if (at_top) arena->capacity = capacity;
    return ok;
}

bool ta_guest_collection(ta_tinyscript_executor *state, uint8_t kind)
{
    uint32_t native = kind == TA_MAP ? TA_NATIVE_GLOBAL_MAP : kind == TA_SET ? TA_NATIVE_GLOBAL_SET :
        kind == TA_WEAK_MAP ? TA_NATIVE_GLOBAL_WEAKMAP : kind == TA_WEAK_SET ? TA_NATIVE_GLOBAL_WEAKSET : TA_NATIVE_GLOBAL_WEAKREF;
    ta_binary64 prototype; /* The realm's own %Map.prototype% and its kin: a data property of its native's record. */
    if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, native), &prototype)) return false;
    if (ta_tag_kind(prototype.bits) != TA_RECORD) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_new_record(state, ta_record_at(state, ta_unpack_scalar(prototype)), NULL)) return false;
    uint32_t record = (uint32_t)ta_pop(state);
    uint32_t *properties = ta_side_properties(state, ta_pack_value(kind, ta_unpack_scalar(*ta_peek(state, 0))));
    if (!properties) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *properties = record;
    return true;
}

bool ta_construct_table(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_ordered_table *set = ta_allocate(ta_heap_arena(state), sizeof *set, _Alignof(ta_ordered_table));
    if (set == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    bool map = intrinsic == TA_INTRINSIC_MAP_NEW || intrinsic == TA_INTRINSIC_MAP_FROM_MAP || intrinsic == TA_INTRINSIC_MAP_FROM_ARRAY;
    bool weak = intrinsic == TA_INTRINSIC_WEAK_MAP_NEW || intrinsic == TA_INTRINSIC_WEAK_SET_NEW;
    if (weak) map = intrinsic == TA_INTRINSIC_WEAK_MAP_NEW;
    *set = (ta_ordered_table){.mapped = map, .weak = weak, .dense = !weak};
    if (intrinsic == TA_INTRINSIC_SET_FROM_SET || intrinsic == TA_INTRINSIC_MAP_FROM_MAP) {
        const ta_ordered_table *source = ta_table_at(state, ta_pop(state), map ? TA_MAP : TA_SET);
        if (source == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_set_copy(set, source, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (intrinsic == TA_INTRINSIC_SET_FROM_ARRAY || intrinsic == TA_INTRINSIC_MAP_FROM_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_pop(state));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_array_into_table(state, set, array)) return false;
    } else if (intrinsic == TA_INTRINSIC_SET_FROM_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        size_t cursor = 0;
        while (cursor < text.units.length) {
            double element = (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor);
            ta_key key = {.type = TA_STRING, .value = element};
            if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_set_add(set, &key, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    uint8_t kind = weak ? (map ? TA_WEAK_MAP : TA_WEAK_SET) : map ? TA_MAP : TA_SET;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = set}) && ta_realm_collection(state, kind);
}

bool ta_collection_iterates(ta_tinyscript_executor *state, const ta_native_invocation *construction)
{
    uint32_t id = (uint32_t)construction->method.bits;
    ta_binary64 source = construction->args.count ? construction->args.values[0] : ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return false;
    bool map = id == TA_NATIVE_GLOBAL_MAP || id == TA_NATIVE_GLOBAL_WEAKMAP;
    bool weak = id == TA_NATIVE_GLOBAL_WEAKMAP || id == TA_NATIVE_GLOBAL_WEAKSET;
    /* A weak collection has no table-building path (ta_construct_collection): it always iterates. */
    bool native = (kind == TA_ARRAY && !weak) || (id == TA_NATIVE_GLOBAL_MAP && kind == TA_MAP) || (id == TA_NATIVE_GLOBAL_SET && kind == TA_SET) ||
        (id == TA_NATIVE_GLOBAL_SET && kind == TA_STRING);
    if (!native) return true;
    /* The adder the collection's prototype gives: another than the intrinsic one is called per value. */
    ta_binary64 prototype;
    if (!ta_constructor_prototype(state, construction->receiver, &prototype)) return false;
    if (!ta_object_type(ta_tag_kind(prototype.bits)) && !ta_constructor_prototype(state, construction->method, &prototype)) return false;
    ta_key key = map ? ta_fixed_key(TA_FIELD_SET) : ta_native_key(TA_NATIVE_SET_ADD);
    uint64_t adder = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){prototype, &key}, &adder);
    uint32_t intrinsic = id == TA_NATIVE_GLOBAL_MAP ? TA_NATIVE_MAP_SET : id == TA_NATIVE_GLOBAL_SET ? TA_NATIVE_SET_ADD :
        id == TA_NATIVE_GLOBAL_WEAKMAP ? TA_NATIVE_WEAK_MAP_SET : TA_NATIVE_WEAK_SET_ADD;
    return adder != ta_pack_value(TA_NATIVE, intrinsic).bits;
}

bool ta_identity_valid(const ta_tinyscript_executor *state, uint8_t kind, double scalar)
{
    switch (kind) {
        case TA_SYMBOL: return ta_read_symbol(state, scalar, &(ta_symbol){0});
        case TA_ITERATOR: return ta_iterator_object(state, scalar) != NULL;
        case TA_FUNCTION: return ta_guest_function_value(state, scalar);
        case TA_NATIVE: return scalar >= 1 && scalar < (double)TA_NATIVE_COUNT;
        case TA_RECORD: return ta_record_at(state, scalar) != NULL;
        case TA_WEAK_REF: return ta_object_at(state, scalar, TA_OBJECT_WEAK_REF) != NULL;
        case TA_NAMESPACE: return ta_object_at(state, scalar, TA_OBJECT_NAMESPACE) != NULL;
        case TA_PROXY: return ta_object_at(state, scalar, TA_OBJECT_PROXY) != NULL;
        case TA_ARRAY: return ta_array_at(state, scalar) != NULL;
        default: return (ta_collection_type(kind) || ta_weak_collection_type(kind)) && ta_table_at(state, scalar, kind);
    }
}

bool ta_set_instruction(ta_tinyscript_executor *state, uint32_t intrinsic, bool compiled)
{
    if (intrinsic == TA_INTRINSIC_SET_NEW || intrinsic == TA_INTRINSIC_SET_FROM_SET || intrinsic == TA_INTRINSIC_SET_FROM_STRING)
        return ta_construct_table(state, intrinsic);
    uint32_t called = intrinsic, depth = ta_hot_view(state)->value_count;
    ta_key key;
    if (intrinsic >= TA_INTRINSIC_SET_ADD_VALUE && intrinsic <= TA_INTRINSIC_SET_DELETE_VALUE) {
        ta_binary64 value = ta_pop_slot(state);
        key = (ta_key){.type = ta_tag_kind(value.bits), .value = ta_unpack_scalar(value)};
        if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        intrinsic = TA_INTRINSIC_SET_ADD + (intrinsic - TA_INTRINSIC_SET_ADD_VALUE);
    } else if (intrinsic >= TA_INTRINSIC_SET_ADD && intrinsic <= TA_INTRINSIC_SET_DELETE) {
        uint32_t type = (uint32_t)(int32_t)ta_pop(state);
        key = (ta_key){.type = (uint8_t)type, .value = ta_pop(state)};
        if (type > UINT8_MAX || !ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    double receiver = ta_pop(state);
    ta_ordered_table *set = ta_table_at(state, receiver, TA_SET);
    if (set == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (compiled && __builtin_expect(!ta_collection_plain(state, set, TA_SET), 0)) {
        ta_hot(state)->value_count = depth; /* The operands, popped but not overwritten. */
        return ta_collection_call(state, called);
    }
    switch (intrinsic) {
        case TA_INTRINSIC_SET_ADD:
            if (!ta_set_add(set, &key, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return ta_push(state, receiver);
        case TA_INTRINSIC_SET_HAS: return ta_push(state, ta_set_has(set, &key));
        case TA_INTRINSIC_SET_DELETE: {
            int removed = ta_map_delete(set, &key, ta_heap_arena(state));
            return removed < 0 ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : ta_push(state, removed);
        }
        case TA_INTRINSIC_SET_SIZE: return ta_push(state, set->size);
        default: ta_set_clear(set); return true;
    }
}

bool ta_map_instruction(ta_tinyscript_executor *state, uint32_t intrinsic, bool compiled)
{
    if (intrinsic == TA_INTRINSIC_MAP_NEW || intrinsic == TA_INTRINSIC_MAP_FROM_MAP)
        return ta_construct_table(state, intrinsic);
    uint32_t depth = ta_hot_view(state)->value_count;
    ta_map_pair pair = {0};
    if (intrinsic == TA_INTRINSIC_MAP_SET) pair.value = ta_pop_slot(state).bits;
    if (intrinsic >= TA_INTRINSIC_MAP_SET && intrinsic <= TA_INTRINSIC_MAP_DELETE) {
        ta_binary64 word = ta_pop_slot(state);
        pair.key = (ta_key){.type = ta_tag_kind(word.bits), .value = ta_unpack_scalar(word)};
        if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    double handle = ta_pop(state);
    ta_ordered_table *map = ta_table_at(state, handle, TA_MAP);
    if (map == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (compiled && __builtin_expect(!ta_collection_plain(state, map, TA_MAP), 0)) {
        ta_hot(state)->value_count = depth; /* The operands, popped but not overwritten. */
        return ta_collection_call(state, intrinsic);
    }
    switch (intrinsic) {
        case TA_INTRINSIC_MAP_SIZE: return ta_push(state, map->size);
        case TA_INTRINSIC_MAP_CLEAR: ta_set_clear(map); return true;
        case TA_INTRINSIC_MAP_SET:
            if (!ta_map_put(map, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return ta_push(state, handle);
        case TA_INTRINSIC_MAP_GET: {
            uint64_t value = ta_tag_prefix(TA_VOID);
            ta_map_get(map, &pair.key, &value);
            return ta_push_slot(state, (ta_binary64){.bits = value});
        }
        case TA_INTRINSIC_MAP_HAS: return ta_push(state, ta_set_has(map, &pair.key));
        default: {
            int removed = ta_map_delete(map, &pair.key, ta_heap_arena(state));
            return removed < 0 ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : ta_push(state, removed);
        }
    }
}

/* Construction and successful dereference keep the target alive until the
 * embedder ends the JS job. Holding a target adds no heap allocation. */
bool ta_weak_ref_instruction(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    bool make = intrinsic == TA_INTRINSIC_WEAK_REF_NEW;
    ta_binary64 target;
    if (make) {
        target = ta_pop_slot(state);
        ta_key key = {.type = ta_tag_kind(target.bits), .value = ta_unpack_scalar(target)};
        if (!ta_can_be_held_weakly(state, &key)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid WeakRef target");
        if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else {
        const ta_object *ref = ta_object_at(state, ta_pop(state), TA_OBJECT_WEAK_REF);
        if (!ref) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        target.bits = ref->value.weak_ref.target;
    }
    ta_keep_alive(state, target);
    return make ? ta_store_object(state, (ta_object){.kind = TA_OBJECT_WEAK_REF, .value.weak_ref.target = target.bits}) &&
        ta_realm_collection(state, TA_WEAK_REF) : ta_push_slot(state, target);
}

bool ta_weak_instruction(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_NEW || intrinsic == TA_INTRINSIC_WEAK_SET_NEW) return ta_construct_table(state, intrinsic);
    bool map = intrinsic <= TA_INTRINSIC_WEAK_MAP_DELETE || intrinsic == TA_INTRINSIC_WEAK_MAP_CONSUME;
    bool insert = intrinsic == TA_INTRINSIC_WEAK_MAP_SET || intrinsic == TA_INTRINSIC_WEAK_SET_ADD;
    ta_map_pair pair = {0};
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_SET) pair.value = ta_pop_slot(state).bits;
    ta_binary64 arg = ta_pop_slot(state);
    double receiver = ta_pop(state);
    ta_ordered_table *table = ta_table_at(state, receiver, map ? TA_WEAK_MAP : TA_WEAK_SET);
    if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_CONSUME || intrinsic == TA_INTRINSIC_WEAK_SET_CONSUME)
        return ta_table_consume(state, table, arg);
    pair.key = (ta_key){.type = ta_tag_kind(arg.bits), .value = ta_unpack_scalar(arg)};
    bool eligible = ta_can_be_held_weakly(state, &pair.key);
    if (eligible && !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (insert) {
        if (!eligible) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
        bool ok = map ? ta_map_put(table, &pair, ta_heap_arena(state)) : ta_set_add(table, &pair.key, ta_heap_arena(state));
        return ok ? ta_push(state, receiver) : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_GET) {
        uint64_t value = ta_tag_prefix(TA_VOID);
        if (eligible) ta_map_get(table, &pair.key, &value);
        return ta_push_slot(state, (ta_binary64){.bits = value});
    }
    if (!eligible) return ta_push(state, 0);
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_HAS || intrinsic == TA_INTRINSIC_WEAK_SET_HAS)
        return ta_push(state, ta_set_has(table, &pair.key));
    return ta_push(state, ta_set_delete(table, &pair.key));
}

ta_binary64 ta_collection_value(const ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return receiver;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_COLLECTION) return receiver;
    return ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
}

/* Dynamic calls and compiled member calls use the same table operations.
 * Check the JavaScript receiver brand before consuming any handle. A method that returns its
 * receiver (set, add) returns a subclass's instance, not the collection it boxes. */
bool ta_invoke_collection_method(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t id = call->id;
    ta_binary64 this_value = call->receiver, first = call->argument, second = call->second;
    uint16_t owner = ta_native_method_at(id)->owner;
    ta_binary64 receiver = ta_collection_value(state, this_value);
    if (ta_tag_kind(receiver.bits) != owner)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    if (!ta_push(state, ta_unpack_scalar(receiver))) return false;
    unsigned arity = ta_native_method_at(id)->arity;
    if ((arity && !ta_push_slot(state, first)) || (arity == 2 && !ta_push_slot(state, second))) return false;
    uint32_t op = ta_native_method_at(id)->intrinsic;
    bool ok;
    if (owner == TA_MAP) ok = ta_map_instruction(state, op, false);
    else if (owner == TA_SET) {
        if (arity) op = TA_INTRINSIC_SET_ADD_VALUE + (op - TA_INTRINSIC_SET_ADD);
        ok = ta_set_instruction(state, op, false);
    } else if (owner == TA_WEAK_REF) ok = ta_weak_ref_instruction(state, op);
    else ok = ta_weak_instruction(state, op);
    uint8_t result = ta_native_method_at(id)->result;
    if (!ok || result == TA_DYNAMIC) return ok;
    if (result == owner && this_value.bits != receiver.bits) { ta_drop(state, 1); return ta_push_slot(state, this_value); }
    return ta_push_slot(state, ta_pack_value(result, result == TA_VOID ? 0 : ta_pop(state)));
}

/* Map.prototype.getOrInsert and WeakMap.prototype.getOrInsert (key, value): the stored value of key,
 * -0 read as +0, or value, inserted; a WeakMap's key must be one it can hold weakly. */
bool ta_map_get_or_insert(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint8_t kind = call->id == TA_NATIVE_WEAK_MAP_GET_OR_INSERT ? TA_WEAK_MAP : TA_MAP;
    ta_binary64 receiver = ta_collection_value(state, call->receiver);
    if (ta_tag_kind(receiver.bits) != kind)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    ta_map_pair pair = {.key = {.type = ta_tag_kind(call->argument.bits), .value = ta_unpack_scalar(call->argument)},
                        .value = call->second.bits};
    if (kind == TA_WEAK_MAP && !ta_can_be_held_weakly(state, &pair.key))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
    ta_ordered_table *map = ta_table_at(state, ta_unpack_scalar(receiver), kind);
    if (!map || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint64_t stored;
    if (ta_map_get(map, &pair.key, &stored)) return ta_push_slot(state, (ta_binary64){.bits = stored});
    if (!ta_map_put(map, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_push_slot(state, (ta_binary64){.bits = pair.value});
}

/* The set-like's member read in C (GetSetRecord's Get), with the stack left as it was. */
typedef struct { ta_binary64 set_like; const char *name; } ta_set_record_member;

static bool ta_set_record_read(ta_tinyscript_executor *state, const ta_set_record_member *member, ta_binary64 *value)
{
    if (!ta_push_slot(state, member->set_like) || !ta_ascii_value(state, ta_text(member->name)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ))
        return false;
    *value = ta_pop_slot(state);
    return true;
}

/* A Set's element at index (dense: the number index), or a key of type 0 for a deleted entry. */
static ta_key ta_set_element(const ta_tinyscript_executor *state, const ta_ordered_table *set, uint32_t index)
{
    if (!set->dense) return set->entries[index].key;
    ta_key key = {.type = TA_NUMBER, .value = index};
    ta_make_key(state, &key); /* A number is always a key. */
    return key;
}

static uint32_t ta_set_span(const ta_ordered_table *set)
{
    return set->dense ? set->size : set->used;
}

typedef struct { const ta_ordered_table *walked, *excluded; ta_ordered_table *result; bool present; } ta_set_filter;

/* Adds to the result each element of walked that is (present) or is not in excluded, in order. */
static bool ta_set_filter_into(ta_tinyscript_executor *state, const ta_set_filter *filter)
{
    for (uint32_t i = 0, span = ta_set_span(filter->walked); i < span; ++i) {
        ta_key key = ta_set_element(state, filter->walked, i);
        if (key.type != 0 && ta_set_has(filter->excluded, &key) == filter->present &&
            !ta_set_add(filter->result, &key, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return true;
}

/* Whether some element of walked is (present) or is not in excluded; the filter's result unused. */
static bool ta_set_any(const ta_tinyscript_executor *state, const ta_set_filter *filter)
{
    for (uint32_t i = 0, span = ta_set_span(filter->walked); i < span; ++i) {
        ta_key key = ta_set_element(state, filter->walked, i);
        if (key.type != 0 && ta_set_has(filter->excluded, &key) == filter->present) return true;
    }
    return false;
}

bool ta_set_operation(ta_tinyscript_executor *state, const ta_method_call *call, bool *done)
{
    *done = false;
    ta_binary64 receiver = ta_collection_value(state, call->receiver), other = call->argument;
    /* A plain Set: a subclass's instance or one with own properties reads them as the guest body does. */
    if (ta_tag_kind(receiver.bits) != TA_SET || ta_tag_kind(other.bits) != TA_SET || ta_has_guest_accessors(state)) return true;
    const ta_ordered_table *self = ta_table_at(state, ta_unpack_scalar(receiver), TA_SET);
    const ta_ordered_table *argument = ta_table_at(state, ta_unpack_scalar(other), TA_SET);
    if (!self || !argument) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (argument->properties) return true;
    ta_binary64 size, has, keys;
    if (!ta_set_record_read(state, &(ta_set_record_member){other, "size"}, &size) ||
        !ta_set_record_read(state, &(ta_set_record_member){other, "has"}, &has) ||
        !ta_set_record_read(state, &(ta_set_record_member){other, "keys"}, &keys)) return false;
    /* Calling the intrinsic has and keys reads other's [[SetData]], unobservably. */
    if (ta_tag_kind(size.bits) != TA_NUMBER || size.number != argument->size ||
        has.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_SET_HAS).bits || keys.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_SET_VALUES).bits)
        return true;
    *done = true;
    bool smaller = self->size <= argument->size;
    switch (call->id) {
        case TA_NATIVE_PROTO_SET_ISSUBSETOF:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, smaller && !ta_set_any(state, &(ta_set_filter){self, argument, NULL, false})));
        case TA_NATIVE_PROTO_SET_ISSUPERSETOF:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN,
                self->size >= argument->size && !ta_set_any(state, &(ta_set_filter){argument, self, NULL, false})));
        case TA_NATIVE_PROTO_SET_ISDISJOINTFROM:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN,
                !ta_set_any(state, &(ta_set_filter){smaller ? self : argument, smaller ? argument : self, NULL, true})));
        default: break;
    }
    if (!ta_construct_table(state, TA_INTRINSIC_SET_NEW)) return false;
    double handle = ta_pop(state);
    ta_ordered_table *result = ta_table_at(state, handle, TA_SET);
    if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool ok = true;
    switch (call->id) {
        case TA_NATIVE_PROTO_SET_UNION: /* This set's elements, then other's it lacks, in other's order. */
            ok = ta_set_copy(result, self, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ok = ok && ta_set_filter_into(state, &(ta_set_filter){argument, self, result, false});
            break;
        case TA_NATIVE_PROTO_SET_INTERSECTION: /* In the order of the set walked: this one when it is not larger. */
            ok = ta_set_filter_into(state, &(ta_set_filter){smaller ? self : argument, smaller ? argument : self, result, true});
            break;
        case TA_NATIVE_PROTO_SET_DIFFERENCE:
            ok = ta_set_filter_into(state, &(ta_set_filter){self, argument, result, false});
            break;
        default: /* TA_NATIVE_PROTO_SET_SYMMETRICDIFFERENCE: this set's elements other lacks, then other's this lacks. */
            ok = ta_set_filter_into(state, &(ta_set_filter){self, argument, result, false}) &&
                ta_set_filter_into(state, &(ta_set_filter){argument, self, result, false});
            break;
    }
    return ok && ta_push_slot(state, ta_pack_value(TA_SET, handle));
}

/* The size getters of Map.prototype and Set.prototype: a receiver of the getter's own kind only. */
bool ta_collection_size(ta_tinyscript_executor *state, uint32_t id, ta_binary64 receiver)
{
    uint8_t kind = id == TA_NATIVE_GET_MAP_SIZE ? TA_MAP : TA_SET;
    receiver = ta_collection_value(state, receiver);
    if (ta_tag_kind(receiver.bits) != kind) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection size receiver");
    const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(receiver), kind);
    if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, table->size));
}

/* FinalizationRegistry (ECMA-262 26.2): a boxed record of brand TA_BRAND_FINALIZATION whose primitive
 * is a WeakMap from each unregister token to how many registrations name it. Its cleanup callback
 * never runs, which the specification allows (a host need not schedule cleanup jobs), so neither
 * the callback, the targets nor the held values are kept: unregister's answer is all that is
 * observable, and a token's entry goes when the token does. */
static ta_ordered_table *ta_registry_tokens(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_FINALIZATION) return NULL;
    ta_binary64 tokens = ((const ta_boxed_record *)object->value.ordinary.record)->primitive;
    return ta_table_at(state, ta_unpack_scalar(tokens), TA_WEAK_MAP);
}

/* A value as a key the registry may hold weakly: an object or a symbol not in the registry. */
static bool ta_weak_key(ta_tinyscript_executor *state, ta_binary64 value, ta_key *key)
{
    *key = (ta_key){.type = ta_tag_kind(value.bits), .value = ta_unpack_scalar(value)};
    if (key->type != TA_SYMBOL && !ta_object_type(key->type)) return false;
    return ta_can_be_held_weakly(state, key) && ta_make_key(state, key);
}

bool ta_finalization_construct(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    if (!call->args.count || !ta_callable(call->args.values[0]))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "FinalizationRegistry: the cleanup callback must be callable");
    ta_binary64 prototype;
    if (!ta_prototype_from_constructor(state, &(ta_prototype_source){call->receiver, TA_NATIVE_GLOBAL_FINALIZATIONREGISTRY}, &prototype))
        return false;
    if (!ta_push_slot(state, prototype) || !ta_construct_table(state, TA_INTRINSIC_WEAK_MAP_NEW)) return false;
    ta_binary64 tokens = ta_pack_value(TA_WEAK_MAP, ta_pop(state));
    /* Any object is a prototype (GetPrototypeFromConstructor), an array or a function too. */
    if (!ta_new_boxed_record(state, NULL, tokens)) return false;
    double handle = ta_pop(state);
    prototype = ta_pop_slot(state);
    ta_new_record_at(state, handle)->prototype = prototype;
    ta_mark_prototype(state, prototype);
    ta_handle_slot(state, (uint32_t)handle)->value.ordinary.brand = TA_BRAND_FINALIZATION;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}

bool ta_finalization_method(ta_tinyscript_executor *state, const ta_registry_call *call)
{
    ta_ordered_table *tokens = ta_registry_tokens(state, call->receiver);
    if (!tokens) return ta_language_error(state, TA_ERROR_TYPEERROR, "FinalizationRegistry method requires a FinalizationRegistry receiver");
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = call->args.count ? call->args.values[0] : undefined;
    ta_binary64 second = call->args.count > 1 ? call->args.values[1] : undefined;
    ta_binary64 third = call->args.count > 2 ? call->args.values[2] : undefined;
    ta_key key;
    if (call->id == TA_NATIVE_PROTO_FINALIZATIONREGISTRY_UNREGISTER) {
        if (!ta_weak_key(state, first, &key)) return ta_language_error(state, TA_ERROR_TYPEERROR, "FinalizationRegistry.unregister: invalid token");
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_set_delete(tokens, &key)));
    }
    ta_key target;
    if (!ta_weak_key(state, first, &target)) return ta_language_error(state, TA_ERROR_TYPEERROR, "FinalizationRegistry.register: invalid target");
    if (first.bits != second.bits) { /* SameValue of an object or a symbol is identity. */
        if (ta_tag_kind(third.bits) == TA_VOID) return ta_push_slot(state, undefined);
        if (!ta_weak_key(state, third, &key)) return ta_language_error(state, TA_ERROR_TYPEERROR, "FinalizationRegistry.register: invalid unregister token");
        uint64_t count = ta_pack_value(TA_NUMBER, 0).bits;
        ta_map_get(tokens, &key, &count);
        ta_map_pair pair = {.key = key, .value = ta_pack_value(TA_NUMBER, (ta_binary64){.bits = count}.number + 1).bits};
        return ta_map_put(tokens, &pair, ta_heap_arena(state)) ? ta_push_slot(state, undefined) : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_language_error(state, TA_ERROR_TYPEERROR, "FinalizationRegistry.register: the target and the held value are the same");
}

bool ta_finalization_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_FINALIZATIONREGISTRY)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == TA_FINALIZATIONREGISTRY &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("FinalizationRegistry")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}

/* A Map's, a Set's, a WeakMap's, a WeakSet's or a WeakRef's own properties live in a record beside
 * it, made by the first write of one, whose prototype is the object's and which is as extensible
 * as the object was. *receiver becomes that record when there is one (or make made it), as a
 * function's properties record replaces the function (ta_function_properties); without one, and
 * with make false, it stays. */
bool ta_collection_properties(ta_tinyscript_executor *state, ta_binary64 *receiver, bool make)
{
    const uint32_t *properties = ta_side_properties(state, *receiver);
    if (!properties) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!*properties) {
        if (!make) return true;
        ta_binary64 parent;
        if (!ta_parent_of(state, *receiver, &parent)) return false;
        const ta_object *object = ta_object_at(state, ta_unpack_scalar(*receiver),
            ta_tag_kind(receiver->bits) == TA_WEAK_REF ? TA_OBJECT_WEAK_REF : TA_OBJECT_TABLE);
        bool nonextensible = object && object->nonextensible;
        const ta_record *prototype = ta_tag_kind(parent.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(parent)) : NULL;
        if (!ta_new_record(state, prototype, NULL)) return false;
        uint32_t record = (uint32_t)ta_pop(state);
        ta_new_record_at(state, record)->nonextensible = nonextensible;
        uint32_t *slot = ta_side_properties(state, *receiver); /* The record's allocation may have moved the table. */
        if (!slot) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *slot = record;
        properties = slot;
    }
    *receiver = ta_pack_value(TA_RECORD, *properties);
    return true;
}

/* The leaves of builtins/collections.ts's Set methods, privileged intrinsics over a Set's table (a
 * value of kind TA_SET, coll_set_value's). */
static ta_ordered_table *ta_coll_table(ta_tinyscript_executor *state, ta_binary64 set)
{
    ta_ordered_table *table = ta_tag_kind(set.bits) == TA_SET ? ta_table_at(state, ta_unpack_scalar(set), TA_SET) : NULL;
    if (!table) ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return table;
}

/* A value as a Set key, -0 as +0 (CanonicalizeKeyedCollectionKey). */
static bool ta_coll_key(ta_tinyscript_executor *state, ta_binary64 value, ta_key *key)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER && value.number == 0) value = ta_pack_value(TA_NUMBER, 0);
    *key = (ta_key){.type = ta_tag_kind(value.bits), .value = ta_unpack_scalar(value)};
    return ta_make_key(state, key) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

bool ta_collection_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    switch (intrinsic) {
    case TA_INTRINSIC_COLL_SET_VALUE: { /* coll_set_value(o): RequireInternalSlot(O, [[SetData]]). */
        ta_binary64 set = ta_collection_value(state, ta_pop_slot(state));
        if (ta_tag_kind(set.bits) != TA_SET) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
        return ta_push_slot(state, set);
    }
    case TA_INTRINSIC_COLL_SET_SIZE: { /* coll_set_size(set): its live elements. */
        const ta_ordered_table *table = ta_coll_table(state, ta_pop_slot(state));
        return table && ta_push_slot(state, (ta_binary64){.number = table->size});
    }
    case TA_INTRINSIC_COLL_SET_NEXT: { /* coll_set_next(set, index): the first live element's index at or past it, or -1. */
        uint32_t index = (uint32_t)ta_pop_slot(state).number;
        const ta_ordered_table *table = ta_coll_table(state, ta_pop_slot(state));
        if (!table) return false;
        for (uint32_t span = ta_set_span(table); index < span; ++index)
            if (ta_set_element(state, table, index).type != 0) return ta_push_slot(state, (ta_binary64){.number = index});
        return ta_push_slot(state, (ta_binary64){.number = -1});
    }
    case TA_INTRINSIC_COLL_SET_ELEMENT: { /* coll_set_element(set, index): the live element at index. */
        uint32_t index = (uint32_t)ta_pop_slot(state).number;
        const ta_ordered_table *table = ta_coll_table(state, ta_pop_slot(state));
        if (!table) return false;
        ta_key key = ta_set_element(state, table, index);
        return ta_push_slot(state, key.type ? ta_pack_value(key.type, key.value) : ta_pack_value(TA_VOID, 0));
    }
    case TA_INTRINSIC_COLL_SET_NEW: { /* coll_set_new(source): a new Set, a copy of source unless it is undefined. */
        ta_binary64 source = ta_pop_slot(state);
        if (!ta_construct_table(state, TA_INTRINSIC_SET_NEW)) return false;
        double handle = ta_pop(state);
        ta_ordered_table *result = ta_table_at(state, handle, TA_SET);
        if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (ta_tag_kind(source.bits) != TA_VOID) {
            const ta_ordered_table *copied = ta_coll_table(state, source);
            if (!copied) return false;
            if (!ta_set_copy(result, copied, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        return ta_push_slot(state, ta_pack_value(TA_SET, handle));
    }
    case TA_INTRINSIC_COLL_SET_HAS: { /* coll_set_has(set, value): SetDataHas. */
        ta_binary64 value = ta_pop_slot(state);
        const ta_ordered_table *table = ta_coll_table(state, ta_pop_slot(state));
        ta_key key;
        return table && ta_coll_key(state, value, &key) && ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_set_has(table, &key)));
    }
    case TA_INTRINSIC_COLL_SET_PUT: { /* coll_set_put(set, value, add): the value appended when absent, or removed. */
        bool add = ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
        ta_binary64 value = ta_pop_slot(state);
        ta_ordered_table *table = ta_coll_table(state, ta_pop_slot(state));
        ta_key key;
        if (!table || !ta_coll_key(state, value, &key)) return false;
        if (add ? !ta_set_has(table, &key) && !ta_set_add(table, &key, ta_heap_arena(state)) : ta_map_delete(table, &key, ta_heap_arena(state)) < 0)
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    case TA_INTRINSIC_COLL_GROUP: { /* coll_group(target, key): AddValueToKeyedGroup's group of key, made empty when absent. */
        ta_binary64 key = ta_pop_slot(state), target = ta_pop_slot(state), group;
        bool map = ta_tag_kind(target.bits) == TA_MAP;
        ta_map_pair pair = {0};
        ta_key property;
        uint64_t found;
        bool present;
        if (map) {
            if (ta_tag_kind(key.bits) == TA_NUMBER && key.number == 0) key = ta_pack_value(TA_NUMBER, 0);
            pair.key = (ta_key){.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)};
            const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(target), TA_MAP);
            if (!table || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            present = ta_map_get(table, &pair.key, &found);
        } else {
            if (ta_tag_kind(target.bits) != TA_RECORD || !ta_property_key(state, key, &property)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            present = ta_chain_lookup(state, (ta_key_query){target, &property}, &found);
        }
        if (present) return ta_push_slot(state, (ta_binary64){.bits = found});
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        group = ta_pack_value(TA_ARRAY, ta_pop(state));
        if (map) {
            ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(target), TA_MAP);
            pair.value = group.bits;
            if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_map_put(table, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else {
            ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
            ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
                .values = {[TA_DESC_VALUE] = group, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
            if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, target, property, input}))
                return false;
            ta_drop(state, 1);
        }
        return ta_push_slot(state, group);
    }
    case TA_INTRINSIC_COLL_ENTRY: { /* coll_entry(collection, cursor): the next live entry past cursor [after, hint, value, key], written into it. */
        ta_binary64 cursor = ta_pop_slot(state), collection = ta_pop_slot(state);
        uint8_t kind = ta_tag_kind(collection.bits);
        const ta_ordered_table *table = kind == TA_MAP || kind == TA_SET ? ta_table_at(state, ta_unpack_scalar(collection), kind) : NULL;
        ta_array *at = ta_tag_kind(cursor.bits) == TA_ARRAY ? ta_new_array_at(state, ta_unpack_scalar(cursor)) : NULL;
        if (!table || !at || at->length < 2) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_table_cursor position = {(uint64_t)((ta_binary64){.bits = ta_array_element(state, at, 0)}).number,
            (uint32_t)((ta_binary64){.bits = ta_array_element(state, at, 1)}).number};
        uint32_t slot = ta_table_advance(table, &position);
        if (!slot) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        const ta_key *entry = &table->entries[slot - 1].key;
        ta_binary64 key = ta_pack_value(entry->type, entry->value);
        ta_binary64 value = kind == TA_MAP ? (ta_binary64){.bits = table->values[slot - 1]} : key;
        const ta_binary64 fields[4] = {{.number = (double)position.after}, {.number = position.hint}, value, key};
        for (uint32_t i = 0; i < 4; ++i)
            if (!ta_array_put(state, at, &(ta_map_pair){.key = ta_index_key(i), .value = fields[i].bits})) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
    }
    case TA_INTRINSIC_COLL_PUT: { /* coll_put(map, key, value): the value stored for the key of a Map or WeakMap. */
        ta_binary64 value = ta_pop_slot(state), key = ta_pop_slot(state), map = ta_pop_slot(state);
        uint8_t kind = ta_tag_kind(map.bits);
        ta_map_pair pair = {.key = {.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)}, .value = value.bits};
        ta_ordered_table *table = kind == TA_MAP || kind == TA_WEAK_MAP ? ta_table_at(state, ta_unpack_scalar(map), kind) : NULL;
        if (!table || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_map_put(table, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
