/* Built-in JSON: parsing into records and arrays, stringifying with replacers and indentation. */
#include "builtin.h"

/* The [[IsRawJSON]] slot takes padding the ordinary object already had. */
typedef struct { ta_record *record; uint32_t regexp; bool error, boxed; } ta_json_ordinary_before;
_Static_assert(sizeof(((ta_object *)0)->value.ordinary) == sizeof(ta_json_ordinary_before),
               "the raw JSON flag must not grow an object");

/* The object behind a value when it is a raw JSON text (JSON.rawJSON), else NULL. */
static const ta_record *ta_json_raw_record(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.raw_json ? object->value.ordinary.record : NULL;
}

static bool ta_json_string_value(ta_tinyscript_executor *state, const ta_json_token *token, ta_binary64 *value)
{
    size_t bytes = token->decoded_bytes;
    if (bytes <= 2) {
        uint8_t unit[2] = {0};
        ta_json_unescape(token, unit);
        double ref = INT32_MIN;
        if (bytes) ref += 1u + unit[0] + ((uint32_t)unit[1] << 8);
        *value = ta_pack_value(TA_STRING, ref);
        return true;
    }
    if (bytes <= 64) {
        uint8_t stack[64];
        ta_json_unescape(token, stack);
        uint32_t offset;
        if (ta_module_literal_find(state, (ta_bytes){stack, bytes}, &offset)) {
            *value = ta_pack_value(TA_STRING, (double)offset);
            return true;
        }
        ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
        uint8_t *units = ta_allocate(ta_heap_arena(state), bytes, 1);
        if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_copy(units, stack, bytes);
        *storage = (ta_buffer){units, bytes, bytes};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)bytes, 0}})) return false;
        *value = ta_pack_value(TA_STRING, ta_pop(state));
        return true;
    }
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = ta_allocate(ta_heap_arena(state), bytes, 1);
    if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_json_unescape(token, units);
    *storage = (ta_buffer){units, bytes, bytes};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)bytes, 0}})) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

typedef struct ta_json_frame {
    struct ta_json_frame *previous;
    ta_binary64 container, key, snapshot;
    bool object;
} ta_json_frame;

static bool ta_json_raw_slice(ta_tinyscript_executor *state, ta_bytes raw, ta_binary64 *value)
{
    if (raw.length <= 2) {
        double ref = INT32_MIN;
        if (raw.length == 2) ref += 1u + raw.data[0] + ((uint32_t)raw.data[1] << 8);
        *value = ta_pack_value(TA_STRING, ref);
        return true;
    }
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = ta_allocate(ta_heap_arena(state), raw.length, 1);
    if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_copy(units, raw.data, raw.length);
    *storage = (ta_buffer){units, raw.length, raw.length};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)raw.length, 0}})) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

static bool ta_json_snap_pair(ta_tinyscript_executor *state, const ta_binary64 pair[2], ta_binary64 *out)
{
    if (!ta_array_from_arguments(state, (ta_native_arguments){pair, 2}, false)) return false;
    *out = ta_pop_slot(state);
    return true;
}

/* The reader and the token it read last. */
typedef struct { ta_json_reader *reader; ta_json_token *token; } ta_json_cursor;

static bool ta_json_member(ta_tinyscript_executor *state, ta_json_frame *frame, ta_json_cursor cursor)
{
    ta_json_reader *reader = cursor.reader;
    ta_json_token *token = cursor.token;
    if (!frame->object) return true;
    if (token->kind != TA_JSON_TEXT) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
    if (!ta_json_string_value(state, token, &frame->key)) return false;
    if (ta_json_next(reader).kind != TA_JSON_COLON) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
    *token = ta_json_next(reader);
    return true;
}

/* JSON containers are built directly in the guest heap. Frames are reused
 * across siblings, so scratch space depends on nesting depth. When snapshot
 * is non-NULL, builds a parallel parse-node tree ([original, payload]) for
 * JSON.parse reviver context.source (25.5.1.1). */
