/* The arguments object of a strict function (ECMA-262 10.4.4.6, CreateUnmappedArgumentsObject):
 * an ordinary object made from the array of the call's supplied arguments that the function's
 * prologue builds from its argument lanes. */
#include "builtin.h"

/* Consumes the array's handle and pushes the object: its indices and length,
 * Array.prototype.values as its @@iterator, and callee, an accessor whose get and
 * set are %ThrowTypeError%; the last three not enumerable, callee not configurable. */
bool ta_arguments_from_array(ta_tinyscript_executor *state)
{
    double list_handle = ta_pop(state);
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_object *object = ta_handle_slot(state, (uint32_t)ta_peek(state, 0)->number);
    object->value.ordinary.brand = TA_BRAND_ARGUMENTS;
    ta_record *record = object->value.ordinary.record;
    const ta_array *list = ta_array_at(state, list_handle);
    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t count = list->length;
    for (uint32_t index = 0; index < count; ++index) {
        ta_map_pair item = {.key = ta_index_key(index), .value = ta_array_element(state, list, index)};
        if (!ta_put_data_field(state, record, &item)) return false;
    }
    if (!ta_hidden_field(state, record, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_LENGTH), .value = ta_pack_value(TA_NUMBER, count)}) ||
        !ta_hidden_field(state, record, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_realm_intrinsic(state, TA_NATIVE_ARRAY_VALUES, ta_running_realm(state))}))
        return false;
    ta_binary64 thrower = ta_realm_intrinsic(state, TA_NATIVE_THROW_TYPE_ERROR, ta_running_realm(state));
    ta_key callee = ta_fixed_key(TA_FIELD_CALLEE);
    callee.permanent = true;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = {thrower, thrower}}) ||
        !ta_hidden_field(state, record, (ta_property_entry){.key = callee, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
        return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}
