/* RegExp.prototype's [Symbol.search], [Symbol.match], [Symbol.split] and [Symbol.matchAll] (ECMA-262
 * 22.2.6), and its flags getter, on a receiver whose steps run guest code, on the driver
 * TA_DRIVER_REGEXP (docs/native-drivers.md): a custom exec, a guest accessor, a Proxy, a species
 * constructor. A RegExp whose steps C answers takes the C path instead (ta_regexp_protocol_plain,
 * builtin-regexp.c). Each Get is a ta_driver_get step, a built-in getter (flags, a flag) a request of
 * its native; each Set of lastIndex a request of Reflect.set; RegExpExec's call of exec a request;
 * ToString and ToNumber of an object requests of String and Number; SpeciesConstructor's Construct a
 * request. The strings and the arrays are made in C. */
#include "runtime.h"

typedef enum {
    TA_REGEXP_GUEST_SEARCH = 1, TA_REGEXP_GUEST_MATCH, TA_REGEXP_GUEST_SPLIT, TA_REGEXP_GUEST_MATCHALL, TA_REGEXP_GUEST_FLAGS_GETTER
} ta_regexp_guest_method;

/* The operands: R (split's splitter once constructed), S (the argument until converted), then each
 * method's own. search: lastIndex as first read, exec's result. match: A, whether matching is full
 * Unicode. split: A, the numbers (an internal array, TA_REGEXP_GUEST_NUMBER_*), the constructor
 * then the match z, the flags then the splitter's. matchAll: the constructor then the matcher, the
 * flags. The flags getter: the letters found (a bit per flag getter), the next flag getter. */
enum { TA_REGEXP_GUEST_R = 1, TA_REGEXP_GUEST_S };
enum { TA_REGEXP_GUEST_PREVIOUS = 3, TA_REGEXP_GUEST_RESULT };
enum { TA_REGEXP_GUEST_ARRAY = 3, TA_REGEXP_GUEST_UNICODE, TA_REGEXP_GUEST_NUMBERS = 4, TA_REGEXP_GUEST_CONSTRUCTOR, TA_REGEXP_GUEST_FLAGS_TEXT };
enum { TA_REGEXP_GUEST_Z = TA_REGEXP_GUEST_CONSTRUCTOR, TA_REGEXP_GUEST_MATCHER = TA_REGEXP_GUEST_CONSTRUCTOR };
enum { TA_REGEXP_GUEST_LETTERS = 3, TA_REGEXP_GUEST_FLAG };
/* split's numbers: the limit (the argument until converted), whether matching is full Unicode, p, q,
 * the capture being read and the number of captures. */
enum {
    TA_REGEXP_GUEST_NUMBER_LIMIT, TA_REGEXP_GUEST_NUMBER_UNICODE, TA_REGEXP_GUEST_NUMBER_P, TA_REGEXP_GUEST_NUMBER_Q,
    TA_REGEXP_GUEST_NUMBER_CAPTURE, TA_REGEXP_GUEST_NUMBER_CAPTURES, TA_REGEXP_GUEST_NUMBER_COUNT
};

/* The phases. The first three are shared steps that go on at another phase, kept in the step word
 * (after): Set's outcome, exec read, exec's result. A phase that takes a ToString's outcome takes
 * a string; one that takes a ToNumber's takes a number or a primitive. */
enum {
    TA_REGEXP_GUEST_SET_DONE = 1, TA_REGEXP_GUEST_EXEC_GOT, TA_REGEXP_GUEST_EXEC_CALLED,
    TA_REGEXP_GUEST_START, TA_REGEXP_GUEST_STRING, TA_REGEXP_GUEST_CONSTRUCTOR_GOT, TA_REGEXP_GUEST_SPECIES_GOT,
    TA_REGEXP_GUEST_FLAGS_GOT, TA_REGEXP_GUEST_FLAGS, TA_REGEXP_GUEST_RETURN,
    TA_REGEXP_GUEST_SEARCH_PREVIOUS, TA_REGEXP_GUEST_SEARCH_RESET, TA_REGEXP_GUEST_SEARCH_EXECUTED,
    TA_REGEXP_GUEST_SEARCH_CURRENT, TA_REGEXP_GUEST_SEARCH_RESTORED,
    TA_REGEXP_GUEST_MATCH_NEXT, TA_REGEXP_GUEST_MATCH_EXECUTED, TA_REGEXP_GUEST_MATCH_TEXT_GOT, TA_REGEXP_GUEST_MATCH_TEXT,
    TA_REGEXP_GUEST_MATCH_INDEX_GOT, TA_REGEXP_GUEST_MATCH_INDEX,
    TA_REGEXP_GUEST_SPLIT_CONSTRUCTED, TA_REGEXP_GUEST_SPLIT_LIMIT, TA_REGEXP_GUEST_SPLIT_EMPTY, TA_REGEXP_GUEST_SPLIT_SET,
    TA_REGEXP_GUEST_SPLIT_EXECUTED, TA_REGEXP_GUEST_SPLIT_INDEX_GOT, TA_REGEXP_GUEST_SPLIT_INDEX,
    TA_REGEXP_GUEST_SPLIT_LENGTH_GOT, TA_REGEXP_GUEST_SPLIT_LENGTH, TA_REGEXP_GUEST_SPLIT_CAPTURE_GOT,
    TA_REGEXP_GUEST_MATCHALL_CONSTRUCTED, TA_REGEXP_GUEST_MATCHALL_INDEX_GOT, TA_REGEXP_GUEST_MATCHALL_INDEX,
    TA_REGEXP_GUEST_MATCHALL_SET,
    TA_REGEXP_GUEST_FLAG_GOT,
    TA_REGEXP_GUEST_PHASES = 64
};