static bool ta_parse_json_with(ta_tinyscript_executor *state, ta_binary64 *snapshot)
{
    ta_binary64 reviver = ta_pop_slot(state), source = ta_pop_slot(state);
    if (ta_tag_kind(source.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, source)) return false;
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_json_reader reader = {text.units, 0};
    ta_json_token token = ta_json_next(&reader);
    ta_json_frame local_frames[16];
    uint32_t local_used = 0;
    ta_json_frame *frame = NULL, *spare = NULL;
    ta_binary64 value, snap = ta_pack_value(TA_VOID, 0);
    for (;;) {
        switch (token.kind) {
            case TA_JSON_TEXT:
                if (!ta_json_string_value(state, &token, &value)) return false;
                if (snapshot) {
                    ta_binary64 raw_str;
                    if (!ta_json_raw_slice(state, (ta_bytes){token.text.data - 2, token.text.length + 4}, &raw_str) ||
                        !ta_json_snap_pair(state, (const ta_binary64[2]){value, raw_str}, &snap)) return false;
                }
                break;
            case TA_JSON_NUMBER:
                if (!ta_parse_number(token.text, TA_NUMBER_STRING, &value.number)) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
                if (snapshot) {
                    ta_binary64 raw_str;
                    if (!ta_json_raw_slice(state, token.text, &raw_str) ||
                        !ta_json_snap_pair(state, (const ta_binary64[2]){value, raw_str}, &snap)) return false;
                }
                break;
            case TA_JSON_TRUE: case TA_JSON_FALSE:
                value = ta_pack_value(TA_BOOLEAN, token.kind == TA_JSON_TRUE);
                if (snapshot) {
                    if (!ta_ascii_value(state, ta_text(token.kind == TA_JSON_TRUE ? "true" : "false")) ||
                        !ta_json_snap_pair(state, (const ta_binary64[2]){value, ta_pop_slot(state)}, &snap)) return false;
                }
                break;
            case TA_JSON_NULL:
                value = ta_pack_value(TA_NULL, 0);
                if (snapshot) {
                    if (!ta_ascii_value(state, ta_text("null")) ||
                        !ta_json_snap_pair(state, (const ta_binary64[2]){value, ta_pop_slot(state)}, &snap)) return false;
                }
                break;
            case TA_JSON_OBJECT: case TA_JSON_ARRAY: {
                bool object = token.kind == TA_JSON_OBJECT;
                if (object ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_LITERAL) :
                             !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
                value = ta_pack_value(object ? TA_RECORD : TA_ARRAY, ta_pop(state));
                ta_binary64 children = ta_pack_value(TA_VOID, 0);
                if (snapshot) {
                    if (object ? !ta_new_record(state, NULL, NULL) : !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
                    children = ta_pack_value(object ? TA_RECORD : TA_ARRAY, ta_pop(state));
                }
                token = ta_json_next(&reader);
                if (token.kind == (object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY)) {
                    if (snapshot && !ta_json_snap_pair(state, (const ta_binary64[2]){value, children}, &snap)) return false;
                    break;
                }
                ta_json_frame *next = spare;
                if (next) spare = next->previous;
                else if (local_used < sizeof local_frames / sizeof local_frames[0]) next = &local_frames[local_used++];
                else next = ta_allocate(ta_heap_arena(state), sizeof *next, _Alignof(ta_json_frame));
                if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                *next = (ta_json_frame){.previous = frame, .container = value, .snapshot = children, .object = object};
                frame = next;
                if (!ta_json_member(state, frame, (ta_json_cursor){&reader, &token})) return false;
                continue;
            }
            default: return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
        }
        while (frame) {
            double ref = ta_unpack_scalar(frame->container);
            if (frame->object) {
                ta_map_pair pair = {.value = value.bits};
                if (!ta_property_key(state, frame->key, &pair.key)) return false;
                if (!ta_put_data_field(state, ta_new_record_at(state, ref), &pair)) return false;
                if (snapshot) {
                    ta_map_pair spair = {.key = pair.key, .value = snap.bits};
                    if (!ta_put_data_field(state, ta_new_record_at(state, ta_unpack_scalar(frame->snapshot)), &spair)) return false;
                }
            } else {
                ta_array *array = ta_new_array_at(state, ref);
                if (array->length == UINT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                uint32_t index = array->length;
                ta_map_pair pair = {.key = ta_index_key(index), .value = value.bits};
                if (!ta_array_put(state, array, &pair)) return false;
                ++array->length;
                if (snapshot) {
                    ta_array *sarr = ta_new_array_at(state, ta_unpack_scalar(frame->snapshot));
                    ta_map_pair spair = {.key = ta_index_key(index), .value = snap.bits};
                    if (!ta_array_put(state, sarr, &spair)) return false;
                    ++sarr->length;
                }
            }
            token = ta_json_next(&reader);
            if (token.kind == TA_JSON_COMMA) {
                token = ta_json_next(&reader);
                if (!ta_json_member(state, frame, (ta_json_cursor){&reader, &token})) return false;
                break;
            }
            if (token.kind != (frame->object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY))
                return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
            value = frame->container;
            if (snapshot && !ta_json_snap_pair(state, (const ta_binary64[2]){value, frame->snapshot}, &snap)) return false;
            ta_json_frame *finished = frame;
            frame = finished->previous;
            finished->previous = spare;
            spare = finished;
        }
        if (!frame) {
            if (ta_json_next(&reader).kind != TA_JSON_END) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
            uint8_t kind = ta_tag_kind(reviver.bits);
            if (kind == TA_FUNCTION || kind == TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            if (snapshot) *snapshot = snap;
            return ta_push_slot(state, value);
        }
    }
}

bool ta_parse_json(ta_tinyscript_executor *state)
{
    return ta_parse_json_with(state, NULL);
}

bool ta_parse_json_source(ta_tinyscript_executor *state, ta_binary64 *snapshot)
{
    return ta_parse_json_with(state, snapshot);
}

typedef struct ta_json_container {
    struct ta_json_container *previous;
    const ta_array *array;
    const ta_record *record;
    ta_json_object_members *members;
    uint32_t handle, index, length;
    bool wrote, fast_shaped, fast_inline, on_stack;
} ta_json_container;

static bool ta_json_omitted(uint8_t kind)
{
    return kind == TA_VOID || kind == TA_FUNCTION || kind == TA_NATIVE || kind == TA_SYMBOL;
}

static bool ta_json_indent(ta_json_output *out, ta_bytes gap, uint32_t depth)
{
    if (!gap.length) return true;
    if (!ta_json_ascii(out, ta_text("\n"))) return false;
    for (uint32_t i = 0; i < depth; ++i)
        if (!ta_json_units(out, gap)) return false;
    return true;
}

/* What a step of the serializer did: failed (the error is set), finished, or met guest code it must
 * not call (d-json-guest). */
typedef enum { TA_JSON_FAILED, TA_JSON_DONE, TA_JSON_GUEST } ta_json_step;

/* JSON.stringify never returns null: the compiled call reads a null of payload 1, which no guest value
 * is, as "run the visitor's JSON.stringify mode from the start", so a replaced JSON.stringify's null
 * stays its answer (d-patched-builtins). The serializer returns it before calling anything, so nothing
 * it did is observable (d-json-guest). */
static bool ta_json_guest(ta_tinyscript_executor *state)
{
    return ta_push_slot(state, ta_pack_value(TA_NULL, 1));
}

/* An array replacer's property list, for every object: read here only from a dense array, by index
 * from 0 to its length, each a string or a number named, a hole or another primitive skipped. A
 * sparse array (its holes read through the prototype, a non-enumerable or accessor element), an
 * object element (a Number or String object's ToString can call its toString) and an accessor are
 * the driver's, which reads each element by Get. */
static ta_json_step ta_json_property_list(ta_tinyscript_executor *state, ta_binary64 replacer, ta_ordered_table *keys)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(replacer));
    if (!array) {
        ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return TA_JSON_FAILED;
    }
    if (!array->elements.dense || array->length > array->elements.size) return TA_JSON_GUEST;
    for (uint32_t i = 0; i < array->length; ++i) {
        ta_binary64 item = {.bits = array->elements.values[i]};
        uint8_t kind = ta_tag_kind(item.bits);
        if (ta_object_type(kind) || kind == TA_ACCESSOR) return TA_JSON_GUEST;
        if (kind != TA_NUMBER && kind != TA_STRING) continue;
        ta_key key;
        if (!ta_property_key(state, item, &key)) return TA_JSON_FAILED;
        if (!ta_set_add(keys, &key, ta_heap_arena(state))) {
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return TA_JSON_FAILED;
        }
    }
    return TA_JSON_DONE;
}

static size_t ta_json_format_int32(int32_t integer, uint8_t *digits)
{
    uint8_t reversed[12];
    size_t count = 0;
    uint32_t magnitude = integer < 0 ? (uint32_t)(-(int64_t)integer) : (uint32_t)integer;
    do { reversed[count++] = (uint8_t)('0' + (magnitude % 10u)); magnitude /= 10u; } while (magnitude != 0u);
    size_t length = 0;
    if (integer < 0) digits[length++] = '-';
    while (count > 0u) digits[length++] = reversed[--count];
    return length;
}

static bool ta_json_primitive(ta_tinyscript_executor *state, ta_json_output *out, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    bool ok;
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(value), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ok = ta_json_quote(out, text.units);
    } else if (kind == TA_NUMBER && (value.bits >> 52 & 0x7ffu) != 0x7ffu) {
        double number = value.number;
        if (number >= -2147483648.0 && number <= 2147483647.0 && (double)(int32_t)number == number) {
            uint8_t digits[16];
            size_t length = ta_json_format_int32((int32_t)number, digits);
            ok = ta_json_ascii(out, (ta_bytes){digits, length});
        } else {
            uint8_t digits[32];
            size_t length = ta_number_ascii(number, digits);
            ok = ta_json_ascii(out, (ta_bytes){digits, length});
        }
    } else if (kind == TA_BOOLEAN) {
        ok = ta_json_ascii(out, ta_text(ta_unpack_scalar(value) != 0 ? "true" : "false"));
    } else if (kind == TA_NULL || kind == TA_NUMBER || ta_json_omitted(kind)) {
        ok = ta_json_ascii(out, ta_text("null"));
    } else if (kind == TA_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a BigInt to JSON");
    else return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ok || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

typedef struct {
    ta_key hook;
    bool root_has_tojson;
    bool root_plain;
} ta_json_guest_cache;

static ta_json_guest_cache ta_json_init_guest_cache(const ta_tinyscript_executor *state)
{
    static const uint8_t name[] = "t\0o\0J\0S\0O\0N";
    ta_json_guest_cache cache = {.hook = {.type = TA_STRING, .tail = {name, sizeof name}}};
    cache.hook.hash = ta_key_hash_compute(&cache.hook);
    const ta_record *root = ta_object_prototype(state);
    if (!root) {
        cache.root_plain = true;
        cache.root_has_tojson = false;
    } else if (ta_tag_kind(root->prototype.bits) == TA_NULL) {
        uint64_t ignored = 0;
        cache.root_plain = true;
        cache.root_has_tojson = ta_record_own(root, &cache.hook, &ignored);
    }
    return cache;
}

/* SerializeJSONProperty's first steps (25.5.2.2): a value that is an object or a BigInt is the
 * guest's when its toJSON, own or inherited, is callable or an accessor. An object of a kind whose
 * properties this serializer does not read is the guest's too. */
static bool ta_json_needs_guest(const ta_tinyscript_executor *state, ta_binary64 value, const ta_json_guest_cache *cache)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_ACCESSOR || kind == TA_BIGINT) return true;
    if (!ta_object_type(kind)) return false;
    if (kind != TA_RECORD && kind != TA_ARRAY && kind != TA_FUNCTION && kind != TA_NATIVE) return true;
    if (kind == TA_FUNCTION && ta_proxy_object(state, value)) return true; /* A callable Proxy's toJSON is its get trap's. */
    if (kind == TA_RECORD && cache->root_plain && !cache->root_has_tojson) {
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(value));
        if (record != NULL) {
            const ta_record *root = ta_object_prototype(state);
            bool plain_proto = ta_tag_kind(record->prototype.bits) == TA_NULL ||
                record->prototype.bits == ta_pack_value(TA_RECORD, 0).bits ||
                (root != NULL && record->prototype.bits == ta_record_ref(root).bits);
            if (plain_proto) {
                uint64_t method = ta_tag_prefix(TA_VOID);
                if (!ta_record_own(record, &cache->hook, &method)) return false;
                return ta_callable((ta_binary64){.bits = method}) || ta_tag_kind(method) == TA_ACCESSOR;
            }
        }
    }
    uint64_t method = ta_tag_prefix(TA_VOID);
    if (!ta_chain_lookup(state, (ta_key_query){value, &cache->hook}, &method)) return false;
    return ta_callable((ta_binary64){.bits = method}) || ta_tag_kind(method) == TA_ACCESSOR;
}

