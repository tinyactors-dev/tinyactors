/* Built-in JSON: parsing into records and arrays, stringifying with replacers and indentation. */
#include "runtime.h"

static bool ta_json_string_value(ta_tinyscript_invocation *state, const ta_json_token *token, ta_binary64 *value)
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
    ta_buffer *storage = ta_allocate(&state->hot.managed, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = ta_allocate(&state->hot.managed, bytes, 1);
    if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_json_unescape(token, units);
    *storage = (ta_buffer){units, bytes, bytes};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, bytes}})) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

typedef struct ta_json_frame {
    struct ta_json_frame *previous;
    ta_binary64 container, key;
    bool object;
} ta_json_frame;

static bool ta_json_member(ta_tinyscript_invocation *state, ta_json_reader *reader, ta_json_frame *frame,
                           ta_json_token *token)
{
    if (!frame->object) return true;
    if (token->kind != TA_JSON_TEXT) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
    if (!ta_json_string_value(state, token, &frame->key)) return false;
    if (ta_json_next(reader).kind != TA_JSON_COLON) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
    *token = ta_json_next(reader);
    return true;
}

/* JSON containers are built directly in the guest heap. Frames are reused
 * across siblings, so scratch space depends on nesting depth. */
bool ta_parse_json(ta_tinyscript_invocation *state)
{
    ta_binary64 reviver = state->hot.values[--state->hot.value_count], source = state->hot.values[--state->hot.value_count];
    if (ta_tag_kind(source.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, source)) return false;
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_json_reader reader = {text.units, 0};
    ta_json_token token = ta_json_next(&reader);
    ta_json_frame *frame = NULL, *spare = NULL;
    ta_binary64 value;
    for (;;) {
        switch (token.kind) {
            case TA_JSON_TEXT:
                if (!ta_json_string_value(state, &token, &value)) return false;
                break;
            case TA_JSON_NUMBER:
                if (!ta_parse_number(token.text, TA_NUMBER_STRING, &value.number)) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
                break;
            case TA_JSON_TRUE: case TA_JSON_FALSE: value = ta_pack_value(TA_BOOLEAN, token.kind == TA_JSON_TRUE); break;
            case TA_JSON_NULL: value = ta_pack_value(TA_NULL, 0); break;
            case TA_JSON_OBJECT: case TA_JSON_ARRAY: {
                bool object = token.kind == TA_JSON_OBJECT;
                if (object ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_LITERAL) :
                             !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
                value = ta_pack_value(object ? TA_RECORD : TA_ARRAY, ta_pop(state));
                token = ta_json_next(&reader);
                if (token.kind == (object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY)) break;
                ta_json_frame *next = spare;
                if (next) spare = next->previous;
                else next = ta_allocate(&state->hot.managed, sizeof *next, _Alignof(ta_json_frame));
                if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                *next = (ta_json_frame){.previous = frame, .container = value, .object = object};
                frame = next;
                if (!ta_json_member(state, &reader, frame, &token)) return false;
                continue;
            }
            default: return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
        }
        while (frame) {
            double ref = ta_unpack_scalar(frame->container);
            if (!ta_push(state, ref)) return false;
            if (frame->object && !ta_push_slot(state, frame->key)) return false;
            if (!ta_push_slot(state, value)) return false;
            if (frame->object ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_DEFINE) :
                                !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
            --state->hot.value_count;
            token = ta_json_next(&reader);
            if (token.kind == TA_JSON_COMMA) {
                token = ta_json_next(&reader);
                if (!ta_json_member(state, &reader, frame, &token)) return false;
                break;
            }
            if (token.kind != (frame->object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY))
                return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
            value = frame->container;
            ta_json_frame *finished = frame;
            frame = finished->previous;
            finished->previous = spare;
            spare = finished;
        }
        if (!frame) {
            if (ta_json_next(&reader).kind != TA_JSON_END) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
            uint8_t kind = ta_tag_kind(reviver.bits);
            if (kind == TA_FUNCTION || kind == TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            return ta_push_slot(state, value);
        }
    }
}

typedef struct ta_json_container {
    struct ta_json_container *previous;
    const ta_array *array;
    const ta_record *record;
    ta_json_object_members *members;
    uint32_t handle, index, length;
    bool wrote;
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

/* Array replacers supply the property list for every object. Array holes
 * have no value in our array prototype and cannot name a property. */
static bool ta_json_property_list(ta_tinyscript_invocation *state, ta_binary64 replacer, ta_ordered_table *keys)
{
    ta_own_source own = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, replacer, &own)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_order_properties(state, &own, TA_INTRINSIC_OBJECT_KEYS, &order)) return false;
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair p = ta_ordered_own_slot(&own, &order, i);
        if (ta_own_group(&p.key, TA_INTRINSIC_OBJECT_KEYS) != TA_INDEX_KEY) break;
        uint8_t kind = ta_tag_kind(p.value);
        const ta_binary64 *box = ta_boxed_primitive(state, (ta_binary64){.bits = p.value});
        if (kind != TA_NUMBER && kind != TA_STRING && !(box && (ta_tag_kind(box->bits) == TA_NUMBER || ta_tag_kind(box->bits) == TA_STRING))) continue;
        ta_key key;
        if (!ta_property_key(state, (ta_binary64){.bits = p.value}, &key)) return false;
        if (!ta_set_add(keys, &key, &state->hot.managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return true;
}

static bool ta_json_primitive(ta_tinyscript_invocation *state, ta_json_output *out, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    bool ok;
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(value), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ok = ta_json_quote(out, text.units);
    } else if (kind == TA_NUMBER && (value.bits >> 52 & 0x7ffu) != 0x7ffu) {
        uint8_t digits[32];
        size_t length = ta_number_ascii(value.number, digits);
        ok = ta_json_ascii(out, (ta_bytes){digits, length});
    } else if (kind == TA_BOOLEAN) {
        ok = ta_json_ascii(out, ta_text(ta_unpack_scalar(value) != 0 ? "true" : "false"));
    } else if (kind == TA_NULL || kind == TA_NUMBER || ta_json_omitted(kind)) {
        ok = ta_json_ascii(out, ta_text("null"));
    } else if (kind == TA_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a BigInt to JSON");
    else return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ok || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static bool ta_json_open_container(ta_tinyscript_invocation *state, ta_json_container *frame, ta_binary64 value,
                                   const ta_ordered_table *keys)
{
    static const uint8_t name[] = "t\0o\0J\0S\0O\0N";
    const ta_key hook = {.type = TA_STRING, .tail = {name, sizeof name}};
    uint64_t method = ta_tag_prefix(TA_VOID);
    double ref = ta_unpack_scalar(value);
    if (ta_tag_kind(value.bits) == TA_ARRAY) {
        frame->array = ta_array_at(state, ref);
        if (!frame->array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        frame->length = frame->array->length;
        if (frame->length > (state->hot.managed.capacity - state->hot.managed.used) / 2 + 1)
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_array_lookup(state, frame->array, &hook, &method);
    } else {
        frame->record = ta_tag_kind(value.bits) == TA_RECORD ? ta_record_at(state, ref) : NULL;
        if (frame->record) ta_record_lookup(state, frame->record, &hook, &method);
        if (!frame->members) frame->members = ta_allocate(&state->hot.managed, sizeof *frame->members, _Alignof(ta_json_object_members));
        if (!frame->members) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *frame->members = (ta_json_object_members){0};
        if (!ta_own_source_for(state, value, &frame->members->own)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (keys) frame->length = keys->size;
        else {
            if (!ta_order_properties(state, &frame->members->own, TA_INTRINSIC_OBJECT_KEYS, &frame->members->order)) return false;
            frame->length = frame->members->order.count;
        }
    }
    uint8_t kind = ta_tag_kind(method);
    if (kind == TA_NATIVE || kind == TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (!(ref >= 1 && ref <= state->hot.object_count)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    frame->handle = (uint32_t)ref;
    return true;
}

static ta_map_pair ta_json_select(const ta_tinyscript_invocation *state, const ta_json_container *frame, const ta_ordered_table *keys, uint32_t i)
{
    if (!keys) return ta_ordered_own_slot(&frame->members->own, &frame->members->order, i);
    ta_map_pair p = {.key = keys->entries[i].key, .value = ta_tag_prefix(TA_VOID)};
    if (frame->record) {
        ta_record_lookup(state, frame->record, &p.key, &p.value);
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
    return p;
}

static bool ta_json_key_text(ta_tinyscript_invocation *state, ta_json_output *out, const ta_key *key)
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

bool ta_stringify_json(ta_tinyscript_invocation *state)
{
    ta_binary64 space = state->hot.values[--state->hot.value_count], replacer = state->hot.values[--state->hot.value_count];
    ta_binary64 value = state->hot.values[--state->hot.value_count];
    uint8_t replace_kind = ta_tag_kind(replacer.bits);
    if (replace_kind == TA_FUNCTION || replace_kind == TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_ordered_table list = {0};
    const ta_ordered_table *keys = replace_kind == TA_ARRAY ? &list : NULL;
    if (keys && !ta_json_property_list(state, replacer, &list)) return false;
    if (ta_json_omitted(ta_tag_kind(value.bits))) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    static const uint8_t spaces[] = " \0 \0 \0 \0 \0 \0 \0 \0 \0 ";
    const ta_binary64 *boxed_space = ta_boxed_primitive(state, space);
    if (boxed_space && ta_tag_kind(boxed_space->bits) == TA_NUMBER) {
        double n;
        if (!ta_require_number(state, space, &n)) return false;
        space = ta_pack_value(TA_NUMBER, n);
    } else if (boxed_space && ta_tag_kind(boxed_space->bits) == TA_STRING) {
        if (!ta_value_string(state, space)) return false;
        space = ta_pack_value(TA_STRING, ta_pop(state));
    }
    ta_string_view indent = {0};
    if (ta_tag_kind(space.bits) == TA_NUMBER) {
        double n = space.number;
        indent.units = (ta_bytes){spaces, !(n > 0) ? 0u : (n >= 10 ? 10u : (size_t)n) * 2};
    } else if (ta_tag_kind(space.bits) == TA_STRING) {
        if (!ta_string_view_at(state, ta_unpack_scalar(space), &indent)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (indent.units.length > 20) indent.units.length = 20;
    }
    ta_json_output out = {.arena = &state->hot.managed};
    ta_json_container *frame = NULL, *spare = NULL;
    uint32_t depth = 0;
    uint8_t *active = NULL;
    for (;;) {
        const ta_binary64 *boxed = ta_boxed_primitive(state, value);
        if (boxed && ta_tag_kind(boxed->bits) == TA_NUMBER) {
            double n;
            if (!ta_require_number(state, value, &n)) return false;
            value = ta_pack_value(TA_NUMBER, n);
        } else if (boxed && ta_tag_kind(boxed->bits) == TA_STRING) {
            if (!ta_value_string(state, value)) return false;
            value = ta_pack_value(TA_STRING, ta_pop(state));
        } else if (boxed && (ta_tag_kind(boxed->bits) == TA_BOOLEAN || ta_tag_kind(boxed->bits) == TA_BIGINT)) value = *boxed;
        uint8_t kind = ta_tag_kind(value.bits);
        if (ta_object_type(kind) && !ta_json_omitted(kind)) {
            ta_json_container *next = spare;
            ta_json_object_members *members = next ? next->members : NULL;
            if (next) spare = next->previous;
            else next = ta_allocate(&state->hot.managed, sizeof *next, _Alignof(ta_json_container));
            if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            *next = (ta_json_container){.previous = frame, .members = members};
            if (!ta_json_open_container(state, next, value, keys)) return false;
            if (!active) {
                size_t bytes = (size_t)state->hot.object_count / 8 + 1;
                active = ta_allocate(&state->hot.managed, bytes, 1);
                if (!active) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                ta_zero(active, bytes);
            }
            uint8_t bit = (uint8_t)(1u << (next->handle % 8));
            if (active[next->handle / 8] & bit) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a circular structure");
            active[next->handle / 8] |= bit;
            frame = next;
            ++depth;
            if (!ta_json_ascii(&out, ta_text(frame->array ? "[" : "{"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (!ta_json_primitive(state, &out, value)) return false;
        while (frame) {
            if (frame->index == frame->length) {
                --depth;
                if ((frame->wrote && !ta_json_indent(&out, indent.units, depth)) ||
                    !ta_json_ascii(&out, ta_text(frame->array ? "]" : "}"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                active[frame->handle / 8] &= (uint8_t)~(1u << (frame->handle % 8));
                ta_json_container *finished = frame;
                frame = frame->previous;
                finished->previous = spare;
                spare = finished;
                continue;
            }
            uint32_t i = frame->index++;
            ta_map_pair field = {0};
            if (frame->array) value.bits = ta_array_element(state, frame->array, i);
            else {
                field = ta_json_select(state, frame, keys, i);
                value.bits = field.value;
                if (ta_json_omitted(ta_tag_kind(value.bits))) continue;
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
    ta_buffer *storage = ta_allocate(&state->hot.managed, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = out.text;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, storage->length}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}