static uint32_t ta_regexp_guest_step(unsigned method, unsigned after, unsigned phase)
{
    return (method * TA_REGEXP_GUEST_PHASES + after) * TA_REGEXP_GUEST_PHASES + phase;
}

static unsigned ta_regexp_guest_method_of(uint32_t step)
{
    return step / (TA_REGEXP_GUEST_PHASES * TA_REGEXP_GUEST_PHASES);
}

static bool ta_regexp_guest_steps_on(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* Goes on at a phase of the method with a value C has. */
typedef struct { unsigned method, phase; ta_binary64 value; } ta_regexp_guest_resume;

static bool ta_regexp_guest_go(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    return ta_regexp_guest_steps_on(state, driver,
        &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, ta_regexp_guest_step(resume->method, 0, resume->phase), resume->value});
}

/* A Get, a ToString or a ToNumber of a value, or a Set of lastIndex, whose outcome step takes. */
typedef struct { ta_binary64 object, key; uint32_t step; } ta_regexp_guest_read;
typedef struct { ta_binary64 value; uint32_t step; } ta_regexp_guest_conversion;

static bool ta_regexp_guest_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_read *read)
{
    ta_binary64 value;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){read->object, read->key, read->step, &value});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    if (ta_tag_kind(value.bits) == 0) {
        /* A built-in getter (RegExp.prototype's flags, source or a flag): a call of its native. */
        ta_accessor_descriptor pair;
        if (!ta_accessor_pair(state, value.bits, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, read->object, NULL, 0, read->step});
    }
    return ta_regexp_guest_steps_on(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, read->step, value});
}

static bool ta_regexp_guest_string(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_conversion *conversion)
{
    ta_binary64 value = conversion->value;
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (ta_object_type(kind))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
            ta_pack_value(TA_VOID, 0), &conversion->value, 1, conversion->step});
    if (kind != TA_STRING) {
        if (!ta_value_string(state, value)) return false;
        value = ta_pack_value(TA_STRING, ta_pop(state));
    }
    return ta_regexp_guest_steps_on(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, conversion->step, value});
}

/* ToNumber's part that may run guest code: Number of an object, a request; a primitive goes on as it
 * is, for ta_regexp_guest_number to convert. */
static bool ta_regexp_guest_numeric(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_conversion *conversion)
{
    if (ta_object_type(ta_tag_kind(conversion->value.bits)))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
            ta_pack_value(TA_VOID, 0), &conversion->value, 1, conversion->step});
    return ta_regexp_guest_steps_on(state, driver,
        &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, conversion->step, conversion->value});
}

/* ToNumber of a primitive in C (a BigInt or a Symbol a TypeError). */
static bool ta_regexp_guest_number(ta_tinyscript_executor *state, ta_binary64 value, double *number)
{
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    *number = ta_pop(state);
    return true;
}

/* ToLength (7.1.20) of a primitive. */
static bool ta_regexp_guest_length(ta_tinyscript_executor *state, ta_binary64 value, double *length)
{
    double number;
    if (!ta_regexp_guest_number(state, value, &number)) return false;
    *length = !(number > 0) ? 0 : number > 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)number;
    return true;
}

/* Set(object, "lastIndex", value, true): Reflect.set, whose false is a TypeError; then the method goes
 * on at after. */
typedef struct { ta_binary64 object; double value; unsigned method, after; } ta_regexp_guest_write;

