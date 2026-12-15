/* What a function value is, and what a native is: the records every stage that calls, inspects or
 * prints a callable reads. They read the heap and the images; they run nothing. */
#include "runtime.h"

/* The table of natives is read here only: in any other file a read of it would make a copy of it,
 * 67 KB, in that file's object. */
const ta_native_method *ta_native_method_at(uint32_t id)
{
    return &ta_native_methods[id];
}

ta_key ta_native_key(unsigned id)
{
    ta_key key = {.type = TA_STRING, .value = TA_NATIVE_NAME_REFERENCE + (int32_t)id};
    ta_bytes units = {ta_native_methods[id].units, ta_native_methods[id].length};
    if (units.length > sizeof ((ta_string_view *)0)->single) key.tail = units;
    else {
        key.bits = (uint64_t)units.length << 32;
        for (size_t i = 0; i < units.length; ++i) key.bits |= (uint64_t)units.data[i] << (8 * i);
    }
    key.hash = ta_key_hash_compute(&key);
    return key;
}

uint32_t ta_function_target(const ta_tinyscript_executor *state, double ref)
{
    if (ref >= 0) return ta_guest_function_reference(state, ref) ? (uint32_t)ref : 0;
    const ta_closure *closure = ta_closure_at(state, ref); /* The common negative reference first. */
    if (closure) return closure->count == closure->capacity ? closure->function : 0;
    if (ta_bound_at(state, ta_pack_value(TA_FUNCTION, ref))) return 1; /* Native forwarding table slot. */
    return ta_proxy_object(state, ta_pack_value(TA_FUNCTION, ref)) ? 1 : 0; /* A callable Proxy forwards there too. */
}

ta_callee ta_callee_of(const ta_tinyscript_executor *state, ta_binary64 value)
{
    ta_callee callee = {0};
    if (ta_tag_kind(value.bits) == TA_NATIVE) callee.kind = TA_CALLEE_NATIVE;
    if (ta_tag_kind(value.bits) != TA_FUNCTION) return callee;
    double ref = ta_unpack_scalar(value);
    const ta_closure *closure = ref < 0 ? ta_closure_at(state, ref) : NULL;
    const ta_tinyscript_module *code;
    uint32_t slot, literal_base = 0;
    if (closure && closure->count < closure->capacity) {
        const ta_linked_instance *instance = ta_linked_closure_instance(closure);
        if (instance) {
            code = instance->entry->module;
            callee.kind = TA_CALLEE_LINKED;
            callee.module = &instance->module;
            callee.realm = instance->guest_realm;
            literal_base = instance->entry->literal_base; /* Its name is a literal of its image. */
            slot = closure->function & ~TA_LINKED_FLAG;
        } else if ((closure->function & (TA_BUILTINS_FLAG | TA_LINKED_FLAG)) == TA_BUILTINS_FLAG) {
            code = callee.module = &ta_builtins_module;
            callee.kind = TA_CALLEE_BUILTIN;
            callee.realm = closure->cells[closure->capacity - 1];
            slot = closure->function & ~TA_BUILTINS_FLAG;
        } else return callee;
        callee.function = &code->functions[code->tables[0].slots[slot] - 1];
    } else if (closure || ref >= 0) {
        slot = closure ? closure->function : (uint32_t)ref;
        code = callee.module = state->session.program;
        const ta_funcref_table *table = &code->tables[0];
        if (!code->table_count || slot < TA_FIRST_GUEST_SLOT || slot >= table->length || table->slots[slot] <= code->import_count) return callee;
        callee.kind = TA_CALLEE_PROGRAM;
        callee.function = &code->slot_functions[table->slots[slot] - 1];
    } else {
        callee.kind = ta_bound_at(state, value) ? TA_CALLEE_BOUND : ta_proxy_object(state, value) ? TA_CALLEE_PROXY : TA_CALLEE_NONE;
        return callee;
    }
    callee.name = literal_base + callee.function->name_offset;
    if (code->source_text) callee.source = code->source_text[slot];
    return callee;
}

bool ta_guest_function_value(const ta_tinyscript_executor *state, double ref)
{
    uint8_t kind = ta_callee_of(state, ta_pack_value(TA_FUNCTION, ref)).kind;
    return kind != TA_CALLEE_NONE && kind != TA_CALLEE_BUILTIN;
}

ta_guest_function ta_function_info(const ta_tinyscript_executor *state, ta_binary64 function)
{
    ta_callee callee = ta_callee_of(state, function);
    /* A built-in's closure says nothing here: its name and length are its own properties. */
    if (callee.kind != TA_CALLEE_PROGRAM && callee.kind != TA_CALLEE_LINKED) return (ta_guest_function){0};
    const ta_prepared_function *fn = callee.function;
    return (ta_guest_function){fn->callable_kind, fn->source_arity, callee.name, callee.source, fn->argument_reach};
}
