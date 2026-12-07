/* Own properties: enumeration order, spread and concatenation, own-key visits, attributes and
 * deletion. */
#include "runtime.h"

static ta_map_pair ta_fixed_property(int32_t name, uint64_t value)
{
    return (ta_map_pair){.key = {.type = TA_STRING, .value = name, .hidden = name == TA_FIELD_LENGTH || name == TA_FIELD_NAME}, .value = value};
}

/* A record's named properties, its fields, shape or table, into a zeroed source (ta_own_source_for
 * sets slots again, with the indices of a boxed string). */
void ta_record_own_source(const ta_record *record, ta_own_source *source)
{
    if (record->field_count == TA_RECORD_SHAPED) {
        source->compact = record;
        source->slots = record->compact.shape->count;
    } else if (record->field_count == TA_RECORD_TABLE) {
        source->table = record->table;
        source->slots = record->table->used;
    } else {
        source->named = record->field_count;
        ta_copy(source->fixed, ta_record_pairs(record), source->named * sizeof *source->fixed);
    }
}

bool ta_own_source_for(ta_tinyscript_executor *state, ta_binary64 receiver, ta_own_source *source)
{
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    switch (kind) {
        case TA_RECORD: {
            const ta_record *record = ta_record_at(state, ref);
            if (!record) return false;
            if (record->indices == TA_INDICES_STRING) {
                source->string.units = ((const ta_string_box *)record)->units;
                source->indices = (uint32_t)(source->string.units.length / 2);
            } else if (ta_typed_indices(record)) {
                const ta_byte_box *box = (const ta_byte_box *)record;
                source->string.units = box->bytes;
                source->indices = (uint32_t)(box->bytes.length / ta_element_size(box->type));
                source->byte_indices = true;
                source->bigint_indices = record->indices == TA_INDICES_BIGINT;
                source->element_type = box->type;
            }
            ta_record_own_source(record, source);
            break;
        }
        case TA_ARRAY: {
            const ta_array *array = ta_array_at(state, ref);
            if (!array) return false;
            source->table = &array->elements;
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_LENGTH, ta_pack_value(TA_NUMBER, array->length).bits);
            break;
        }
        case TA_STRING:
            if (!ta_string_view_at(state, ref, &source->string)) return false;
            source->indices = (uint32_t)(source->string.units.length / 2);
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_LENGTH, ta_pack_value(TA_NUMBER, source->indices).bits);
            break;
        case TA_NATIVE:
            if (ref < 1 || ref >= (double)TA_NATIVE_COUNT) return false;
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_LENGTH,
                ta_pack_value(TA_NUMBER, ta_native_method_at((unsigned)ref)->arity).bits);
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_NAME, ta_pack_value(TA_STRING, (double)TA_NATIVE_NAME_REFERENCE + ref).bits);
            break;
        case TA_WEAK_REF: return ta_object_at(state, ref, TA_OBJECT_WEAK_REF) != NULL;
        case TA_WEAK_MAP: case TA_WEAK_SET: case TA_MAP: case TA_SET: return ta_table_at(state, ref, kind) != NULL;
        case TA_ITERATOR: return ta_iterator_object(state, ref) != NULL;
        case TA_BIGINT: return ta_bigint_at(state, ref) != NULL;
        case TA_SYMBOL: { ta_symbol symbol; return ta_read_symbol(state, ref, &symbol); }
        case TA_NUMBER: case TA_BOOLEAN: return true;
        default: return false;
    }
    if (source->table) source->slots = source->table->used;
    if (source->indices > UINT32_MAX - source->slots) return false;
    source->slots += source->indices;
    return source->slots <= UINT32_MAX - source->named;
}

/* The key at a slot without its value, for ordering. NULL is a virtual index
 * (a string's, a typed array's or a dense table's element), numbered *index;
 * a slot past the last entry has an empty key, which no listing takes. */
static inline const ta_key *ta_own_slot_key(const ta_own_source *s, uint32_t slot, uint32_t *index)
{
    static const ta_key none = {0};
    if (slot < s->named) return &s->fixed[slot].key;
    uint32_t i = slot - s->named;
    if (i < s->indices) return *index = i, NULL;
    i -= s->indices;
    if (s->compact) return &s->compact->compact.shape->keys[i];
    if (!s->table) return &none;
    if (s->table->dense) return *index = i, NULL;
    return &s->table->entries[i].key;
}

static inline unsigned ta_own_slot_group(const ta_own_source *s, uint32_t slot, uint32_t op)
{
    uint32_t index;
    const ta_key *key = ta_own_slot_key(s, slot, &index);
    if (key) return ta_own_group(key, op);
    return op == TA_INTRINSIC_OBJECT_SYMBOLS ? TA_SKIP_KEY : TA_INDEX_KEY;
}