static bool ta_regexp_guest_set(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_write *write)
{
    const ta_binary64 arguments[3] = {write->object, ta_pack_value(TA_STRING, TA_FIELD_LAST_INDEX), ta_pack_value(TA_NUMBER, write->value)};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET),
        ta_pack_value(TA_VOID, 0), arguments, 3, ta_regexp_guest_step(write->method, write->after, TA_REGEXP_GUEST_SET_DONE)});
}

/* RegExpExec(R, S) (22.2.7.1), R and S the operands; the method goes on at after with its result. */
static bool ta_regexp_guest_exec(ta_tinyscript_executor *state, ta_frame *driver, uint32_t step)
{
    unsigned method = ta_regexp_guest_method_of(step), after = step % TA_REGEXP_GUEST_PHASES;
    return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){driver->locals[TA_REGEXP_GUEST_R],
        ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)TA_NATIVE_PROTO_REGEXP_EXEC),
        ta_regexp_guest_step(method, after, TA_REGEXP_GUEST_EXEC_GOT)});
}

/* A string operand's units. */
static bool ta_regexp_guest_units(ta_tinyscript_executor *state, ta_binary64 string, ta_bytes *units)
{
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(string), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *units = view.units;
    return true;
}

/* Whether a string holds a unit. */
static bool ta_regexp_guest_holds(ta_bytes units, uint32_t unit)
{
    for (size_t index = 0; index + 1 < units.length; index += 2)
        if ((uint32_t)(units.data[index] | units.data[index + 1] << 8) == unit) return true;
    return false;
}

/* AdvanceStringIndex(S, index, unicode) (22.2.7.3), into *index. */
typedef struct { ta_binary64 text; bool unicode; } ta_regexp_guest_text;

static bool ta_regexp_guest_advance(ta_tinyscript_executor *state, const ta_regexp_guest_text *text, double *index)
{
    ta_bytes units;
    if (!ta_regexp_guest_units(state, text->text, &units)) return false;
    *index = *index + 1 >= (double)(units.length / 2) ? *index + 1 : (double)ta_regexp_advance(units, (uint32_t)*index, text->unicode);
    return true;
}

/* S's length in units. */
static bool ta_regexp_guest_size(ta_tinyscript_executor *state, const ta_frame *driver, double *size)
{
    ta_bytes units;
    if (!ta_regexp_guest_units(state, driver->locals[TA_REGEXP_GUEST_S], &units)) return false;
    *size = (double)(units.length / 2);
    return true;
}

/* An array's length; the arrays here are ones this driver made. */
static uint32_t ta_regexp_guest_count(const ta_tinyscript_executor *state, ta_binary64 array)
{
    const ta_array *payload = ta_array_at(state, ta_unpack_scalar(array));
    return payload ? payload->length : 0;
}

/* CreateDataPropertyOrThrow(A, ! ToString(length of A), value). */
static bool ta_regexp_guest_append(ta_tinyscript_executor *state, ta_binary64 array, ta_binary64 value)
{
    if (!ta_push_slot(state, array) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_regexp_guest_count(state, array))) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* S's units from start to end, appended to A. */
static bool ta_regexp_guest_piece(ta_tinyscript_executor *state, const ta_frame *driver, const ta_regexp_range *range)
{
    return ta_regexp_substring(state, range) &&
           ta_regexp_guest_append(state, driver->locals[TA_REGEXP_GUEST_ARRAY], ta_pop_slot(state));
}

/* A new array, as a value. */
static bool ta_regexp_guest_new_array(ta_tinyscript_executor *state, ta_binary64 *array)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *array = ta_pack_value(TA_ARRAY, ta_pop(state));
    return true;
}

/* split's numbers: an internal array of TA_REGEXP_GUEST_NUMBER_COUNT values, read and written in C. */
static bool ta_regexp_guest_numbers(ta_tinyscript_executor *state, ta_binary64 limit, ta_binary64 *numbers)
{
    if (!ta_regexp_guest_new_array(state, numbers)) return false;
    for (uint32_t index = 0; index < TA_REGEXP_GUEST_NUMBER_COUNT; ++index)
        if (!ta_regexp_guest_append(state, *numbers, index == TA_REGEXP_GUEST_NUMBER_LIMIT ? limit : ta_pack_value(TA_NUMBER, 0))) return false;
    return true;
}

static ta_binary64 ta_regexp_guest_number_at(const ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    const ta_array *payload = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_REGEXP_GUEST_NUMBERS]));
    return (ta_binary64){.bits = payload ? ta_array_element(state, payload, index) : ta_tag_prefix(TA_VOID)};
}

typedef struct { uint32_t index; double value; } ta_regexp_guest_number_write;

