/* Built-in RegExp: the prototype, objects over their image descriptors, and the native kernels that
 * run the backtracking engine (d-regexp-engine): exec, the flag getters and toString. */
#include "builtin.h"
#include "regexp.h"

/* An image descriptor's words: the spelling, the flags text, the DFA's classes (0: none),
 * transitions, accepting, width and end_only, the ta_regexp_flag set, and the program's index in
 * tinyscript.regexp. */
enum { TA_DESCRIPTOR_FLAGS = TA_REGEX_DESCRIPTOR_FLAGS / 4, TA_DESCRIPTOR_PROGRAM = 8, TA_DESCRIPTOR_BYTES = 36 };
/* The steps one exec may take until matches can pause and resume (d-native-fuel). */
static const uint64_t ta_regexp_steps = (uint64_t)1 << 32;

uint32_t ta_regex_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The descriptor of a RegExp object, or 0 for any other value. */
static uint32_t ta_regexp_descriptor(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return 0;
    const ta_object *entry = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return entry && entry->kind == TA_OBJECT_RECORD ? entry->value.ordinary.regexp : 0;
}

static uint32_t ta_descriptor_word(const ta_tinyscript_executor *state, uint32_t descriptor, unsigned field)
{
    return ta_regex_word(ta_module_data(state).data + descriptor + 4 * field);
}

bool ta_regexp_prototype(ta_tinyscript_executor *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE)) return ta_push(state, ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE));
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *proto = ta_new_record_at(state, ta_pop(state));
    static const uint32_t methods[] = {TA_NATIVE_PROTO_REGEXP_EXEC, TA_NATIVE_PROTO_REGEXP_TEST,
                                       TA_NATIVE_PROTO_REGEXP_TOSTRING, TA_NATIVE_PROTO_REGEXP_COMPILE};
    for (size_t index = 0; index < sizeof methods / sizeof methods[0]; ++index)
        if (!ta_hidden_field(state, proto, ta_native_key(methods[index]), ta_pack_value(TA_NATIVE, methods[index]))) return false;
    if (!ta_hidden_field(state, proto, ta_protocol_key(TA_WELL_KNOWN_SEARCH), ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SEARCH))) return false;
    ta_key source = ta_fixed_key(TA_FIELD_REGEX_SOURCE), flags = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
    source.read_only = true;
    flags.read_only = true;
    if (!ta_hidden_field(state, proto, source, (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_SOURCE_GETTER}) ||
        !ta_hidden_field(state, proto, flags, (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_FLAGS_GETTER})) return false;
    static const char *const flag_names[TA_REGEX_FLAG_GETTERS] = {"hasIndices", "global", "ignoreCase", "multiline",
                                                                 "dotAll", "unicode", "unicodeSets", "sticky"};
    for (uint32_t bit = 0; bit < TA_REGEX_FLAG_GETTERS; ++bit) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(flag_names[bit])) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = true;
        if (!ta_hidden_field(state, proto, key, (ta_binary64){.bits = ta_tag_prefix(0) | (TA_REGEX_FLAG_GETTER + bit)})) return false;
    }
    ta_set_well_known(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE, proto->identity);
    return ta_push(state, proto->identity);
}

bool ta_regexp_object(ta_tinyscript_executor *state)
{
    uint32_t offset = (uint32_t)(int32_t)ta_pop(state);
    ta_bytes image = ta_module_data(state);
    if (!offset || offset > image.length || image.length - offset < TA_DESCRIPTOR_BYTES)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_regexp_prototype(state)) return false;
    const ta_record *proto = ta_record_at(state, ta_pop(state));
    if (!ta_new_record(state, proto, NULL)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    ta_record *obj = ta_new_record_at(state, handle);
    ta_object *entry = ta_object_at(state, handle, TA_OBJECT_RECORD);
    entry->value.ordinary.regexp = offset;
    ta_key last = ta_fixed_key(TA_FIELD_LAST_INDEX);
    last.permanent = true;
    if (!ta_hidden_field(state, obj, last, ta_pack_value(TA_NUMBER, 0))) return false;
    return ta_push(state, handle);
}

/* Get(object, name), pushed. */
static bool ta_regexp_get(ta_tinyscript_executor *state, ta_binary64 object, int32_t name)
{
    return ta_push_slot(state, object) && ta_push_slot(state, ta_pack_value(TA_STRING, name)) &&
           ta_property_access(state, TA_INTRINSIC_PROPERTY_READ);
}

/* ToString of the value on top, replaced by its string's reference; a Symbol is a TypeError. */
static bool ta_regexp_text(ta_tinyscript_executor *state)
{
    ta_binary64 value = ta_pop_slot(state);
    if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    return ta_value_string(state, value);
}