ta_map_pair ta_own_slot(const ta_own_source *s, uint32_t slot)
{
    if (slot < s->named) return s->fixed[slot];
    uint32_t i = slot - s->named;
    if (i < s->indices)
        return (ta_map_pair){.key = ta_index_key(i), .value = s->bigint_indices ? ta_pack_value(TA_VOID, 0).bits : s->byte_indices ?
            ta_pack_value(TA_NUMBER, ta_element_number(s->string.units.data + i * ta_element_size(s->element_type), s->element_type)).bits :
            ta_unit_value(s->string.units, i).bits};
    i -= s->indices;
    if (s->compact) return (ta_map_pair){s->compact->compact.shape->keys[i], ta_field_value(s->compact, i)};
    if (s->table) {
        ta_key key = s->table->dense ? ta_index_key(i) : s->table->entries[i].key;
        return (ta_map_pair){.key = key, .value = s->table->values[i]};
    }
    return (ta_map_pair){0};
}

bool ta_own_slot_value(ta_tinyscript_executor *state, ta_own_position position, ta_map_pair *pair)
{
    const ta_own_source *s = position.source;
    *pair = ta_own_slot(s, position.slot);
    if (!s->bigint_indices || position.slot < s->named || position.slot - s->named >= s->indices) return true;
    /* Nothing moves between safe points: the source's bytes stay good across the allocation. */
    if (!ta_push_bigint_bits(state, ta_element_bits(s->string.units.data + (size_t)(position.slot - s->named) * 8, 8), s->element_type))
        return false;
    pair->value = ta_pop_slot(state).bits;
    return true;
}

/* With data descriptors the reads have no effects. Copy storage directly;
 * the receiver's own-key enumeration supplies index/string/symbol order.
 * This avoids a temporary key vector, including for sparse arrays. */
bool ta_needs_own_visits(const ta_tinyscript_executor *state, ta_binary64 source)
{
    if (!state->hot.has_guest_accessors) return false;
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, (uint32_t)source.bits);
        return array && array->has_own_accessors;
    }
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, (uint32_t)source.bits) :
        ta_callable(source) ? ta_cached_function_record(state, source) : NULL;
    return record && record->has_own_accessors;
}

static bool ta_begin_own_visits(ta_tinyscript_executor *, ta_own_visit, ta_binary64);

/* CopyDataProperties from a module namespace (ECMA-262 10.4.6): each export in code-unit order,
 * read live, so an uninitialized one throws; @@toStringTag is not enumerable. */