static bool ta_regexp_guest_set_number(ta_tinyscript_executor *state, const ta_frame *driver, ta_regexp_guest_number_write write)
{
    ta_binary64 numbers = driver->locals[TA_REGEXP_GUEST_NUMBERS];
    if (!ta_push_slot(state, numbers) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, write.index)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, write.value)) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

static double ta_regexp_guest_number_value(const ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    return ta_unpack_scalar(ta_regexp_guest_number_at(state, driver, index));
}

/* SameValue(left, right), as a C answer. */
static bool ta_regexp_guest_same(ta_tinyscript_executor *state, ta_operands operands, bool *same)
{
    if (!ta_same_value(state, operands.left, operands.right)) return false;
    *same = ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
    return true;
}

static ta_binary64 ta_regexp_guest_key(int32_t name)
{
    return ta_pack_value(TA_STRING, name);
}

/* The flags getter's next read, or its string once each flag getter is read. */
static bool ta_regexp_guest_flag(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    uint32_t flag = (uint32_t)ta_unpack_scalar(locals[TA_REGEXP_GUEST_FLAG]);
    if (flag < TA_REGEX_FLAG_GETTERS) {
        if (!ta_ascii_value(state, ta_text(ta_regexp_flag_names[flag]))) return false;
        ta_binary64 name = ta_pop_slot(state);
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){locals[TA_REGEXP_GUEST_R], name,
            ta_regexp_guest_step(TA_REGEXP_GUEST_FLAGS_GETTER, 0, TA_REGEXP_GUEST_FLAG_GOT)});
    }
    uint32_t letters = (uint32_t)ta_unpack_scalar(locals[TA_REGEXP_GUEST_LETTERS]);
    uint8_t text[TA_REGEX_FLAG_GETTERS];
    size_t length = 0;
    for (uint32_t bit = 0; bit < TA_REGEX_FLAG_GETTERS; ++bit)
        if (letters & (1u << bit)) text[length++] = ta_regexp_flag_letters[bit];
    if (!ta_ascii_value(state, (ta_bytes){text, length})) return false;
    return ta_driver_return(state, driver, ta_pop_slot(state));
}

/* split's loop from q: Set(splitter, "lastIndex", q) and RegExpExec while q < size, then the last
 * piece and A. */
static bool ta_regexp_guest_split_loop(ta_tinyscript_executor *state, ta_frame *driver)
{
    double size, p = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_P);
    double q = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_Q);
    if (!ta_regexp_guest_size(state, driver, &size)) return false;
    if (q < size)
        return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){driver->locals[TA_REGEXP_GUEST_R], q,
            TA_REGEXP_GUEST_SPLIT, TA_REGEXP_GUEST_SPLIT_SET});
    if (!ta_regexp_guest_piece(state, driver, &(ta_regexp_range){ta_unpack_scalar(driver->locals[TA_REGEXP_GUEST_S]), (uint32_t)p, (uint32_t)size}))
        return false;
    return ta_driver_return(state, driver, driver->locals[TA_REGEXP_GUEST_ARRAY]);
}

/* split's q moved past a position where nothing was split off, and the loop again. */
static bool ta_regexp_guest_split_advance(ta_tinyscript_executor *state, ta_frame *driver)
{
    double q = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_Q);
    bool unicode = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_UNICODE) != 0;
    if (!ta_regexp_guest_advance(state, &(ta_regexp_guest_text){driver->locals[TA_REGEXP_GUEST_S], unicode}, &q) ||
        !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_Q, q})) return false;
    return ta_regexp_guest_split_loop(state, driver);
}

/* Whether A has reached split's limit. */
static bool ta_regexp_guest_split_full(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return (double)ta_regexp_guest_count(state, driver->locals[TA_REGEXP_GUEST_ARRAY]) >=
           ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_LIMIT);
}

/* split's next capture of z, or q set to p and the loop again. */
static bool ta_regexp_guest_split_capture(ta_tinyscript_executor *state, ta_frame *driver)
{
    double capture = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_CAPTURE);
    if (capture <= ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_CAPTURES))
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){driver->locals[TA_REGEXP_GUEST_Z], ta_pack_value(TA_NUMBER, capture),
            ta_regexp_guest_step(TA_REGEXP_GUEST_SPLIT, 0, TA_REGEXP_GUEST_SPLIT_CAPTURE_GOT)});
    if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_Q,
            ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_P)})) return false;
    return ta_regexp_guest_split_loop(state, driver);
}

