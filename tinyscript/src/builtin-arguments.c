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
    ta_binary64 thrower = ta_realm_intrinsic(state, TA_NATIVE_THROW_TYPE_ERROR, ta_running_realm(state));
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = {thrower, thrower}})) return false;
    /* Its table at once: the indices in order, then the three hidden fields (a fresh record has
     * none of these keys, so nothing is looked up). */
    ta_arena *arena = ta_heap_arena(state);
    ta_ordered_table table;
    if (!ta_map_prepare_indexed(&table, (ta_indexed_table_spec){count, 3u}, arena)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t index = 0; index < count; ++index) table.values[index] = ta_array_element(state, list, index);
    ta_map_pair hidden[3] = {
        {.key = ta_fixed_key(TA_FIELD_LENGTH), .value = ta_pack_value(TA_NUMBER, count).bits},
        {.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_realm_intrinsic(state, TA_NATIVE_ARRAY_VALUES, ta_running_realm(state)).bits},
        {.key = ta_fixed_key(TA_FIELD_CALLEE), .value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits}};
    hidden[2].key.permanent = true;
    for (unsigned i = 0; i < 3; ++i) {
        hidden[i].key.hidden = true;
        if (!ta_map_define(&table, &hidden[i], arena)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    if (!ta_record_take_table(record, &table, arena)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t handle = (uint32_t)ta_pop(state);
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle));
}