static bool ta_spread_namespace(ta_tinyscript_executor *state, ta_binary64 source, double target)
{
    if (!ta_module_namespace_keys(state, source, TA_INTRINSIC_OBJECT_NAMES)) return false;
    double names = ta_pop(state);
    for (uint32_t i = 0;; ++i) {
        const ta_array *list = ta_array_at(state, names);
        if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (i >= list->length) break;
        ta_map_pair property = {0};
        if (!ta_property_key(state, (ta_binary64){.bits = list->elements.values[i]}, &property.key) ||
            !ta_module_namespace_get(state, (ta_key_query){source, &property.key})) return false;
        property.value = ta_pop_slot(state).bits;
        const ta_record *existing = ta_record_at(state, target);
        ta_record *record = existing ? ta_writable_record(state, existing) : NULL;
        if (!record || !ta_record_define(record, &property, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_invalidate_record_fields(state, ta_record_at(state, target));
    return true;
}

bool ta_object_spread(ta_tinyscript_executor *state)
{
    ta_binary64 value = state->hot.values[--state->hot.value_count];
    const ta_record *target = ta_record_at(state, state->hot.values[state->hot.value_count - 1].number);
    if (!target) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (ta_needs_own_visits(state, value)) {
        --state->hot.value_count;
        return ta_begin_own_visits(state, (ta_own_visit){value, TA_INTRINSIC_OBJECT_SPREAD, target->identity}, (ta_binary64){.number = target->identity});
    }
    if (kind == TA_NAMESPACE) return ta_spread_namespace(state, value, state->hot.values[state->hot.value_count - 1].number);
    /* A Proxy's own keys and values come from its traps: copied in guest code. */
    if (ta_proxy_object(state, value)) {
        /* The target stays below the driver as the spread's result (TA_RETURN_SPREAD). */
        ta_binary64 operands[] = {value, ta_pack_value(TA_RECORD, target->identity), ta_pack_value(TA_VOID, 0)};
        return ta_driver_start(state, &(ta_driver_start_spec){TA_DRIVER_COPY, operands, 3, false, TA_RETURN_SPREAD});
    }
    ta_own_source source = {0};
    if (!ta_own_source_for(state, value, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_record *writable = ta_writable_record(state, target);
    if (!writable) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t slot = 0; slot < source.named + source.slots; ++slot) {
        ta_map_pair property;
        if (!ta_own_slot_value(state, (ta_own_position){&source, slot}, &property)) return false;
        if (!property.key.type || property.key.hidden) continue;
        if (ta_tag_kind(property.value) == TA_ACCESSOR) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        property.key.read_only = property.key.permanent = property.key.host_owned = false;
        if (!ta_record_define(writable, &property, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_invalidate_record_fields(state, writable);
    return true;
}
/* CopyDataProperties (7.3.25) as a native driver (docs/native-drivers.md): an object spread of a
 * proxy, and an object rest whose source is a proxy, holds a getter or is a module namespace. Its
 * requests are Reflect.ownKeys, Object.getOwnPropertyDescriptor and Reflect.get on the source, so a
 * proxy's traps and a getter run as guest calls; it defines each enumerable value it reads on the
 * target, and skips the excluded keys before reading them. Operands: the source, the target, the
 * excluded keys (an array of strings and symbols, or undefined), the listed keys, the next index and
 * the key being copied. Object.assign with a proxy source runs the same steps (TA_DRIVER_ASSIGN). */
enum { TA_COPY_SOURCE = 1, TA_COPY_TARGET, TA_COPY_EXCLUDED, TA_COPY_KEYS, TA_COPY_INDEX, TA_COPY_KEY, TA_COPY_NEXT_SOURCE };
enum { TA_COPY_LISTED = 1, TA_COPY_DESCRIBED, TA_COPY_READ, TA_COPY_WRITTEN };
/* TA_DRIVER_ASSIGN shares these steps: its operand TA_COPY_EXCLUDED holds Object.assign's sources, and
 * TA_COPY_NEXT_SOURCE the index of the next; each value is written with [[Set]] (Reflect.set, a
 * TypeError when it answers false), not defined. */

/* Whether the key is one of the excluded keys (operand TA_COPY_EXCLUDED): TA_COPY_FAILED with an
 * error set when the list cannot be read. */
typedef enum { TA_COPY_FAILED, TA_COPY_KEPT, TA_COPY_SKIPPED } ta_copy_exclusion;

static ta_copy_exclusion ta_copy_excluded(ta_tinyscript_executor *state, ta_binary64 excluded, ta_binary64 key)
{
    if (ta_tag_kind(excluded.bits) != TA_ARRAY) return TA_COPY_KEPT;
    for (uint32_t i = 0;; ++i) {
        const ta_array *list = ta_array_at(state, ta_unpack_scalar(excluded));
        if (!list || !list->elements.dense || list->elements.size < list->length) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP) ? TA_COPY_KEPT : TA_COPY_FAILED;
        if (i >= list->length) return TA_COPY_KEPT;
        if (!ta_same_value(state, (ta_binary64){.bits = list->elements.values[i]}, key)) return TA_COPY_FAILED;
        if (ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits) return TA_COPY_SKIPPED;
    }
}

static bool ta_copy_assigning(const ta_frame *driver)
{
    return (unsigned)driver->locals[0].number % 256u == TA_DRIVER_ASSIGN;
}

static bool ta_assign_source(ta_tinyscript_executor *state, ta_frame *driver);

/* The next key that is not excluded: its descriptor is requested. Past the last, the target, or
 * Object.assign's next source. */
static bool ta_copy_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    for (;;) { /* Bounded by the excluded keys: every other key makes a request. */
        const ta_array *keys = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_COPY_KEYS]));
        uint32_t index = (uint32_t)driver->locals[TA_COPY_INDEX].number;
        if (!keys || !keys->elements.dense || keys->elements.size < keys->length) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (index >= keys->length) return ta_copy_assigning(driver) ? ta_assign_source(state, driver) : ta_driver_return(state, driver, driver->locals[TA_COPY_TARGET]);
        ta_binary64 key = {.bits = keys->elements.values[index]};
        driver->locals[TA_COPY_INDEX] = (ta_binary64){.number = index + 1};
        ta_copy_exclusion exclusion = ta_copy_assigning(driver) ? TA_COPY_KEPT : ta_copy_excluded(state, driver->locals[TA_COPY_EXCLUDED], key);
        if (exclusion == TA_COPY_FAILED) return false;
        if (exclusion == TA_COPY_SKIPPED) continue;
        driver->locals[TA_COPY_KEY] = key;
        ta_binary64 arguments[] = {driver->locals[TA_COPY_SOURCE], key};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR),
            ta_pack_value(TA_VOID, 0), arguments, 2, TA_COPY_DESCRIBED});
    }
}

/* Object.assign's next source (20.1.2.1): undefined and null are skipped, a primitive is made an
 * object, and its own keys are requested; past the last, the target. */
static bool ta_assign_source(ta_tinyscript_executor *state, ta_frame *driver)
{
    for (;;) { /* Bounded by the sources skipped: every other one makes a request. */
        const ta_array *sources = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_COPY_EXCLUDED]));
        uint32_t next = (uint32_t)driver->locals[TA_COPY_NEXT_SOURCE].number;
        if (!sources || !sources->elements.dense || sources->elements.size < sources->length) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (next >= sources->length) return ta_driver_return(state, driver, driver->locals[TA_COPY_TARGET]);
        ta_binary64 source = {.bits = sources->elements.values[next]};
        driver->locals[TA_COPY_NEXT_SOURCE] = (ta_binary64){.number = next + 1};
        uint8_t kind = ta_tag_kind(source.bits);
        if (kind == TA_VOID || kind == TA_NULL) continue;
        if (!ta_object_type(kind)) {
            if (!ta_box_object(state, source, TA_BOX_TO_OBJECT)) return false;
            source = ta_pop_slot(state);
        }
        driver->locals[TA_COPY_SOURCE] = source;
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_OWNKEYS),
            ta_pack_value(TA_VOID, 0), &driver->locals[TA_COPY_SOURCE], 1, TA_COPY_LISTED});
    }
}