/* The method's steps once S is a string. */
static bool ta_regexp_guest_begin(ta_tinyscript_executor *state, ta_frame *driver, unsigned method)
{
    ta_binary64 regexp = driver->locals[TA_REGEXP_GUEST_R];
    if (method == TA_REGEXP_GUEST_SEARCH)
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
            ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SEARCH_PREVIOUS)});
    if (method == TA_REGEXP_GUEST_MATCH)
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_REGEX_FLAGS),
            ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_FLAGS_GOT)});
    /* split and matchAll: SpeciesConstructor(R, %RegExp%) (7.3.22). */
    return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_CONSTRUCTOR),
        ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_CONSTRUCTOR_GOT)});
}

/* SpeciesConstructor's answer: then ToString(Get(R, "flags")). */
static bool ta_regexp_guest_species(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    driver->locals[TA_REGEXP_GUEST_CONSTRUCTOR] = resume->value;
    return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){driver->locals[TA_REGEXP_GUEST_R],
        ta_regexp_guest_key(TA_FIELD_REGEX_FLAGS), ta_regexp_guest_step(resume->method, 0, TA_REGEXP_GUEST_FLAGS_GOT)});
}

/* The flags, a string: match's choice, split's and matchAll's Construct. */
static bool ta_regexp_guest_flags(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, flags = resume->value;
    unsigned method = resume->method;
    ta_bytes units;
    if (!ta_regexp_guest_units(state, flags, &units)) return false;
    bool unicode = ta_regexp_guest_holds(units, 'u') || ta_regexp_guest_holds(units, 'v');
    if (method == TA_REGEXP_GUEST_MATCH) {
        if (!ta_regexp_guest_holds(units, 'g')) return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_RETURN));
        locals[TA_REGEXP_GUEST_UNICODE] = ta_pack_value(TA_BOOLEAN, unicode);
        if (!ta_regexp_guest_new_array(state, &locals[TA_REGEXP_GUEST_ARRAY])) return false;
        return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){locals[TA_REGEXP_GUEST_R], 0, method, TA_REGEXP_GUEST_MATCH_NEXT});
    }
    if (method == TA_REGEXP_GUEST_SPLIT) {
        if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_UNICODE, unicode})) return false;
        if (!ta_regexp_guest_holds(units, 'y')) {
            uint32_t first = ta_stack_depth(state);
            if (!ta_push(state, ta_unpack_scalar(flags)) || !ta_push(state, (double)INT32_MIN + 1 + 'y') || !ta_join_text_parts(state, first))
                return false;
            flags = ta_pop_slot(state);
        }
    }
    locals[TA_REGEXP_GUEST_FLAGS_TEXT] = flags;
    const ta_binary64 arguments[2] = {locals[TA_REGEXP_GUEST_R], flags};
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){locals[TA_REGEXP_GUEST_CONSTRUCTOR], ta_pack_value(TA_VOID, 0),
        arguments, 2, ta_regexp_guest_step(method, 0,
            method == TA_REGEXP_GUEST_SPLIT ? TA_REGEXP_GUEST_SPLIT_CONSTRUCTED : TA_REGEXP_GUEST_MATCHALL_CONSTRUCTED)});
}

static bool ta_regexp_guest_search(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value, regexp = locals[TA_REGEXP_GUEST_R];
    unsigned method = resume->method;
    bool same;
    switch (resume->phase) {
        case TA_REGEXP_GUEST_SEARCH_PREVIOUS:
            locals[TA_REGEXP_GUEST_PREVIOUS] = value;
            if (!ta_regexp_guest_same(state, (ta_operands){value, ta_pack_value(TA_NUMBER, 0)}, &same)) return false;
            if (!same) return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){regexp, 0, method, TA_REGEXP_GUEST_SEARCH_RESET});
            /* fallthrough */
        case TA_REGEXP_GUEST_SEARCH_RESET:
            return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SEARCH_EXECUTED));
        case TA_REGEXP_GUEST_SEARCH_EXECUTED:
            locals[TA_REGEXP_GUEST_RESULT] = value;
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SEARCH_CURRENT)});
        case TA_REGEXP_GUEST_SEARCH_CURRENT: {
            ta_binary64 previous = locals[TA_REGEXP_GUEST_PREVIOUS];
            if (!ta_regexp_guest_same(state, (ta_operands){value, previous}, &same)) return false;
            if (!same) {
                /* Set(rx, "lastIndex", previousLastIndex, true): any value, so Reflect.set takes it as it is. */
                const ta_binary64 arguments[3] = {regexp, ta_regexp_guest_key(TA_FIELD_LAST_INDEX), previous};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET),
                    ta_pack_value(TA_VOID, 0), arguments, 3, ta_regexp_guest_step(method, TA_REGEXP_GUEST_SEARCH_RESTORED, TA_REGEXP_GUEST_SET_DONE)});
            }
        } /* fallthrough */
        case TA_REGEXP_GUEST_SEARCH_RESTORED: {
            ta_binary64 result = locals[TA_REGEXP_GUEST_RESULT];
            if (ta_tag_kind(result.bits) == TA_NULL) return ta_driver_return(state, driver, ta_pack_value(TA_NUMBER, -1));
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){result, ta_regexp_guest_key(TA_FIELD_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_RETURN)});
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

