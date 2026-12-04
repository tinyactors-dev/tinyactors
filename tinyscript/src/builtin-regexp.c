/* Built-in RegExp: the prototype and objects over compiled DFA tables. */
#include "builtin.h"

uint32_t ta_regex_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ta_regexp_prototype(ta_tinyscript_invocation *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE)) return ta_push(state, ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE));
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *proto = ta_new_record_at(state, ta_pop(state));
    if (!ta_hidden_field(state, proto, ta_native_key(TA_NATIVE_PROTO_REGEXP_TEST), ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_TEST)) ||
        !ta_hidden_field(state, proto, ta_protocol_key(TA_WELL_KNOWN_SEARCH), ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SEARCH))) return false;
    ta_key source = ta_fixed_key(TA_FIELD_REGEX_SOURCE), flags = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
    source.read_only = true;
    flags.read_only = true;
    if (!ta_hidden_field(state, proto, source, (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_SOURCE_GETTER}) ||
        !ta_hidden_field(state, proto, flags, (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_FLAGS_GETTER})) return false;
    ta_set_well_known(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE, proto->identity);
    return ta_push(state, proto->identity);
}

bool ta_regexp_object(ta_tinyscript_invocation *state)
{
    uint32_t offset = (uint32_t)(int32_t)ta_pop(state);
    ta_bytes image = ta_module_data(state);
    if (!offset || offset > image.length || image.length - offset < 28) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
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