bool ta_copy_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 source = driver->locals[TA_COPY_SOURCE], key = driver->locals[TA_COPY_KEY];
    switch (input->step) {
        case 0:
            if (ta_copy_assigning(driver)) return ta_assign_source(state, driver);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_OWNKEYS),
                ta_pack_value(TA_VOID, 0), &source, 1, TA_COPY_LISTED});
        case TA_COPY_LISTED:
            if (ta_tag_kind(input->value.bits) != TA_ARRAY) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            driver->locals[TA_COPY_KEYS] = input->value;
            driver->locals[TA_COPY_INDEX] = (ta_binary64){.number = 0};
            return ta_copy_next(state, driver);
        case TA_COPY_DESCRIBED: {
            ta_key field = ta_fixed_key(TA_FIELD_ENUMERABLE);
            uint64_t enumerable = 0;
            const ta_record *descriptor = ta_tag_kind(input->value.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(input->value)) : NULL;
            if (!descriptor || !ta_record_own(descriptor, &field, &enumerable) || enumerable != ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_copy_next(state, driver);
            ta_binary64 arguments[] = {source, key};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
                ta_pack_value(TA_VOID, 0), arguments, 2, TA_COPY_READ});
        }
        case TA_COPY_READ: { /* CreateDataProperty on the target, an ordinary object this copy made or a literal's. */
            if (ta_copy_assigning(driver)) {
                ta_binary64 arguments[] = {driver->locals[TA_COPY_TARGET], key, input->value};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET),
                    ta_pack_value(TA_VOID, 0), arguments, 3, TA_COPY_WRITTEN});
            }
            ta_map_pair property = {.value = input->value.bits};
            if (!ta_property_key(state, key, &property.key)) return false;
            const ta_record *existing = ta_record_at(state, ta_unpack_scalar(driver->locals[TA_COPY_TARGET]));
            ta_record *record = existing ? ta_writable_record(state, existing) : NULL;
            if (!record || !ta_record_define(record, &property, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_invalidate_record_fields(state, record);
            return ta_copy_next(state, driver);
        }
        case TA_COPY_WRITTEN: /* Set(target, key, value, true): a TypeError where Reflect.set answers false. */
            if (input->value.bits != ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to a read-only property of the target");
            return ta_copy_next(state, driver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_object_rest(ta_tinyscript_executor *state, const ta_rest_call *call)
{
    const ta_array *list = ta_tag_kind(call->list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(call->list)) : NULL;
    if (!list || !list->elements.dense || list->length == 0 || list->elements.size < list->length) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 source = {.bits = list->elements.values[0]};
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot destructure 'undefined' or 'null'");
    /* The list is the pattern's own: its excluded keys become property keys in place (a number literal's
     * key its string), and the source's place undefined, which no key equals. */
    double ref = ta_unpack_scalar(call->list);
    ta_array *keys = ta_writable_array(state, list, ref);
    if (!keys) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    keys->elements.values[0] = ta_pack_value(TA_VOID, 0).bits;
    uint32_t length = keys->length;
    for (uint32_t i = 1; i < length; ++i) {
        ta_binary64 excluded = {.bits = ta_array_at(state, ref)->elements.values[i]};
        uint8_t type = ta_tag_kind(excluded.bits);
        if (type == TA_STRING || type == TA_SYMBOL) continue;
        if (type != TA_NUMBER) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_value_string(state, excluded)) return false;
        double text = ta_pop(state);
        ta_writable_array(state, ta_array_at(state, ref), ref)->elements.values[i] = ta_pack_value(TA_STRING, text).bits;
    }
    if (!ta_ensure_root(state) || !ta_new_record(state, state->hot.root, NULL)) return false;
    ta_binary64 target = ta_pack_value(TA_RECORD, ta_pop(state));
    state->hot.value_count = call->base;
    if (kind == TA_NAMESPACE || ta_proxy_object(state, source) || ta_needs_own_visits(state, source)) {
        ta_binary64 operands[] = {source, target, call->list};
        return ta_driver_start(state, &(ta_driver_start_spec){TA_DRIVER_COPY, operands, 3, call->truth_result, TA_RETURN_PLAIN});
    }
    /* Reading the source's data properties has no effect, so the copy takes them all and drops the
     * excluded ones from the target, which nothing else has seen. */
    if (!ta_push(state, ta_unpack_scalar(target)) || !ta_push_slot(state, source) || !ta_object_spread(state)) return false;
    ta_pop(state);
    for (uint32_t i = 1; i < length; ++i) {
        ta_binary64 excluded = {.bits = ta_array_at(state, ref)->elements.values[i]};
        if (!ta_delete_property(state, (ta_property_query){target, excluded}, false)) return false;
        ta_pop(state);
    }
    return ta_push_slot(state, call->truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target);
}

unsigned ta_own_group(const ta_key *key, uint32_t op)
{
    if (!key->type || key->private_name || (key->hidden && op <= TA_INTRINSIC_OBJECT_ENTRIES)) return TA_SKIP_KEY;
    if (key->type == TA_SYMBOL) return op == TA_INTRINSIC_OBJECT_SYMBOLS || op == TA_INTRINSIC_REFLECT_KEYS ? TA_SYMBOL_KEY : TA_SKIP_KEY;
    if (op == TA_INTRINSIC_OBJECT_SYMBOLS) return TA_SKIP_KEY;
    double n = key->value;
    if (key->type == TA_NUMBER && n >= 0 && n < UINT32_MAX && (uint32_t)n == n) return TA_INDEX_KEY;
    return TA_TEXT_KEY;
}

/* Data properties have no read effects. Visit only present indices, even
 * when a sparse input has a length of several billion. An array-like
 * record may inherit indices, in which case the nearest owner wins. */
bool ta_concat_item(ta_tinyscript_executor *state)
{
    ta_binary64 item = state->hot.values[--state->hot.value_count];
    double destination = ta_pop(state);
    const ta_array *built = ta_array_at(state, destination);
    uint8_t kind = ta_tag_kind(item.bits);
    const ta_array *array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(item)) : NULL;
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(item)) : NULL;
    if (!built || (kind == TA_ARRAY && !array) || (kind == TA_RECORD && !record))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_key protocol = ta_protocol_key(TA_WELL_KNOWN_ISCONCATSPREADABLE);
    uint64_t flag;
    bool spread = array != NULL;
    if ((array ? ta_array_lookup(state, (ta_array_key){array, &protocol}, &flag) : ta_record_lookup(state, (ta_record_key){record, &protocol}, &flag)) &&
        ta_tag_kind(flag) != TA_VOID) {
        if (!ta_push_slot(state, (ta_binary64){.bits = flag}) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        spread = ta_pop(state) != 0;
    }
    uint64_t base = ((uint64_t)built->concat_high << 32) + built->length;
    const uint64_t max_safe = UINT64_C(9007199254740991);
    uint64_t length = spread ? (array ? array->length : 0u) : 1u;
    if (spread && record) {
        ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
        ta_binary64 value;
        if (ta_record_lookup(state, (ta_record_key){record, &key}, &value.bits)) {
            if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
            double n = ta_pop(state);
            if (n > 0) length = n >= (double)max_safe ? max_safe : (uint64_t)n;
        }
    }
    if (length > max_safe - base)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Concatenated length exceeds the safe integer range");
    uint64_t end = base + length;
    ta_array *out = ta_writable_array(state, built, destination);
    if (!out) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    out->length = (uint32_t)end;
    out->concat_high = (uint32_t)(end >> 32);
    /* Once the final length cannot fit in an Array, the private result can
     * never escape. Later arguments can still throw during length coercion. */
    if (out->concat_high) return ta_push(state, destination);
    if (!spread) {
        ta_map_pair pair = {.key = ta_index_key((double)base), .value = item.bits};
        if (!ta_map_put(&out->elements, &pair, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return ta_push(state, destination);
    }
    bool inherited = false;
    do {
        ta_own_source source = {0};
        if (!ta_own_source_for(state, item, &source)) return ta_own_source_refused(state, item, "Array.prototype.concat of a module namespace object");
        for (uint32_t i = 0; i < source.slots + source.named; ++i) {
            ta_map_pair p;
            if (!ta_own_slot_value(state, (ta_own_position){&source, i}, &p)) return false;
            if (ta_own_group(&p.key, TA_INTRINSIC_REFLECT_KEYS) != TA_INDEX_KEY || p.key.value >= (double)length) continue;
            p.key = ta_index_key((double)base + p.key.value);
            if (inherited && ta_set_has(&out->elements, &p.key)) continue;
            if (!ta_map_put(&out->elements, &p, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        item = ta_parent_ref(state, item);
        while (!(uint32_t)item.bits && ta_tag_kind(item.bits) != TA_NULL) item = ta_parent_ref(state, item);
        inherited = true;
    } while (ta_tag_kind(item.bits) != TA_NULL);
    return ta_push(state, destination);
}

enum { TA_OWN_GROUPS_KEPT = 64 };

static void ta_sift_own_slots(uint64_t *slots, uint32_t count, uint32_t root)
{
    uint64_t value = slots[root];
    while (root < count / 2) {
        uint32_t child = root * 2 + 1;
        if (child + 1 < count && slots[child] < slots[child + 1]) ++child;
        if (value >= slots[child]) break;
        slots[root] = slots[child];
        root = child;
    }
    slots[root] = value;
}

bool ta_order_properties(ta_tinyscript_executor *state, ta_own_listing listing, ta_property_order *order)
{
    const ta_own_source *source = listing.source;
    uint32_t op = listing.op;
    uint32_t counts[4] = {0}, limit = source->named + source->slots;
    /* Each slot's group, from the count to the placing, when the object has few slots. */
    uint8_t groups[TA_OWN_GROUPS_KEPT];
    bool sequential = source->table ? source->table->dense && !source->indices : !source->compact && source->slots != 0;
    /* An ordinary numeric key can follow a string wrapper's virtual prefix. */
    for (uint32_t i = 0; sequential && i < source->named; ++i)
        if (ta_own_group(&source->fixed[i].key, op) == TA_INDEX_KEY) sequential = false;
    if (sequential) {
        counts[op == TA_INTRINSIC_OBJECT_SYMBOLS ? TA_SKIP_KEY : TA_INDEX_KEY] = source->slots;
        for (uint32_t i = 0; i < source->named; ++i)
            ++counts[ta_own_group(&source->fixed[i].key, op)];
    } else {
        for (uint32_t i = 0; i < limit; ++i) {
            unsigned group = ta_own_slot_group(source, i, op);
            if (limit <= TA_OWN_GROUPS_KEPT) groups[i] = (uint8_t)group;
            ++counts[group];
        }
    }
    uint32_t count = limit - counts[TA_SKIP_KEY];
    if (count > ta_arena_room(&state->hot.managed) / sizeof(uint64_t))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t *output = count ? ta_allocate(&state->hot.managed, (size_t)count * sizeof *output, _Alignof(uint64_t)) : NULL;
    if (count && !output) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t next[] = {0, 0, counts[TA_INDEX_KEY], count - counts[TA_SYMBOL_KEY]};
    bool sorted = true;
    bool kept = !sequential && limit <= TA_OWN_GROUPS_KEPT;
    for (uint32_t i = 0; i < (sequential ? source->named : limit); ++i) {
        unsigned group = kept ? groups[i] : ta_own_slot_group(source, i, op);
        if (!group) continue;
        uint64_t rank = i;
        if (group == TA_INDEX_KEY) {
            uint32_t index = 0;
            const ta_key *key = ta_own_slot_key(source, i, &index);
            rank |= (uint64_t)(key ? (uint32_t)key->value : index) << 32;
            if (next[group] && output[next[group] - 1] > rank) sorted = false;
        }
        output[next[group]++] = rank;
    }
    if (!sorted) {
        uint32_t n = counts[TA_INDEX_KEY];
        for (uint32_t i = n / 2; i > 0; --i) ta_sift_own_slots(output, n, i - 1);
        for (uint32_t i = n; i > 1; --i) {
            uint64_t top = output[0]; output[0] = output[i - 1]; output[i - 1] = top;
            ta_sift_own_slots(output, i - 1, 0);
        }
    }
    *order = (ta_property_order){output, count, sequential ? counts[TA_INDEX_KEY] : 0};
    return true;
}

uint32_t ta_ordered_slot(const ta_own_source *source, const ta_property_order *order, uint32_t i)
{
    return i < order->consecutive ? i + source->named : (uint32_t)order->slots[i];
}

ta_map_pair ta_ordered_own_slot(const ta_own_source *source, const ta_property_order *order, uint32_t i)
{
    return ta_own_slot(source, ta_ordered_slot(source, order, i));
}

bool ta_enumerate(ta_tinyscript_executor *state, uint32_t op)
{
    ta_binary64 receiver = state->hot.values[--state->hot.value_count];
    ta_own_source source = {0};
    if (ta_tag_kind(receiver.bits) == TA_VOID || ta_tag_kind(receiver.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot enumerate null or undefined");
    /* Only a prototype's write moves field_epoch, so only a prototype is remembered as keyless. */
    bool keys = op == TA_INTRINSIC_OBJECT_KEYS && ta_tag_kind(receiver.bits) == TA_RECORD;
    ta_property_order order = {0};
    if (!keys || state->hot.keyless.prototype != (uint32_t)receiver.bits || state->hot.keyless.epoch != state->hot.field_epoch) {
        if ((op == TA_INTRINSIC_REFLECT_KEYS && !ta_object_type(ta_tag_kind(receiver.bits))) ||
            !ta_own_source_for(state, receiver, &source)) {
            if (ta_tag_kind(receiver.bits) == TA_NAMESPACE) return ta_module_namespace_keys(state, receiver, op);
            if (ta_proxy_object(state, receiver)) /* Its keys are its ownKeys and getOwnPropertyDescriptor traps' (d-proxy-slice). */
                return ta_unsupported(state, "a for-in or a key listing of a Proxy (its ownKeys and getOwnPropertyDescriptor traps are guest calls)");
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
        if (!ta_order_properties(state, (ta_own_listing){&source, op}, &order)) return false;
        const ta_record *record = keys && !order.count ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
        if (record && record->is_prototype) {
            state->hot.keyless.prototype = (uint32_t)receiver.bits;
            state->hot.keyless.epoch = state->hot.field_epoch;
        }
    }
    ta_array *array = ta_allocate(&state->hot.managed, sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t *output = order.slots;
    uint32_t count = order.count;
    for (uint32_t i = 0; i < count; ++i) {
        ta_map_pair p;
        if (!ta_own_slot_value(state, (ta_own_position){&source, ta_ordered_slot(&source, &order, i)}, &p)) return false;
        if ((op == TA_INTRINSIC_OBJECT_VALUES || op == TA_INTRINSIC_OBJECT_ENTRIES) && ta_tag_kind(p.value) == TA_ACCESSOR)
            return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (op == TA_INTRINSIC_OBJECT_VALUES) { output[i] = p.value; continue; }
        ta_binary64 key = ta_pack_value(p.key.type, p.key.value);
        if (p.key.type == TA_NUMBER) {
            if (!ta_value_string(state, key)) return false;
            key = ta_pack_value(TA_STRING, ta_pop(state));
        }
        if (op == TA_INTRINSIC_OBJECT_ENTRIES) {
            if (!ta_iterator_pair(state, key.bits, p.value)) return false;
            key = ta_pack_value(TA_ARRAY, ta_pop(state));
        }
        output[i] = key.bits;
    }
    *array = (ta_array){.length = count, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count, .values = output}};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
}

bool ta_start_own_driver(ta_tinyscript_executor *state, ta_own_visit visit, uint32_t keys)
{
    if (!state->module->own_value_driver) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_push_slot(state, visit.source) && ta_push(state, visit.destination) && ta_push(state, keys) && ta_push(state, visit.op) &&
        (ta_start_frame(state, &state->module->functions[state->module->own_value_driver - 1]) ||
         ta_runtime_error(state, TA_TINYSCRIPT_LIMIT));
}

bool ta_visit_source_keys(ta_tinyscript_executor *state, ta_own_visit visit)
{
    ta_binary64 source = visit.source;
    uint32_t op = visit.op;
    bool symbols = op == TA_INTRINSIC_OBJECT_SPREAD || op == TA_VISIT_DEFINE || op == TA_VISIT_ASSIGN_KEYS;
    if (!ta_push_slot(state, source) || !ta_enumerate(state, symbols && ta_object_type(ta_tag_kind(source.bits)) ?
            TA_INTRINSIC_REFLECT_KEYS : TA_INTRINSIC_OBJECT_NAMES)) return false;
    return ta_start_own_driver(state, visit, (uint32_t)ta_pop(state));
}

/* The caller's result stays below the void driver frame, already in its
 * required representation. A thrown getter unwinds it with the original call. */
static bool ta_begin_own_visits(ta_tinyscript_executor *state, ta_own_visit visit, ta_binary64 result)
{
    if (!ta_push_slot(state, result)) return false;
    return ta_visit_source_keys(state, visit);
}

bool ta_begin_values(ta_tinyscript_executor *state, ta_binary64 source, ta_values_request request)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    uint32_t id = (uint32_t)ta_pop(state);
    ta_binary64 result = request.result == TA_VALUES_TRUE ? ta_pack_value(TA_BOOLEAN, 1) :
        request.result == TA_VALUES_ARRAY ? ta_pack_value(TA_ARRAY, id) : (ta_binary64){.number = id};
    return ta_begin_own_visits(state, (ta_own_visit){source, request.op, id}, result);
}

/* Staging lives in one private dense array. Row zero roots the target;
 * each following row retains the key, mask and every normalized field. */
bool ta_begin_definitions(ta_tinyscript_executor *state, ta_definitions definitions, ta_binary64 result)
{
    ta_binary64 target = definitions.target, descriptors = definitions.descriptors;
    if (!ta_object_type(ta_tag_kind(target.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Property target must be an object");
    if (ta_tag_kind(descriptors.bits) == TA_VOID || ta_tag_kind(descriptors.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected property descriptors");
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push_slot(state, target) ||
        !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    uint32_t log = (uint32_t)ta_pop(state);
    ta_new_array_at(state, log)->descriptor_log = true;
    return ta_begin_own_visits(state, (ta_own_visit){descriptors, TA_VISIT_DEFINE, log}, result);
}

bool ta_collect_own_value(ta_tinyscript_executor *state)
{
    ta_binary64 value = state->hot.values[--state->hot.value_count], name = state->hot.values[--state->hot.value_count];
    unsigned op = (unsigned)(int32_t)ta_pop(state);
    double id = ta_pop(state);
    if (op == TA_INTRINSIC_OBJECT_SPREAD) {
        const ta_record *target = ta_record_at(state, id);
        ta_map_pair property = {.value = value.bits};
        if (!target || !ta_property_key(state, name, &property.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_record *record = ta_writable_record(state, target);
        if (!record || !ta_record_define(record, &property, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_invalidate_record_fields(state, record);
        return true;
    }
    if (op == TA_INTRINSIC_OBJECT_ENTRIES) {
        if (!ta_iterator_pair(state, name.bits, value.bits)) return false;
        value = ta_pack_value(TA_ARRAY, ta_pop(state));
    } else if (op != TA_INTRINSIC_OBJECT_VALUES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push(state, id) || !ta_push_slot(state, value) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    --state->hot.value_count;
    return true;
}

ta_own_attributes ta_own_attributes_of(const ta_tinyscript_executor *state, ta_key_query query, ta_property_flags *flags)
{
    ta_binary64 receiver = query.receiver;
    const ta_key *key = query.key;
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    const ta_key *stored;
    if (kind == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ref);
        if (!record) return TA_PROPERTY_INVALID;
        stored = ta_own_key(record, key);
        if (stored && ta_immutable_view(record) && ta_numeric_key(key)) { /* An element of an immutable buffer. */
            flags->read_only = flags->permanent = true;
            return TA_PROPERTY_ENUMERABLE;
        }
    } else if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ref);
        if (!array) return TA_PROPERTY_INVALID;
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length"))) {
            flags->permanent = true;
            flags->read_only = array->length_read_only;
            return TA_PROPERTY_HIDDEN;
        }
        if (array->elements.dense) return ta_set_has(&array->elements, key) ? TA_PROPERTY_ENUMERABLE : TA_PROPERTY_ABSENT;
        stored = ta_stored_key(&array->elements, key);
    } else if (kind == TA_STRING) {
        flags->read_only = flags->permanent = true;
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text)) return TA_PROPERTY_INVALID;
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length"))) return TA_PROPERTY_HIDDEN;
        return ta_text_index(text.units, key) ? TA_PROPERTY_ENUMERABLE : TA_PROPERTY_ABSENT;
    } else if (kind == TA_NATIVE || kind == TA_FUNCTION) {
        flags->read_only = true;
        if (!ta_identity_valid(state, kind, ref)) return TA_PROPERTY_INVALID;
        return key->type == TA_STRING && (ta_equals_ascii(key->tail, ta_text("length")) ||
            ta_equals_ascii(key->tail, ta_text("name"))) ? TA_PROPERTY_HIDDEN : TA_PROPERTY_ABSENT;
    } else if (kind == TA_NAMESPACE) {
        return ta_module_namespace_attributes(state, (ta_key_query){receiver, key}, flags);
    } else {
        return TA_PROPERTY_ABSENT;
    }
    if (!stored) return TA_PROPERTY_ABSENT;
    *flags = (ta_property_flags){.read_only = stored->read_only || stored->host_owned,
        .permanent = stored->permanent || stored->host_owned};
    return stored->hidden ? TA_PROPERTY_HIDDEN : TA_PROPERTY_ENUMERABLE;
}

/* A shape is shared by all records with the same insertion history. Promote
 * only the edited record and publish its dictionary after every surviving
 * entry has been copied in its original order. */
bool ta_remove_own_record(ta_tinyscript_executor *state, ta_record *record, const ta_key *key)
{
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        ta_ordered_table table = {.mapped = true};
        for (uint32_t i = 0; i < shape->count; ++i) {
            if (ta_same_property(&shape->keys[i], key)) continue;
            ta_map_pair entry = {.key = shape->keys[i], .value = ta_field_value(record, i)};
            if (!ta_map_put(&table, &entry, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        if (!ta_record_take_table(record, &table, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (record->field_count == TA_RECORD_TABLE) {
        if (ta_map_delete(record->table, key, &state->hot.managed) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else {
        ta_map_pair *pairs = ta_record_pairs(record);
        for (uint32_t i = 0; i < record->field_count; ++i) {
            if (!ta_same_property(&pairs[i].key, key)) continue;
            /* The pair left of two moves inline; its block is garbage. */
            if (record->field_count == TA_INLINE_FIELDS) {
                ta_map_pair kept = pairs[1u - i];
                record->pair = kept;
            }
            --record->field_count;
            break;
        }
    }
    ta_invalidate_record_fields(state, record);
    return true;
}

bool ta_delete_own(ta_tinyscript_executor *state, ta_key_query query, bool *deleted)
{
    ta_binary64 receiver = query.receiver;
    const ta_key *key = query.key;
    if (!ta_function_properties(state, &receiver)) return false;
    ta_property_flags flags = {0};
    ta_own_attributes own = ta_own_attributes_of(state, (ta_key_query){receiver, key}, &flags);
    if (own == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *deleted = own == TA_PROPERTY_ABSENT || !flags.permanent;
    if (own == TA_PROPERTY_ABSENT || !*deleted) return true;
    if (ta_tag_kind(receiver.bits) == TA_RECORD) {
        ta_record *record = ta_writable_record(state, ta_record_at(state, ta_unpack_scalar(receiver)));
        return record ? ta_remove_own_record(state, record, key) : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    if (ta_tag_kind(receiver.bits) == TA_ARRAY) {
        ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(receiver)), ta_unpack_scalar(receiver));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (ta_map_delete(&array->elements, key, &state->hot.managed) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_invalidate_fields(state);
        return true;
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
}

bool ta_delete_property(ta_tinyscript_executor *state, ta_property_query query, bool strict)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits);
    if (kind == TA_NULL || kind == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a property of null or undefined");
    if (ta_proxy_object(state, query.receiver)) return ta_unsupported(state, "a built-in deleting a property of a Proxy (a native calls no guest code)");
    ta_key key;
    bool deleted;
    if (!ta_property_key(state, query.name, &key) || !ta_delete_own(state, (ta_key_query){query.receiver, &key}, &deleted)) return false;
    if (strict && !deleted) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a non-configurable property");
    return ta_push(state, deleted);
}

/* Object.hasOwn coerces its receiver before converting the key. Its two
 * prototype counterparts convert the key first. All three consult the same
 * own descriptor and never walk a prototype chain or iterate sparse arrays. */
bool ta_own_test(ta_tinyscript_executor *state, unsigned method, ta_property_query query)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits);
    bool nullish = kind == TA_NULL || kind == TA_VOID;
    ta_key key;
    if ((!nullish || method != TA_NATIVE_STATIC_OBJECT_HASOWN) && !ta_property_key(state, query.name, &key)) return false;
    if (nullish) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot inspect properties of null or undefined");
    if (!ta_function_properties(state, &query.receiver)) return false;
    ta_own_attributes attributes = ta_own_attributes_of(state, (ta_key_query){query.receiver, &key}, &(ta_property_flags){0});
    if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (attributes == TA_PROPERTY_ENUMERABLE && kind == TA_NAMESPACE &&
        !ta_module_namespace_initialized(state, query.receiver, &key)) return false;
    bool result = method == TA_NATIVE_PROPERTYISENUMERABLE ? attributes == TA_PROPERTY_ENUMERABLE : attributes != TA_PROPERTY_ABSENT;
    return ta_push(state, result);
}