static bool ta_regexp_guest_match(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value, regexp = locals[TA_REGEXP_GUEST_R], array = locals[TA_REGEXP_GUEST_ARRAY];
    unsigned method = resume->method;
    switch (resume->phase) {
        case TA_REGEXP_GUEST_MATCH_NEXT:
            return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCH_EXECUTED));
        case TA_REGEXP_GUEST_MATCH_EXECUTED:
            if (ta_tag_kind(value.bits) == TA_NULL)
                return ta_driver_return(state, driver, ta_regexp_guest_count(state, array) ? array : ta_pack_value(TA_NULL, 0));
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){value, ta_pack_value(TA_NUMBER, 0),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCH_TEXT_GOT)});
        case TA_REGEXP_GUEST_MATCH_TEXT_GOT:
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCH_TEXT)});
        case TA_REGEXP_GUEST_MATCH_TEXT: {
            ta_bytes units;
            if (!ta_regexp_guest_append(state, array, value) || !ta_regexp_guest_units(state, value, &units)) return false;
            if (units.length)
                return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCH_EXECUTED));
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCH_INDEX_GOT)});
        }
        case TA_REGEXP_GUEST_MATCH_INDEX_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCH_INDEX)});
        case TA_REGEXP_GUEST_MATCH_INDEX: {
            double index;
            bool unicode = locals[TA_REGEXP_GUEST_UNICODE].bits == ta_pack_value(TA_BOOLEAN, 1).bits;
            if (!ta_regexp_guest_length(state, value, &index) ||
                !ta_regexp_guest_advance(state, &(ta_regexp_guest_text){locals[TA_REGEXP_GUEST_S], unicode}, &index)) return false;
            return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){regexp, index, method, TA_REGEXP_GUEST_MATCH_NEXT});
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