/* A value to serialize and the replacer's property list (NULL: its own keys). */
typedef struct { ta_binary64 value; const ta_ordered_table *keys; } ta_json_source;

static bool ta_json_open_container(ta_tinyscript_executor *state, ta_json_container *frame, ta_json_source source)
{
    ta_binary64 value = source.value;
    const ta_ordered_table *keys = source.keys;
    double ref = ta_unpack_scalar(value);
    if (ta_tag_kind(value.bits) == TA_ARRAY) {
        frame->array = ta_array_at(state, ref);
        if (!frame->array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        frame->length = frame->array->length;
        if (frame->length > ta_arena_room(ta_heap_arena(state)) / 2 + 1)
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else {
        frame->record = ta_tag_kind(value.bits) == TA_RECORD ? ta_record_at(state, ref) : NULL;
        if (!keys && frame->record != NULL && frame->record->indices == TA_INDICES_NONE) {
            if (frame->record->field_count == TA_RECORD_SHAPED) {
                const ta_record_shape *shape = frame->record->compact.shape;
                bool simple = true;
                for (uint32_t i = 0; i < shape->count; ++i) {
                    const ta_key *k = &shape->keys[i];
                    if (k->type != TA_STRING || k->hidden || k->private_name) { simple = false; break; }
                }
                if (simple) {
                    frame->fast_shaped = true;
                    frame->length = shape->count;
                    frame->handle = ta_handle_index(state, ref);
                    return frame->handle != 0 || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                }
            } else if (frame->record->field_count < TA_RECORD_TABLE) {
                bool simple = true;
                for (uint32_t i = 0; i < frame->record->field_count; ++i) {
                    const ta_key *k = &ta_record_pairs(frame->record)[i].key;
                    if (k->type != TA_STRING || k->hidden || k->private_name) { simple = false; break; }
                }
                if (simple) {
                    frame->fast_inline = true;
                    frame->length = frame->record->field_count;
                    frame->handle = ta_handle_index(state, ref);
                    return frame->handle != 0 || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                }
            }
        }
        if (!frame->members) frame->members = ta_allocate(ta_heap_arena(state), sizeof *frame->members, _Alignof(ta_json_object_members));
        if (!frame->members) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *frame->members = (ta_json_object_members){0};
        if (!ta_own_source_for(state, value, &frame->members->own)) return ta_own_source_refused(state, value, "JSON.stringify of a module namespace object");
        if (keys) frame->length = keys->size;
        else {
            if (!ta_order_properties(state, (ta_own_listing){&frame->members->own, TA_INTRINSIC_OBJECT_KEYS}, &frame->members->order)) return false;
            frame->length = frame->members->order.count;
        }
    }
    frame->handle = ta_handle_index(state, ref);
    if (!frame->handle) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return true;
}

/* The replacer's property list (NULL: the frame's own keys), the member's index in it, and where its
 * key and value go. */
typedef struct { const ta_ordered_table *keys; uint32_t index; ta_map_pair *member; } ta_json_position;

/* A member's key and value; false when making the value (a BigInt typed array's element) failed. */
static bool ta_json_select(ta_tinyscript_executor *state, const ta_json_container *frame, ta_json_position position)
{
    const ta_ordered_table *keys = position.keys;
    uint32_t i = position.index;
    if (frame->fast_shaped) {
        *position.member = (ta_map_pair){.key = frame->record->compact.shape->keys[i], .value = ta_field_value(frame->record, i)};
        return true;
    }
    if (frame->fast_inline) {
        *position.member = ta_record_pairs(frame->record)[i];
        return true;
    }
    const ta_own_source *own = &frame->members->own;
    if (!keys) return ta_own_slot_value(state, (ta_own_position){own, ta_ordered_slot(own, &frame->members->order, i)}, position.member);
    ta_map_pair p = {.key = keys->entries[i].key, .value = ta_tag_prefix(TA_VOID)};
    if (frame->record && ta_typed_indices(frame->record) && ta_numeric_key(&p.key)) {
        if (!ta_typed_get(state, (ta_typed_element){frame->record, &p.key}, &p.value)) return false;
    } else if (frame->record) {
        ta_record_lookup(state, (ta_record_key){frame->record, &p.key}, &p.value);
        if (p.value == ta_tag_prefix(0)) p.value = frame->record->prototype.bits;
    } else {
        for (uint32_t j = 0; j < frame->members->own.named; ++j) {
            ta_map_pair field = frame->members->own.fixed[j];
            unsigned name = (unsigned)(field.key.value - (double)TA_FIELD_LENGTH);
            if (p.key.type == TA_STRING && name < sizeof ta_field_names / sizeof ta_field_names[0] &&
                ta_equal(p.key.tail, (ta_bytes){ta_field_names[name].units, ta_field_names[name].length})) {
                p.value = field.value;
                break;
            }
        }
    }
    *position.member = p;
    return true;
}

static bool ta_json_key_text(ta_tinyscript_executor *state, ta_json_output *out, const ta_key *key)
{
    if (key->type == TA_NUMBER) {
        uint8_t digits[32];
        size_t n = ta_number_ascii(key->value, digits);
        if (ta_json_ascii(out, ta_text("\"")) && ta_json_ascii(out, (ta_bytes){digits, n}) &&
            ta_json_ascii(out, ta_text("\""))) return true;
    } else {
        ta_string_view text;
        if (!ta_string_view_at(state, key->value, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (ta_json_quote(out, text.units)) return true;
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

bool ta_stringify_json(ta_tinyscript_executor *state)
{
    ta_binary64 space = ta_pop_slot(state), replacer = ta_pop_slot(state);
    ta_binary64 value = ta_pop_slot(state);
    uint8_t replace_kind = ta_tag_kind(replacer.bits);
    /* A replacer function, a proxy replacer (IsArray, Get by its traps) and a Number or String object
     * as the space (ToNumber or ToString can call its method) are the driver's. */
    const ta_binary64 *boxed_space = ta_boxed_primitive(state, space);
    uint8_t space_kind = boxed_space ? ta_tag_kind(boxed_space->bits) : TA_VOID;
    if (replace_kind == TA_FUNCTION || replace_kind == TA_NATIVE || ta_proxy_object(state, replacer) ||
        space_kind == TA_NUMBER || space_kind == TA_STRING) return ta_json_guest(state);
    ta_ordered_table list = {0};
    const ta_ordered_table *keys = replace_kind == TA_ARRAY ? &list : NULL;
    if (keys) {
        ta_json_step step = ta_json_property_list(state, replacer, &list);
        if (step != TA_JSON_DONE) return step == TA_JSON_GUEST ? ta_json_guest(state) : false;
    }
    ta_json_guest_cache guest_cache = ta_json_init_guest_cache(state);
    if (ta_json_needs_guest(state, value, &guest_cache)) return ta_json_guest(state);
    if (ta_json_omitted(ta_tag_kind(value.bits))) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    static const uint8_t spaces[] = " \0 \0 \0 \0 \0 \0 \0 \0 \0 ";
    ta_string_view indent = {0};
    if (ta_tag_kind(space.bits) == TA_NUMBER) {
        double n = space.number;
        indent.units = (ta_bytes){spaces, !(n > 0) ? 0u : (n >= 10 ? 10u : (size_t)n) * 2};
    } else if (ta_tag_kind(space.bits) == TA_STRING) {
        if (!ta_string_view_at(state, ta_unpack_scalar(space), &indent)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (indent.units.length > 20) indent.units.length = 20;
    }
    enum { TA_JSON_STACK_DEPTH = 16 };
    ta_json_container stack_frames[TA_JSON_STACK_DEPTH];
    uint32_t active_stack[TA_JSON_STACK_DEPTH];
    ta_json_output out = {.arena = ta_heap_arena(state)};
    ta_json_container *frame = NULL, *spare = NULL;
    uint32_t depth = 0;
    uint8_t *active = NULL;
    size_t active_bytes = 0;
    for (;;) {
        if (depth && ta_json_needs_guest(state, value, &guest_cache)) return ta_json_guest(state);
        const ta_binary64 *boxed = ta_boxed_primitive(state, value);
        /* A Number or String object converts by ToNumber or ToString (25.5.2.2 step 4), whose
         * valueOf or toString may be the program's: the serializer in bytecode calls it. */
        if (boxed && (ta_tag_kind(boxed->bits) == TA_NUMBER || ta_tag_kind(boxed->bits) == TA_STRING) && ta_text_guest(state, value))
            return ta_json_guest(state);
        if (boxed && ta_tag_kind(boxed->bits) == TA_NUMBER) {
            double n;
            if (!ta_require_number(state, value, &n)) return false;
            value = ta_pack_value(TA_NUMBER, n);
        } else if (boxed && ta_tag_kind(boxed->bits) == TA_STRING) {
            if (!ta_value_string(state, value)) return false;
            value = ta_pack_value(TA_STRING, ta_pop(state));
        } else if (boxed && (ta_tag_kind(boxed->bits) == TA_BOOLEAN || ta_tag_kind(boxed->bits) == TA_BIGINT)) value = *boxed;
        uint8_t kind = ta_tag_kind(value.bits);
        const ta_record *raw = kind == TA_RECORD ? ta_json_raw_record(state, value) : NULL;
        if (raw) {
            ta_key name = ta_native_key(TA_NATIVE_STATIC_JSON_RAWJSON);
            uint64_t text = 0;
            ta_string_view units;
            if (!ta_record_own(raw, &name, &text) || ta_tag_kind(text) != TA_STRING ||
                !ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = text}), &units))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_json_units(&out, units.units)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (ta_object_type(kind) && !ta_json_omitted(kind)) {
            ta_json_container *next;
            ta_json_object_members *members = NULL;
            bool on_stack = depth < TA_JSON_STACK_DEPTH;
            if (on_stack) {
                next = &stack_frames[depth];
            } else {
                next = spare;
                members = next ? next->members : NULL;
                if (next) spare = next->previous;
                else next = ta_allocate(ta_heap_arena(state), sizeof *next, _Alignof(ta_json_container));
                if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            }
            *next = (ta_json_container){.previous = frame, .members = members, .on_stack = on_stack};
            if (!ta_json_open_container(state, next, (ta_json_source){value, keys})) return false;
            if (!active && depth < TA_JSON_STACK_DEPTH) {
                for (uint32_t j = 0; j < depth; ++j)
                    if (active_stack[j] == next->handle)
                        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a circular structure");
                active_stack[depth] = next->handle;
            } else {
                if (!active) {
                    active_bytes = (size_t)ta_handle_bound(state) / 8 + 1;
                    active = ta_allocate(ta_heap_arena(state), active_bytes, 1);
                    if (!active) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                    ta_zero(active, active_bytes);
                    for (uint32_t j = 0; j < depth; ++j) {
                        if (active_stack[j] / 8 >= active_bytes) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                        active[active_stack[j] / 8] |= (uint8_t)(1u << (active_stack[j] % 8));
                    }
                }
                if (next->handle / 8 >= active_bytes) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                uint8_t bit = (uint8_t)(1u << (next->handle % 8));
                if (active[next->handle / 8] & bit) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a circular structure");
                active[next->handle / 8] |= bit;
            }
            frame = next;
            ++depth;
            if (!ta_json_ascii(&out, ta_text(frame->array ? "[" : "{"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (!ta_json_primitive(state, &out, value)) return false;
        while (frame) {
            if (frame->index == frame->length) {
                --depth;
                if ((frame->wrote && !ta_json_indent(&out, indent.units, depth)) ||
                    !ta_json_ascii(&out, ta_text(frame->array ? "]" : "}"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                if (active) active[frame->handle / 8] &= (uint8_t)~(1u << (frame->handle % 8));
                ta_json_container *finished = frame;
                frame = frame->previous;
                if (!finished->on_stack) {
                    finished->previous = spare;
                    spare = finished;
                }
                continue;
            }
            uint32_t i = frame->index++;
            ta_map_pair field = {0};
            if (frame->array) value.bits = ta_array_element(state, frame->array, i);
            else {
                if (!ta_json_select(state, frame, (ta_json_position){keys, i, &field})) return false;
                value.bits = field.value;
                /* A function's toJSON runs before it is skipped (25.5.2.2 step 2): the loop's top takes it to bytecode. */
                if (ta_json_omitted(ta_tag_kind(value.bits)) && !ta_json_needs_guest(state, value, &guest_cache)) continue;
            }
            if ((frame->wrote && !ta_json_ascii(&out, ta_text(","))) || !ta_json_indent(&out, indent.units, depth))
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            frame->wrote = true;
            if (!frame->array) {
                if (!ta_json_key_text(state, &out, &field.key)) return false;
                if (!ta_json_ascii(&out, ta_text(indent.units.length ? ": " : ":"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            }
            break;
        }
        if (!frame) break;
    }
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = out.text;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

bool ta_bc_json_stringify(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *result)
{
    ta_hot_state *hot = ta_hot(state);
    if (hot->managed.capacity - hot->managed.used < 2048u) return false;
    ta_json_guest_cache guest_cache = ta_json_init_guest_cache(state);
    if (ta_json_needs_guest(state, value, &guest_cache)) return false;
    if (ta_json_omitted(ta_tag_kind(value.bits))) {
        *result = ta_pack_value(TA_VOID, 0);
        return true;
    }
    enum { TA_JSON_FAST_DEPTH = 16 };
    ta_json_container stack_frames[TA_JSON_FAST_DEPTH];
    uint32_t active_stack[TA_JSON_FAST_DEPTH];
    ta_json_output out = {.arena = &hot->managed};
    ta_json_container *frame = NULL;
    uint32_t depth = 0;
    for (;;) {
        if (depth && ta_json_needs_guest(state, value, &guest_cache)) return false;
        if (ta_boxed_primitive(state, value) != NULL) return false;
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_BIGINT) return false;
        if (kind == TA_RECORD && ta_json_raw_record(state, value) != NULL) return false;
        if (ta_object_type(kind) && !ta_json_omitted(kind)) {
            if (depth >= TA_JSON_FAST_DEPTH) return false;
            if (kind == TA_RECORD) {
                const ta_record *record = ta_record_at(state, ta_unpack_scalar(value));
                if (!record || record->field_count == TA_RECORD_TABLE || ta_typed_indices(record)) return false;
                uint32_t handle = record->identity;
                for (uint32_t j = 0; j < depth; ++j)
                    if (active_stack[j] == handle) return false;
                active_stack[depth] = handle;
                ta_json_container *next = &stack_frames[depth];
                *next = (ta_json_container){
                    .previous = frame, .handle = handle, .record = record, .on_stack = true,
                    .length = record->field_count == TA_RECORD_SHAPED ? record->compact.shape->count : record->field_count,
                };
                frame = next;
            } else if (kind == TA_ARRAY) {
                const ta_array *array = ta_array_at(state, ta_unpack_scalar(value));
                if (!array) return false;
                uint32_t handle = (uint32_t)ta_unpack_scalar(value);
                for (uint32_t j = 0; j < depth; ++j)
                    if (active_stack[j] == handle) return false;
                active_stack[depth] = handle;
                ta_json_container *next = &stack_frames[depth];
                *next = (ta_json_container){
                    .previous = frame, .handle = handle, .array = array, .length = array->length, .on_stack = true,
                };
                frame = next;
            } else {
                return false;
            }
            ++depth;
            if (hot->managed.capacity - hot->managed.used < 512u ||
                !ta_json_ascii(&out, ta_text(frame->array ? "[" : "{"))) return false;
        } else {
            if (hot->managed.capacity - hot->managed.used < 512u) return false;
            if (kind == TA_STRING) {
                ta_string_view text;
                if (!ta_string_view_at(state, ta_unpack_scalar(value), &text)) return false;
                if (hot->managed.capacity - hot->managed.used < text.units.length * 3u + 512u) return false;
                if (!ta_json_quote(&out, text.units)) return false;
            } else if (kind == TA_NUMBER) {
                if ((value.bits >> 52 & 0x7ffu) == 0x7ffu) {
                    if (!ta_json_ascii(&out, ta_text("null"))) return false;
                } else {
                    double number = value.number;
                    uint8_t digits[32];
                    size_t count = (number >= -2147483648.0 && number <= 2147483647.0 && (double)(int32_t)number == number)
                        ? ta_json_format_int32((int32_t)number, digits)
                        : ta_number_ascii(number, digits);
                    if (!ta_json_ascii(&out, (ta_bytes){digits, count})) return false;
                }
            } else if (kind == TA_BOOLEAN) {
                if (!ta_json_ascii(&out, value.bits == ta_pack_value(TA_BOOLEAN, 1).bits ? ta_text("true") : ta_text("false")))
                    return false;
            } else {
                if (!ta_json_ascii(&out, ta_text("null"))) return false;
            }
        }
        while (frame) {
            if (frame->index == frame->length) {
                --depth;
                if (hot->managed.capacity - hot->managed.used < 512u ||
                    !ta_json_ascii(&out, ta_text(frame->array ? "]" : "}"))) return false;
                frame = frame->previous;
                continue;
            }
            uint32_t i = frame->index++;
            ta_map_pair field = {0};
            if (frame->array) {
                value.bits = ta_array_element(state, frame->array, i);
            } else {
                const ta_record *record = frame->record;
                if (record->field_count == TA_RECORD_SHAPED) {
                    const ta_key *key = &record->compact.shape->keys[i];
                    if (key->type == TA_NUMBER) return false;
                    if (key->type != TA_STRING || key->hidden) continue;
                    field.key = *key;
                    field.value = ta_field_value(record, i);
                } else {
                    field = ta_record_pairs(record)[i];
                    if (field.key.type == TA_NUMBER) return false;
                    if (field.key.type != TA_STRING || field.key.hidden) continue;
                }
                value.bits = field.value;
                if (ta_json_omitted(ta_tag_kind(value.bits)) && !ta_json_needs_guest(state, value, &guest_cache)) continue;
            }
            if (hot->managed.capacity - hot->managed.used < 512u) return false;
            if (frame->wrote && !ta_json_ascii(&out, ta_text(","))) return false;
            frame->wrote = true;
            if (!frame->array) {
                ta_string_view key_text;
                if (!ta_string_view_at(state, field.key.value, &key_text)) return false;
                if (hot->managed.capacity - hot->managed.used < key_text.units.length * 3u + 512u) return false;
                if (!ta_json_quote(&out, key_text.units) || !ta_json_ascii(&out, ta_text(":"))) return false;
            }
            break;
        }
        if (!frame) break;
    }
    if (hot->managed.capacity - hot->managed.used < sizeof(ta_buffer) + sizeof(ta_object) + 64u) return false;
    ta_buffer *storage = ta_allocate(&hot->managed, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return false;
    *storage = out.text;
    uint32_t id = hot->free_head;
    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
    else { hot->managed.capacity -= sizeof(ta_object); id = ++hot->object_count; }
    hot->objects[-(ptrdiff_t)id] = (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}};
    *result = ta_pack_value(TA_STRING, -(double)id);
    return true;
}

/* JSON.rawJSON (25.5.3) and JSON.isRawJSON (25.5.2). A raw JSON object is a frozen object of
 * null prototype whose one property, rawJSON, is the text JSON.stringify writes for it. */
bool ta_json_raw(ta_tinyscript_executor *state, uint32_t id, ta_binary64 argument)
{
    if (id == TA_NATIVE_STATIC_JSON_ISRAWJSON)
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_json_raw_record(state, argument) != NULL));
    if (ta_tag_kind(argument.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, argument)) return false;
    ta_binary64 text = ta_pack_value(TA_STRING, ta_pop(state));
    ta_string_view units;
    if (!ta_string_view_at(state, ta_unpack_scalar(text), &units)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t count = units.units.length / 2;
    uint16_t first = count ? (uint16_t)(units.units.data[0] | units.units.data[1] << 8) : 0;
    uint16_t last = count ? (uint16_t)(units.units.data[2 * count - 2] | units.units.data[2 * count - 1] << 8) : 0;
    if (!count || first == '\t' || first == '\n' || first == '\r' || first == ' ' ||
        last == '\t' || last == '\n' || last == '\r' || last == ' ' || first == '{' || first == '[')
        return ta_language_error(state, TA_ERROR_SYNTAXERROR, "JSON.rawJSON: the text is not a JSON primitive");
    if (!ta_push_slot(state, text) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) || !ta_parse_json(state)) return false;
    ta_drop(state, 1);
    if (!ta_new_record(state, NULL, NULL)) return false;
    double handle = ta_pop(state);
    ta_record *record = ta_new_record_at(state, handle);
    ta_map_pair field = {.key = ta_native_key(TA_NATIVE_STATIC_JSON_RAWJSON), .value = text.bits};
    if (!ta_put_data_field(state, record, &field)) return false;
    ta_object_at(state, handle, TA_OBJECT_RECORD)->value.ordinary.raw_json = true;
    return ta_integrity_level(state, ta_pack_value(TA_RECORD, handle), TA_NATIVE_STATIC_OBJECT_FREEZE);
}

/* An internal array of the values, pushed. */
static bool ta_json_pair(ta_tinyscript_executor *state, const ta_binary64 values[2])
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 array = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, array)) return false;
    for (uint32_t index = 0; index < 2; ++index) {
        if (!ta_push_slot(state, array) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) || !ta_push_slot(state, values[index]) ||
            !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    return true;
}

/* The JSON built-ins' leaf intrinsics (builtins/json.ts, d-bc-builtins): none runs guest code. */
bool ta_json_leaf(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 value = ta_pop_slot(state), undefined = ta_pack_value(TA_VOID, 0);
    switch (intrinsic) {
        case TA_INTRINSIC_JSON_QUOTE: { /* QuoteJSONString (25.5.2.3) of a string. */
            ta_string_view text;
            if (ta_tag_kind(value.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(value), &text))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_json_output out = {.arena = ta_heap_arena(state)};
            ta_buffer *storage = NULL;
            if (!ta_push_slot(state, value) || !ta_json_quote(&out, text.units) ||
                !(storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer))))
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            *storage = out.text;
            ta_drop(state, 1);
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}})) return false;
            return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        }
        case TA_INTRINSIC_JSON_PARSE_SOURCE: { /* [value, the parse's snapshot] of a string, for a reviver's context. */
            ta_binary64 snapshot = undefined;
            if (!ta_push_slot(state, value) || !ta_push_slot(state, undefined) || !ta_parse_json_source(state, &snapshot) ||
                !ta_push_slot(state, snapshot)) return false;
            const ta_binary64 pair[2] = {*ta_peek(state, 1), snapshot};
            if (!ta_json_pair(state, pair)) return false;
            ta_binary64 result = ta_pop_slot(state);
            ta_drop(state, 2);
            return ta_push_slot(state, result);
        }
        case TA_INTRINSIC_JSON_WRAPPER: { /* A Number, String, Boolean or BigInt object's primitive, else undefined. */
            const ta_binary64 *boxed = ta_object_type(ta_tag_kind(value.bits)) ? ta_boxed_primitive(state, value) : NULL;
            uint8_t kind = boxed ? ta_tag_kind(boxed->bits) : TA_VOID;
            bool data = kind == TA_NUMBER || kind == TA_STRING || kind == TA_BOOLEAN || kind == TA_BIGINT;
            return ta_push_slot(state, data ? *boxed : undefined);
        }
        case TA_INTRINSIC_JSON_IS_RAW: { /* A raw JSON object's text (JSON.rawJSON), else undefined. */
            const ta_record *raw = ta_json_raw_record(state, value);
            ta_key key = ta_native_key(TA_NATIVE_STATIC_JSON_RAWJSON);
            uint64_t text = undefined.bits;
            if (raw) ta_record_lookup(state, (ta_record_key){raw, &key}, &text);
            return ta_push_slot(state, (ta_binary64){.bits = text});
        }
        case TA_INTRINSIC_JSON_NATIVE: { /* The built-in function a path names (RegExp, Reflect.apply), never the program's. */
            ta_string_view path;
            if (ta_tag_kind(value.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(value), &path))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (ta_equals_ascii(path.units, ta_text("RegExp"))) return ta_push_slot(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP));
            /* The path's first unit, UTF-16LE, against each name's first letter before the whole name:
             * the built-ins ask for one per call of theirs. */
            uint8_t initial = path.units.length >= 2 ? path.units.data[0] : 0;
            for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i)
                if ((uint8_t)ta_static_functions[i].path[0] == initial && ta_equals_ascii(path.units, ta_text(ta_static_functions[i].path)))
                    return ta_push_slot(state, ta_pack_value(TA_NATIVE, ta_static_functions[i].id));
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
