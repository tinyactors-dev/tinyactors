/* Built-in Symbol: well-known and registered symbols and symbol operations. */
#include "runtime.h"

/* Well-known symbols have image-independent identities. Fresh symbols and
 * the global symbol registry belong to this isolated execution agent. */
bool ta_read_symbol(const ta_tinyscript_invocation *state, double ref, ta_symbol *out)
{
    if (ref <= -1 && ref > -TA_SYMBOL_COUNT && ref == (int32_t)ref) {
        *out = (ta_symbol){.description = ta_pack_value(TA_STRING, (double)TA_SYMBOL_NAME_REFERENCE - ref).bits};
        return true;
    }
    const ta_object *object = ta_object_at(state, ref, TA_OBJECT_SYMBOL);
    if (!object) return false;
    *out = object->value.symbol;
    return true;
}

bool ta_symbol_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 arg = state->hot.values[--state->hot.value_count];
    uint8_t kind = ta_tag_kind(arg.bits);
    if (intrinsic == TA_INTRINSIC_SYMBOL_DESCRIPTION || intrinsic == TA_INTRINSIC_SYMBOL_KEY_FOR) {
        ta_symbol symbol;
        double ref = intrinsic == TA_INTRINSIC_SYMBOL_DESCRIPTION ? arg.number : ta_unpack_scalar(arg);
        if (intrinsic == TA_INTRINSIC_SYMBOL_KEY_FOR && kind != TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.keyFor requires a Symbol");
        if (!ta_read_symbol(state, ref, &symbol))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push_slot(state, (ta_binary64){.bits = intrinsic == TA_INTRINSIC_SYMBOL_DESCRIPTION || symbol.registered
            ? symbol.description : ta_tag_prefix(TA_VOID)});
    }
    bool registered = intrinsic == TA_INTRINSIC_SYMBOL_FOR;
    ta_symbol symbol = {.description = ta_tag_prefix(TA_VOID), .registered = registered};
    if (registered || kind != TA_VOID) {
        if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, arg)) return false;
        symbol.description = ta_pack_value(TA_STRING, ta_pop(state)).bits;
    }
    ta_object object = {.kind = TA_OBJECT_SYMBOL, .value.symbol = symbol};
    if (!registered) return ta_store_object(state, object);
    ta_map_pair pair = {.key = {.type = TA_STRING, .value = ta_unpack_scalar((ta_binary64){.bits = symbol.description})}};
    if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!state->symbols) {
        state->symbols = ta_allocate(&state->hot.managed, sizeof *state->symbols, _Alignof(ta_ordered_table));
        if (!state->symbols) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *state->symbols = (ta_ordered_table){.mapped = true};
    }
    if (ta_map_get(state->symbols, &pair.key, &pair.value)) return ta_push(state, (double)pair.value);
    if (!ta_store_object(state, object)) return false;
    pair.value = (uint32_t)state->hot.values[state->hot.value_count - 1].number;
    return ta_map_put(state->symbols, &pair, &state->hot.managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}