static bool ta_regexp_guest_split(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value;
    unsigned method = resume->method;
    switch (resume->phase) {
        case TA_REGEXP_GUEST_SPLIT_CONSTRUCTED: {
            locals[TA_REGEXP_GUEST_R] = value;
            ta_binary64 limit = ta_regexp_guest_number_at(state, driver, TA_REGEXP_GUEST_NUMBER_LIMIT);
            if (ta_tag_kind(limit.bits) == TA_VOID) limit = ta_pack_value(TA_NUMBER, 4294967295.0);
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){limit, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_LIMIT)});
        }
        case TA_REGEXP_GUEST_SPLIT_LIMIT: {
            double number, size;
            if (!ta_regexp_guest_number(state, value, &number) ||
                !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_LIMIT, ta_number_word(number)}) ||
                !ta_regexp_guest_size(state, driver, &size)) return false;
            if (ta_number_word(number) == 0) return ta_driver_return(state, driver, locals[TA_REGEXP_GUEST_ARRAY]);
            if (size == 0) return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_EMPTY));
            return ta_regexp_guest_split_loop(state, driver);
        }
        case TA_REGEXP_GUEST_SPLIT_EMPTY:
            if (ta_tag_kind(value.bits) == TA_NULL && !ta_regexp_guest_append(state, locals[TA_REGEXP_GUEST_ARRAY], locals[TA_REGEXP_GUEST_S])) return false;
            return ta_driver_return(state, driver, locals[TA_REGEXP_GUEST_ARRAY]);
        case TA_REGEXP_GUEST_SPLIT_SET:
            return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_EXECUTED));
        case TA_REGEXP_GUEST_SPLIT_EXECUTED:
            if (ta_tag_kind(value.bits) == TA_NULL) return ta_regexp_guest_split_advance(state, driver);
            locals[TA_REGEXP_GUEST_Z] = value;
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){locals[TA_REGEXP_GUEST_R], ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_INDEX_GOT)});
        case TA_REGEXP_GUEST_SPLIT_INDEX_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_INDEX)});
        case TA_REGEXP_GUEST_SPLIT_INDEX: {
            double end, size, p = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_P);
            double q = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_Q);
            if (!ta_regexp_guest_length(state, value, &end) || !ta_regexp_guest_size(state, driver, &size)) return false;
            if (end > size) end = size;
            if (end == p) return ta_regexp_guest_split_advance(state, driver);
            if (!ta_regexp_guest_piece(state, driver, &(ta_regexp_range){ta_unpack_scalar(locals[TA_REGEXP_GUEST_S]), (uint32_t)p, (uint32_t)q}))
                return false;
            if (ta_regexp_guest_split_full(state, driver)) return ta_driver_return(state, driver, locals[TA_REGEXP_GUEST_ARRAY]);
            if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_P, end})) return false;
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){locals[TA_REGEXP_GUEST_Z], ta_regexp_guest_key(TA_FIELD_LENGTH),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_LENGTH_GOT)});
        }
        case TA_REGEXP_GUEST_SPLIT_LENGTH_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPLIT_LENGTH)});
        case TA_REGEXP_GUEST_SPLIT_LENGTH: {
            double captures;
            if (!ta_regexp_guest_length(state, value, &captures) ||
                !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_CAPTURES, captures > 1 ? captures - 1 : 0}) ||
                !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_CAPTURE, 1})) return false;
            return ta_regexp_guest_split_capture(state, driver);
        }
        case TA_REGEXP_GUEST_SPLIT_CAPTURE_GOT:
            if (!ta_regexp_guest_append(state, locals[TA_REGEXP_GUEST_ARRAY], value)) return false;
            if (ta_regexp_guest_split_full(state, driver)) return ta_driver_return(state, driver, locals[TA_REGEXP_GUEST_ARRAY]);
            if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_NUMBER_CAPTURE,
                    ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_NUMBER_CAPTURE) + 1})) return false;
            return ta_regexp_guest_split_capture(state, driver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

static bool ta_regexp_guest_match_all(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value;
    unsigned method = resume->method;
    switch (resume->phase) {
        case TA_REGEXP_GUEST_MATCHALL_CONSTRUCTED:
            locals[TA_REGEXP_GUEST_MATCHER] = value;
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){locals[TA_REGEXP_GUEST_R], ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCHALL_INDEX_GOT)});
        case TA_REGEXP_GUEST_MATCHALL_INDEX_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_MATCHALL_INDEX)});
        case TA_REGEXP_GUEST_MATCHALL_INDEX: {
            double index;
            if (!ta_regexp_guest_length(state, value, &index)) return false;
            return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){locals[TA_REGEXP_GUEST_MATCHER], index, method, TA_REGEXP_GUEST_MATCHALL_SET});
        }
        case TA_REGEXP_GUEST_MATCHALL_SET: {
            ta_bytes units;
            if (!ta_regexp_guest_units(state, locals[TA_REGEXP_GUEST_FLAGS_TEXT], &units)) return false;
            bool global = ta_regexp_guest_holds(units, 'g'), unicode = ta_regexp_guest_holds(units, 'u') || ta_regexp_guest_holds(units, 'v');
            if (!ta_regexp_string_iterator(state, &(ta_regexp_iteration){locals[TA_REGEXP_GUEST_MATCHER],
                    ta_unpack_scalar(locals[TA_REGEXP_GUEST_S]), global, unicode})) return false;
            return ta_driver_return(state, driver, ta_pop_slot(state));
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

static bool ta_regexp_guest_steps_on(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 *locals = driver->locals, value = input->value;
    unsigned phase = input->step % TA_REGEXP_GUEST_PHASES, after = (input->step / TA_REGEXP_GUEST_PHASES) % TA_REGEXP_GUEST_PHASES;
    unsigned method = ta_regexp_guest_method_of(input->step);
    uint8_t kind = ta_tag_kind(value.bits);
    switch (phase) {
        case TA_REGEXP_GUEST_SET_DONE: {
            if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            if (ta_pop(state) == 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to read only property 'lastIndex'");
            return ta_regexp_guest_go(state, driver, &(ta_regexp_guest_resume){method, after, ta_pack_value(TA_VOID, 0)});
        }
        case TA_REGEXP_GUEST_EXEC_GOT: {
            /* A callable exec is called; otherwise R must be a RegExp, whose built-in exec runs. */
            ta_binary64 exec = ta_callable(value) ? value : ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){exec, locals[TA_REGEXP_GUEST_R], &locals[TA_REGEXP_GUEST_S], 1,
                ta_regexp_guest_step(method, after, TA_REGEXP_GUEST_EXEC_CALLED)});
        }
        case TA_REGEXP_GUEST_EXEC_CALLED:
            if (kind != TA_NULL && !ta_object_type(kind))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "The result of a RegExp exec must be an object or null");
            return ta_regexp_guest_go(state, driver, &(ta_regexp_guest_resume){method, after, value});
        case TA_REGEXP_GUEST_START:
            if (!ta_object_type(ta_tag_kind(locals[TA_REGEXP_GUEST_R].bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp method requires an object");
            if (method == TA_REGEXP_GUEST_FLAGS_GETTER) return ta_regexp_guest_flag(state, driver);
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){locals[TA_REGEXP_GUEST_S],
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_STRING)});
        case TA_REGEXP_GUEST_STRING:
            locals[TA_REGEXP_GUEST_S] = value;
            return ta_regexp_guest_begin(state, driver, method);
        case TA_REGEXP_GUEST_CONSTRUCTOR_GOT:
            if (kind == TA_VOID)
                return ta_regexp_guest_species(state, driver, &(ta_regexp_guest_resume){method, phase, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP)});
            if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp species constructor is not an object");
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_SPECIES),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_SPECIES_GOT)});
        case TA_REGEXP_GUEST_SPECIES_GOT:
            if (kind == TA_VOID || kind == TA_NULL) value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP);
            else if (!ta_require_constructor(state, value)) return false;
            return ta_regexp_guest_species(state, driver, &(ta_regexp_guest_resume){method, phase, value});
        case TA_REGEXP_GUEST_FLAGS_GOT:
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_FLAGS)});
        case TA_REGEXP_GUEST_FLAGS: return ta_regexp_guest_flags(state, driver, &(ta_regexp_guest_resume){method, phase, value});
        case TA_REGEXP_GUEST_RETURN: return ta_driver_return(state, driver, value);
        case TA_REGEXP_GUEST_FLAG_GOT: {
            uint32_t flag = (uint32_t)ta_unpack_scalar(locals[TA_REGEXP_GUEST_FLAG]);
            if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            if (ta_pop(state) != 0)
                locals[TA_REGEXP_GUEST_LETTERS] = ta_pack_value(TA_NUMBER, (double)((uint32_t)ta_unpack_scalar(locals[TA_REGEXP_GUEST_LETTERS]) | 1u << flag));
            locals[TA_REGEXP_GUEST_FLAG] = ta_pack_value(TA_NUMBER, flag + 1);
            return ta_regexp_guest_flag(state, driver);
        }
        default: break;
    }
    const ta_regexp_guest_resume resume = {method, phase, value};
    switch (method) {
        case TA_REGEXP_GUEST_SEARCH: return ta_regexp_guest_search(state, driver, &resume);
        case TA_REGEXP_GUEST_MATCH: return ta_regexp_guest_match(state, driver, &resume);
        case TA_REGEXP_GUEST_SPLIT: return ta_regexp_guest_split(state, driver, &resume);
        case TA_REGEXP_GUEST_MATCHALL: return ta_regexp_guest_match_all(state, driver, &resume);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_regexp_guest_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    return ta_regexp_guest_steps_on(state, driver, input);
}