/* RegExp.prototype.toString (22.2.6.17): "/" + ToString(source) + "/" + ToString(flags). */
static bool ta_regexp_to_string(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (!ta_object_type(ta_tag_kind(receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.toString requires an object");
    uint32_t first = ta_stack_depth(state);
    double slash = (double)INT32_MIN + 1 + '/';
    return ta_push(state, slash) && ta_regexp_get(state, receiver, TA_FIELD_REGEX_SOURCE) && ta_regexp_text(state) &&
           ta_push(state, slash) && ta_regexp_get(state, receiver, TA_FIELD_REGEX_FLAGS) && ta_regexp_text(state) &&
           ta_join_text_parts(state, first);
}

/* Set(R, "lastIndex", value, true). */
static bool ta_regexp_set_last_index(ta_tinyscript_executor *state, ta_binary64 regexp, double value)
{
    if (!ta_push_slot(state, regexp) || !ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_LAST_INDEX)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, value)) || !ta_property_access(state, TA_INTRINSIC_PROPERTY_WRITE)) return false;
    ta_drop(state, 1);
    return true;
}

/* A fresh array of count undefined elements, pushed. */
static bool ta_regexp_array(ta_tinyscript_executor *state, uint32_t count)
{
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    uint64_t *values = count ? ta_allocate(ta_heap_arena(state), (size_t)count * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (!array || (count && !values)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t index = 0; index < count; ++index) values[index] = ta_pack_value(TA_VOID, 0).bits;
    *array = (ta_array){.length = count, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count, .values = values}};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

/* The array `depth` entries below the top of the stack, which this operation made. */
static ta_array *ta_regexp_array_at(ta_tinyscript_executor *state, uint32_t depth)
{
    return ta_new_array_at(state, ta_unpack_scalar(*ta_peek(state, depth)));
}

/* Pop the value on top into the named property of the array below it. */
static bool ta_regexp_array_field(ta_tinyscript_executor *state, int32_t name)
{
    ta_binary64 value = ta_pop_slot(state);
    ta_map_pair pair = {.key = ta_fixed_key(name), .value = value.bits};
    return ta_array_put(state, ta_regexp_array_at(state, 0), &pair);
}

/* A match: the program, its slots, and the input string's reference. */
typedef struct {
    ta_regexp_program program;
    const uint32_t *slots;
    double input;
} ta_regexp_found;

/* The capture of a group, pushed: its substring of the input, or undefined. */
static bool ta_regexp_capture(ta_tinyscript_executor *state, const ta_regexp_found *found, uint32_t group)
{
    uint32_t start = found->slots[2 * group], end = found->slots[2 * group + 1];
    if (start == TA_REGEXP_UNSET || end == TA_REGEXP_UNSET) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_string_view view;
    if (!ta_string_view_at(state, found->input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (end <= start) return ta_push_slot(state, ta_pack_value(TA_STRING, INT32_MIN));
    if (!start && end == view.units.length / 2) return ta_push_slot(state, ta_pack_value(TA_STRING, found->input));
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
        .bytes = {view.units.data + 2 * (size_t)start, 2 * (size_t)(end - start)}};
    ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &value);
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The index pair [start, end] of a group, pushed, or undefined. */
static bool ta_regexp_pair(ta_tinyscript_executor *state, const ta_regexp_found *found, uint32_t group)
{
    uint32_t start = found->slots[2 * group], end = found->slots[2 * group + 1];
    if (start == TA_REGEXP_UNSET || end == TA_REGEXP_UNSET) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (!ta_regexp_array(state, 2)) return false;
    ta_array *pair = ta_regexp_array_at(state, 0);
    pair->elements.values[0] = ta_pack_value(TA_NUMBER, start).bits;
    pair->elements.values[1] = ta_pack_value(TA_NUMBER, end).bits;
    return true;
}

typedef bool (*ta_regexp_value)(ta_tinyscript_executor *state, const ta_regexp_found *found, uint32_t group);

/* Fill the array on top, still dense, with each group's value. */
static bool ta_regexp_elements(ta_tinyscript_executor *state, const ta_regexp_found *found, ta_regexp_value make)
{
    for (uint32_t group = 0; group < found->program.captures; ++group) {
        if (!make(state, found, group)) return false;
        uint64_t value = ta_pop_slot(state).bits;
        ta_regexp_array_at(state, 0)->elements.values[group] = value;
    }
    return true;
}

/* Give the array on top its groups: undefined when the pattern names none, else an object of null
 * prototype with each name's value, where a duplicate name takes the group that participated
 * (22.2.7.2 steps 30 to 33, 22.2.7.8). */
static bool ta_regexp_groups(ta_tinyscript_executor *state, const ta_regexp_found *found, ta_regexp_value make)
{
    if (!found->program.names) return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) && ta_regexp_array_field(state, TA_FIELD_GROUPS);
    if (!ta_new_record(state, NULL, NULL)) return false;
    double groups = ta_pop(state);
    if (!ta_push_slot(state, ta_pack_value(TA_RECORD, groups))) return false;
    for (uint32_t index = 0; index < found->program.names; ++index) {
        ta_bytes name;
        uint32_t group = ta_regexp_name_at(&found->program, index, &name);
        bool taken = false;
        for (uint32_t earlier = 0; earlier < index && !taken; ++earlier) {
            ta_bytes other;
            uint32_t before = ta_regexp_name_at(&found->program, earlier, &other);
            taken = ta_equal(name, other) && found->slots[2 * before] != TA_REGEXP_UNSET;
        }
        if (taken) continue;
        ta_tinyscript_value text = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = name};
        ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &text);
        if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
        if (!ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state))) || !make(state, found, group)) return false;
        ta_map_pair pair = {.value = ta_pop_slot(state).bits};
        if (!ta_property_key(state, *ta_peek(state, 0), &pair.key) ||
            !ta_put_data_field(state, ta_new_record_at(state, groups), &pair)) return false;
        ta_drop(state, 1);
    }
    return ta_regexp_array_field(state, TA_FIELD_GROUPS);
}

