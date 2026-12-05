/* Built-in Symbol: well-known and registered symbols and symbol operations. */
#include "builtin.h"

/* Well-known symbols have image-independent identities. Fresh symbols and
 * the global symbol registry belong to this isolated execution agent. */
bool ta_read_symbol(const ta_tinyscript_executor *state, double ref, ta_symbol *out)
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

bool ta_symbol_operation(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    ta_binary64 arg = ta_pop_slot(state);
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
    ta_ordered_table *registry = ta_symbol_registry(state);
    if (!registry) return false;
    if (ta_map_get(registry, &pair.key, &pair.value)) return ta_push(state, (double)pair.value);
    if (!ta_store_object(state, object)) return false;
    pair.value = (uint32_t)ta_peek(state, 0)->number;
    return ta_map_put(registry, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* TA_INTRINSIC_PRIVATE_NAME: a new private name of a class evaluation (ta_symbol): its spelling,
 * the brand a method's or accessor's name checks (undefined for the others) and its kind. */
bool ta_private_name(ta_tinyscript_executor *state)
{
    uint32_t kind = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 brand = ta_pop_slot(state), description = ta_pop_slot(state);
    bool branded = kind == TA_PRIVATE_METHOD || kind == TA_PRIVATE_ACCESSOR;
    if (kind < TA_PRIVATE_FIELD || kind > TA_PRIVATE_BRAND || branded != (ta_tag_kind(brand.bits) == TA_SYMBOL))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_symbol symbol = {.description = description.bits, .private_kind = (uint8_t)kind,
        .brand = branded ? (uint32_t)brand.bits : 0};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_SYMBOL, .value.symbol = symbol})) return false;
    return ta_push_slot(state, ta_pack_value(TA_SYMBOL, ta_pop(state)));
}

const ta_symbol *ta_private_symbol(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_SYMBOL || (int32_t)value.bits <= 0) return NULL;
    const ta_object *object = ta_object_at(state, (int32_t)value.bits, TA_OBJECT_SYMBOL);
    return object && object->value.symbol.private_kind ? &object->value.symbol : NULL;
}