bool ta_regexp_guest_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    unsigned method = call->id == TA_NATIVE_PROTO_REGEXP_SEARCH ? TA_REGEXP_GUEST_SEARCH :
        call->id == TA_NATIVE_PROTO_REGEXP_MATCH ? TA_REGEXP_GUEST_MATCH : call->id == TA_NATIVE_PROTO_REGEXP_SPLIT ? TA_REGEXP_GUEST_SPLIT :
        call->id == TA_NATIVE_PROTO_REGEXP_MATCHALL ? TA_REGEXP_GUEST_MATCHALL : TA_REGEXP_GUEST_FLAGS_GETTER;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {call->frame[0], call->count ? call->frame[2] : undefined, undefined, undefined, undefined, undefined, undefined};
    if (method == TA_REGEXP_GUEST_FLAGS_GETTER) {
        operands[TA_REGEXP_GUEST_LETTERS - 1] = ta_pack_value(TA_NUMBER, 0);
        operands[TA_REGEXP_GUEST_FLAG - 1] = ta_pack_value(TA_NUMBER, 0);
    } else if (method == TA_REGEXP_GUEST_SPLIT) {
        if (!ta_regexp_guest_new_array(state, &operands[TA_REGEXP_GUEST_ARRAY - 1]) ||
            !ta_push_slot(state, operands[TA_REGEXP_GUEST_ARRAY - 1]) ||
            !ta_regexp_guest_numbers(state, call->count > 1 ? call->frame[3] : undefined, &operands[TA_REGEXP_GUEST_NUMBERS - 1])) return false;
    }
    state->hot.value_count = call->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_REGEXP, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_START));
    return true;
}