/* RegExpBuiltinExec (22.2.7.2) after lastIndex is read: run the program, then build the result. */
static bool ta_regexp_builtin_exec(ta_tinyscript_executor *state, ta_binary64 regexp, double last_index)
{
    uint32_t descriptor = ta_regexp_descriptor(state, regexp);
    uint32_t flags = ta_descriptor_word(state, descriptor, TA_DESCRIPTOR_FLAGS);
    bool global = (flags & TA_REGEXP_GLOBAL) != 0, sticky = (flags & TA_REGEXP_STICKY) != 0;
    ta_regexp_found found = {.input = ta_unpack_scalar(*ta_peek(state, 0))};
    ta_bytes bytes;
    if (!ta_module_regexp(state, ta_descriptor_word(state, descriptor, TA_DESCRIPTOR_PROGRAM), &bytes) ||
        !ta_regexp_program_read(bytes, &found.program)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_string_view view;
    if (!ta_string_view_at(state, found.input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!global && !sticky) last_index = 0;
    if (last_index > (double)(view.units.length / 2)) {
        if ((global || sticky) && !ta_regexp_set_last_index(state, regexp, 0)) return false;
        ta_drop(state, 1);
        return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    }
    uint32_t words, slot_count = 2 * found.program.captures + found.program.registers;
    uint32_t *workspace = ta_regexp_workspace(state, &words);
    if (slot_count > words / 2) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_regexp_state match_state = {workspace, workspace + slot_count, words - slot_count, 0, 0, 0, 0, 0};
    ta_regexp_match match = {&found.program, view.units, (uint32_t)last_index, sticky};
    uint64_t fuel = ta_regexp_steps;
    ta_regexp_status status = ta_regexp_run(&match, &match_state, &fuel);
    if (status == TA_REGEXP_UNSUPPORTED) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (status != TA_REGEXP_MATCHED && status != TA_REGEXP_FAILED) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (status == TA_REGEXP_FAILED) {
        if ((global || sticky) && !ta_regexp_set_last_index(state, regexp, 0)) return false;
        ta_drop(state, 1);
        return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    }
    found.slots = workspace;
    if ((global || sticky) && !ta_regexp_set_last_index(state, regexp, workspace[1])) return false;
    /* The stack holds the input; the result array goes above it. */
    if (!ta_regexp_array(state, found.program.captures) || !ta_regexp_elements(state, &found, ta_regexp_capture)) return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, workspace[0])) || !ta_regexp_array_field(state, TA_FIELD_INDEX) ||
        !ta_push_slot(state, ta_pack_value(TA_STRING, found.input)) || !ta_regexp_array_field(state, TA_FIELD_INPUT) ||
        !ta_regexp_groups(state, &found, ta_regexp_capture)) return false;
    if (flags & TA_REGEXP_HAS_INDICES) {
        if (!ta_regexp_array(state, found.program.captures) || !ta_regexp_elements(state, &found, ta_regexp_pair) ||
            !ta_regexp_groups(state, &found, ta_regexp_pair) ||
            !ta_regexp_array_field(state, TA_FIELD_INDICES)) return false;
    }
    ta_binary64 result = ta_pop_slot(state);
    ta_drop(state, 1);
    return ta_push_slot(state, result);
}

/* RegExp.prototype.exec (22.2.6.2). */
static bool ta_regexp_exec(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 argument)
{
    if (!ta_regexp_descriptor(state, receiver))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.exec requires a RegExp");
    if (!ta_push_slot(state, argument) || !ta_regexp_text(state) || !ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state))) ||
        !ta_regexp_get(state, receiver, TA_FIELD_LAST_INDEX) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    double number = ta_pop(state);
    /* ToLength. */
    double last_index = !(number > 0) ? 0 : number > 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)number;
    return ta_regexp_builtin_exec(state, receiver, last_index);
}

bool ta_regexp_method(ta_tinyscript_executor *state, const ta_regexp_call *call)
{
    switch (call->id) {
        case TA_NATIVE_PROTO_REGEXP_EXEC: return ta_regexp_exec(state, call->receiver, call->argument);
        case TA_NATIVE_PROTO_REGEXP_TOSTRING: return ta_regexp_to_string(state, call->receiver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED); /* compile */
    }
}
