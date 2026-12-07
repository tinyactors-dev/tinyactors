/* RegExp.prototype's [Symbol.search], [Symbol.match], [Symbol.replace], [Symbol.split] and
 * [Symbol.matchAll] (ECMA-262 22.2.6), its flags getter and %RegExpStringIteratorPrototype%.next,
 * on a receiver whose steps run guest code, on the driver TA_DRIVER_REGEXP (docs/native-drivers.md):
 * a custom exec, a guest accessor, a Proxy, a species constructor. A RegExp whose steps C answers takes the C path instead (ta_regexp_protocol_plain,
 * builtin-regexp.c). Each Get is a ta_driver_get step, a built-in getter (flags, a flag) a request of
 * its native; each Set of lastIndex a request of Reflect.set; RegExpExec's call of exec a request;
 * ToString and ToNumber of an object requests of String and Number; SpeciesConstructor's Construct a
 * request. The strings and the arrays are made in C. */
#include "runtime.h"

typedef enum {
    TA_REGEXP_GUEST_SEARCH = 1, TA_REGEXP_GUEST_MATCH, TA_REGEXP_GUEST_SPLIT, TA_REGEXP_GUEST_MATCHALL, TA_REGEXP_GUEST_FLAGS_GETTER,
    TA_REGEXP_GUEST_REPLACE, TA_REGEXP_GUEST_ITERATOR, TA_REGEXP_GUEST_CONSTRUCT, TA_REGEXP_GUEST_INVOKE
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
enum { TA_REGEXP_GUEST_ITERATION = 3, TA_REGEXP_GUEST_MATCHED };
/* RegExp(pattern, flags): the pattern (R) and the flags (S), whether RegExp is constructed, whether
 * the pattern is a RegExp by IsRegExp, then P and F. */
enum { TA_REGEXP_GUEST_CONSTRUCTING = 3, TA_REGEXP_GUEST_REGEXP_LIKE, TA_REGEXP_GUEST_P, TA_REGEXP_GUEST_F };
/* String.prototype's match, matchAll and search on a pattern that is no object: the pattern, then the
 * RegExp RegExpCreate made of it (R), the string (S), the protocol method's symbol and the flags
 * RegExpCreate takes. */
enum { TA_REGEXP_GUEST_SYMBOL = 3, TA_REGEXP_GUEST_CREATE_FLAGS };
enum { TA_REGEXP_GUEST_TEMPLATE = 3, TA_REGEXP_GUEST_RESULTS = 5, TA_REGEXP_GUEST_PARTS, TA_REGEXP_GUEST_CAPTURES };
/* replace's numbers: whether it is global, whether matching is full Unicode, the result being
 * replaced, nextSourcePosition, the number of captures, the capture being read, the position, the
 * named captures, and where the template's scan for named references goes on. */
enum {
    TA_REGEXP_GUEST_REPLACE_GLOBAL, TA_REGEXP_GUEST_REPLACE_UNICODE, TA_REGEXP_GUEST_REPLACE_INDEX, TA_REGEXP_GUEST_REPLACE_NEXT,
    TA_REGEXP_GUEST_REPLACE_CAPTURES, TA_REGEXP_GUEST_REPLACE_CAPTURE, TA_REGEXP_GUEST_REPLACE_POSITION, TA_REGEXP_GUEST_REPLACE_GROUPS,
    TA_REGEXP_GUEST_REPLACE_SCAN, TA_REGEXP_GUEST_REPLACE_COUNT
};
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
    TA_REGEXP_GUEST_REPLACE_TEMPLATE, TA_REGEXP_GUEST_REPLACE_NEXT_EXEC, TA_REGEXP_GUEST_REPLACE_EXECUTED,
    TA_REGEXP_GUEST_REPLACE_ZERO_GOT, TA_REGEXP_GUEST_REPLACE_ZERO, TA_REGEXP_GUEST_REPLACE_INDEX_GOT, TA_REGEXP_GUEST_REPLACE_LAST_INDEX,
    TA_REGEXP_GUEST_REPLACE_LENGTH_GOT, TA_REGEXP_GUEST_REPLACE_LENGTH, TA_REGEXP_GUEST_REPLACE_MATCHED_GOT, TA_REGEXP_GUEST_REPLACE_MATCHED,
    TA_REGEXP_GUEST_REPLACE_POSITION_GOT, TA_REGEXP_GUEST_REPLACE_POSITION_NUMBER, TA_REGEXP_GUEST_REPLACE_CAPTURE_GOT,
    TA_REGEXP_GUEST_REPLACE_CAPTURE_TEXT, TA_REGEXP_GUEST_REPLACE_GROUPS_GOT, TA_REGEXP_GUEST_REPLACE_CALLED,
    TA_REGEXP_GUEST_REPLACE_NAMED_GOT, TA_REGEXP_GUEST_REPLACE_NAMED, TA_REGEXP_GUEST_REPLACE_REPLACEMENT,
    TA_REGEXP_GUEST_ITERATOR_EXECUTED, TA_REGEXP_GUEST_ITERATOR_TEXT_GOT, TA_REGEXP_GUEST_ITERATOR_TEXT, TA_REGEXP_GUEST_ITERATOR_INDEX_GOT,
    TA_REGEXP_GUEST_ITERATOR_INDEX, TA_REGEXP_GUEST_ITERATOR_SET,
    TA_REGEXP_GUEST_CONSTRUCT_MATCH_GOT, TA_REGEXP_GUEST_CONSTRUCT_CONSTRUCTOR_GOT, TA_REGEXP_GUEST_CONSTRUCT_SOURCE_GOT,
    TA_REGEXP_GUEST_CONSTRUCT_FLAGS_GOT, TA_REGEXP_GUEST_CONSTRUCT_PATTERN_TEXT, TA_REGEXP_GUEST_CONSTRUCT_FLAGS_TEXT,
    TA_REGEXP_GUEST_INVOKE_TEXT, TA_REGEXP_GUEST_INVOKE_CREATED, TA_REGEXP_GUEST_INVOKE_METHOD,
    TA_REGEXP_GUEST_PHASE_COUNT
};
/* The step word's fields: a phase and an after below TA_REGEXP_GUEST_PHASES each, and the method. */
enum { TA_REGEXP_GUEST_PHASES = 128 };
_Static_assert(TA_REGEXP_GUEST_PHASE_COUNT <= TA_REGEXP_GUEST_PHASES, "a RegExp driver phase fits the step word");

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

/* A string operand's view, in the caller's view: a one-character string's units are in the view
 * itself, so they last as long as it does. */
static bool ta_regexp_guest_units(ta_tinyscript_executor *state, ta_binary64 string, ta_string_view *view)
{
    if (!ta_string_view_at(state, ta_unpack_scalar(string), view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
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
    ta_string_view view;
    if (!ta_regexp_guest_units(state, text->text, &view)) return false;
    ta_bytes units = view.units;
    *index = *index + 1 >= (double)(units.length / 2) ? *index + 1 : (double)ta_regexp_advance(units, (uint32_t)*index, text->unicode);
    return true;
}

/* S's length in units. */
static bool ta_regexp_guest_size(ta_tinyscript_executor *state, const ta_frame *driver, double *size)
{
    ta_string_view view;
    if (!ta_regexp_guest_units(state, driver->locals[TA_REGEXP_GUEST_S], &view)) return false;
    *size = (double)(view.units.length / 2);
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

/* S's units from start to end, appended to an array. */
static bool ta_regexp_guest_piece(ta_tinyscript_executor *state, ta_binary64 array, const ta_regexp_range *range)
{
    return ta_regexp_substring(state, range) &&
           ta_regexp_guest_append(state, array, ta_pop_slot(state));
}

/* A new array, as a value. */
static bool ta_regexp_guest_new_array(ta_tinyscript_executor *state, ta_binary64 *array)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *array = ta_pack_value(TA_ARRAY, ta_pop(state));
    return true;
}

/* The numbers of split and replace: an internal array of count values, the first given, the rest 0,
 * read and written in C. */
typedef struct { ta_binary64 first; uint32_t count; } ta_regexp_guest_box;

static bool ta_regexp_guest_numbers(ta_tinyscript_executor *state, const ta_regexp_guest_box *box, ta_binary64 *numbers)
{
    if (!ta_regexp_guest_new_array(state, numbers)) return false;
    for (uint32_t index = 0; index < box->count; ++index)
        if (!ta_regexp_guest_append(state, *numbers, index ? ta_pack_value(TA_NUMBER, 0) : box->first)) return false;
    return true;
}

static ta_binary64 ta_regexp_guest_number_at(const ta_tinyscript_executor *state, const ta_frame *driver, uint32_t index)
{
    const ta_array *payload = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_REGEXP_GUEST_NUMBERS]));
    return (ta_binary64){.bits = payload ? ta_array_element(state, payload, index) : ta_tag_prefix(TA_VOID)};
}

typedef struct { uint32_t index; ta_binary64 value; } ta_regexp_guest_kept;

static bool ta_regexp_guest_keep(ta_tinyscript_executor *state, const ta_frame *driver, ta_regexp_guest_kept kept)
{
    ta_binary64 numbers = driver->locals[TA_REGEXP_GUEST_NUMBERS];
    if (!ta_push_slot(state, numbers) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, kept.index)) ||
        !ta_push_slot(state, kept.value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

typedef struct { uint32_t index; double value; } ta_regexp_guest_number_write;

static bool ta_regexp_guest_set_number(ta_tinyscript_executor *state, const ta_frame *driver, ta_regexp_guest_number_write write)
{
    return ta_regexp_guest_keep(state, driver, (ta_regexp_guest_kept){write.index, ta_pack_value(TA_NUMBER, write.value)});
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
    if (!ta_regexp_guest_piece(state, driver->locals[TA_REGEXP_GUEST_ARRAY], &(ta_regexp_range){ta_unpack_scalar(driver->locals[TA_REGEXP_GUEST_S]), (uint32_t)p, (uint32_t)size}))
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
    if (method == TA_REGEXP_GUEST_REPLACE) {
        /* replaceValue, unless it is a function, is ToString'd before the flags are read. */
        ta_binary64 template = driver->locals[TA_REGEXP_GUEST_TEMPLATE];
        uint32_t step = ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_TEMPLATE);
        if (ta_callable(template))
            return ta_regexp_guest_steps_on(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, step, template});
        return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){template, step});
    }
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
    ta_string_view view;
    if (!ta_regexp_guest_units(state, flags, &view)) return false;
    ta_bytes units = view.units;
    bool unicode = ta_regexp_guest_holds(units, 'u') || ta_regexp_guest_holds(units, 'v');
    if (method == TA_REGEXP_GUEST_MATCH) {
        if (!ta_regexp_guest_holds(units, 'g')) return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_RETURN));
        locals[TA_REGEXP_GUEST_UNICODE] = ta_pack_value(TA_BOOLEAN, unicode);
        if (!ta_regexp_guest_new_array(state, &locals[TA_REGEXP_GUEST_ARRAY])) return false;
        return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){locals[TA_REGEXP_GUEST_R], 0, method, TA_REGEXP_GUEST_MATCH_NEXT});
    }
    if (method == TA_REGEXP_GUEST_REPLACE) {
        bool global = ta_regexp_guest_holds(units, 'g');
        if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_GLOBAL, global}) ||
            !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_UNICODE, unicode}) ||
            !ta_regexp_guest_new_array(state, &locals[TA_REGEXP_GUEST_RESULTS])) return false;
        if (global)
            return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){locals[TA_REGEXP_GUEST_R], 0, method, TA_REGEXP_GUEST_REPLACE_NEXT_EXEC});
        return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_EXECUTED));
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
    ta_binary64 constructor = locals[TA_REGEXP_GUEST_CONSTRUCTOR];
    if (!ta_construct_receiver(state, constructor, constructor)) return false;
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){constructor, ta_pop_slot(state),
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
            ta_string_view view;
            if (!ta_regexp_guest_append(state, array, value) || !ta_regexp_guest_units(state, value, &view)) return false;
            if (view.units.length)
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
            if (!ta_regexp_guest_piece(state, locals[TA_REGEXP_GUEST_ARRAY], &(ta_regexp_range){ta_unpack_scalar(locals[TA_REGEXP_GUEST_S]), (uint32_t)p, (uint32_t)q}))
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
            ta_string_view view;
            if (!ta_regexp_guest_units(state, locals[TA_REGEXP_GUEST_FLAGS_TEXT], &view)) return false;
            ta_bytes units = view.units;
            bool global = ta_regexp_guest_holds(units, 'g'), unicode = ta_regexp_guest_holds(units, 'u') || ta_regexp_guest_holds(units, 'v');
            if (!ta_regexp_string_iterator(state, &(ta_regexp_iteration){locals[TA_REGEXP_GUEST_MATCHER],
                    ta_unpack_scalar(locals[TA_REGEXP_GUEST_S]), global, unicode})) return false;
            return ta_driver_return(state, driver, ta_pop_slot(state));
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* A token of GetSubstitution's template (22.1.3.19.1) from index: text up to the next $, or a $
 * replacement: $$, $&, $`, $', $n or $nn (a capture index below the number of captures m), or $<name>
 * when there are named captures. A $ that starts none of these is text. */
typedef enum {
    TA_REGEXP_GUEST_TOKEN_TEXT, TA_REGEXP_GUEST_TOKEN_DOLLAR, TA_REGEXP_GUEST_TOKEN_MATCHED, TA_REGEXP_GUEST_TOKEN_BEFORE,
    TA_REGEXP_GUEST_TOKEN_AFTER, TA_REGEXP_GUEST_TOKEN_CAPTURE, TA_REGEXP_GUEST_TOKEN_NAMED
} ta_regexp_guest_token_kind;
typedef struct { ta_regexp_guest_token_kind kind; size_t length; uint32_t capture; } ta_regexp_guest_token;
typedef struct { ta_bytes units; double captures; bool named; } ta_regexp_guest_template;

static uint32_t ta_regexp_guest_unit(ta_bytes units, size_t index)
{
    return 2 * index + 1 < units.length ? (uint32_t)units.data[2 * index] | (uint32_t)units.data[2 * index + 1] << 8 : 0;
}

static ta_regexp_guest_token ta_regexp_guest_next_token(const ta_regexp_guest_template *template, size_t index)
{
    ta_bytes units = template->units;
    size_t count = units.length / 2;
    if (ta_regexp_guest_unit(units, index) != '$' || index + 1 >= count) {
        size_t end = index + 1;
        while (end < count && ta_regexp_guest_unit(units, end) != '$') ++end;
        return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_TEXT, end - index, 0};
    }
    uint32_t next = ta_regexp_guest_unit(units, index + 1);
    if (next == '$') return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_DOLLAR, 2, 0};
    if (next == '&') return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_MATCHED, 2, 0};
    if (next == '`') return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_BEFORE, 2, 0};
    if (next == '\'') return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_AFTER, 2, 0};
    if (next >= '0' && next <= '9') {
        uint32_t second = index + 2 < count ? ta_regexp_guest_unit(units, index + 2) : 0, capture = next - '0';
        size_t length = 2;
        if (second >= '0' && second <= '9') {
            /* Two digits, unless they name no capture: then one. */
            uint32_t two = capture * 10 + second - '0';
            if ((double)two <= template->captures) { capture = two; length = 3; }
        }
        if (capture >= 1 && (double)capture <= template->captures) return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_CAPTURE, length, capture};
        return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_TEXT, length, 0};
    }
    if (next == '<' && template->named) {
        size_t close = index + 2;
        while (close < count && ta_regexp_guest_unit(units, close) != '>') ++close;
        if (close < count) return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_NAMED, close + 1 - index, 0};
        return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_TEXT, 2, 0};
    }
    return (ta_regexp_guest_token){TA_REGEXP_GUEST_TOKEN_TEXT, 1, 0};
}

/* An element of an array this driver made. */
static ta_binary64 ta_regexp_guest_element(const ta_tinyscript_executor *state, ta_binary64 array, uint32_t index)
{
    const ta_array *payload = ta_array_at(state, ta_unpack_scalar(array));
    return (ta_binary64){.bits = payload ? ta_array_element(state, payload, index) : ta_tag_prefix(TA_VOID)};
}

/* A string element's units, none for undefined. */
static bool ta_regexp_guest_element_units(ta_tinyscript_executor *state, ta_binary64 value, ta_string_view *view)
{
    *view = (ta_string_view){0};
    return ta_tag_kind(value.bits) != TA_STRING || ta_regexp_guest_units(state, value, view);
}

/* The replacement's text, written: the template with each token replaced; captures holds matched,
 * the m captures, then each named reference's value in the template's order. */
static bool ta_regexp_guest_compose(ta_tinyscript_executor *state, const ta_frame *driver, ta_writer *out)
{
    const ta_binary64 *locals = driver->locals;
    ta_binary64 captures = locals[TA_REGEXP_GUEST_CAPTURES];
    double count = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_CAPTURES);
    double position = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_POSITION);
    bool named = ta_tag_kind(ta_regexp_guest_number_at(state, driver, TA_REGEXP_GUEST_REPLACE_GROUPS).bits) != TA_VOID;
    ta_string_view text_view, template_view, matched_view, piece_view;
    if (!ta_regexp_guest_units(state, locals[TA_REGEXP_GUEST_TEMPLATE], &template_view) ||
        !ta_regexp_guest_units(state, locals[TA_REGEXP_GUEST_S], &text_view) ||
        !ta_regexp_guest_element_units(state, ta_regexp_guest_element(state, captures, 0), &matched_view)) return false;
    ta_bytes text = text_view.units, template = template_view.units, matched = matched_view.units;
    size_t length = text.length / 2, at = position > (double)length ? length : (size_t)position;
    size_t tail = at + matched.length / 2 > length ? length : at + matched.length / 2;
    uint32_t reference = (uint32_t)count + 1;
    const ta_regexp_guest_template scan = {template, count, named};
    for (size_t index = 0; index < template.length / 2;) {
        ta_regexp_guest_token token = ta_regexp_guest_next_token(&scan, index);
        ta_bytes piece = {template.data + 2 * index, 2 * token.length};
        if (token.kind == TA_REGEXP_GUEST_TOKEN_DOLLAR) piece.length = 2;
        else if (token.kind == TA_REGEXP_GUEST_TOKEN_MATCHED) piece = matched;
        else if (token.kind == TA_REGEXP_GUEST_TOKEN_BEFORE) piece = (ta_bytes){text.data, 2 * at};
        else if (token.kind == TA_REGEXP_GUEST_TOKEN_AFTER) piece = (ta_bytes){text.data + 2 * tail, 2 * (length - tail)};
        else if (token.kind == TA_REGEXP_GUEST_TOKEN_CAPTURE || token.kind == TA_REGEXP_GUEST_TOKEN_NAMED) {
            uint32_t element = token.kind == TA_REGEXP_GUEST_TOKEN_CAPTURE ? token.capture : reference++;
            if (!ta_regexp_guest_element_units(state, ta_regexp_guest_element(state, captures, element), &piece_view)) return false;
            piece = piece_view.units;
        }
        ta_write(out, piece);
        index += token.length;
    }
    return true;
}

/* GetSubstitution's result, once each named reference is read: the replacement. */
static bool ta_regexp_guest_substitute(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        if (!ta_regexp_guest_compose(state, driver, &builder.writer)) return false;
    } while (ta_text_again(state, &builder));
    if (!ta_end_text(state, &builder)) return false;
    return ta_regexp_guest_go(state, driver, &(ta_regexp_guest_resume){TA_REGEXP_GUEST_REPLACE, TA_REGEXP_GUEST_REPLACE_REPLACEMENT,
        ta_pack_value(TA_STRING, ta_pop(state))});
}

/* The template's next named reference read from the named captures, or the substitution. */
static bool ta_regexp_guest_named(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 groups = ta_regexp_guest_number_at(state, driver, TA_REGEXP_GUEST_REPLACE_GROUPS);
    ta_string_view view;
    if (!ta_regexp_guest_units(state, driver->locals[TA_REGEXP_GUEST_TEMPLATE], &view)) return false;
    ta_bytes template = view.units;
    const ta_regexp_guest_template scan = {template, ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_CAPTURES),
        ta_tag_kind(groups.bits) != TA_VOID};
    for (size_t index = (size_t)ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_SCAN); index < template.length / 2;) {
        ta_regexp_guest_token token = ta_regexp_guest_next_token(&scan, index);
        index += token.length;
        if (token.kind != TA_REGEXP_GUEST_TOKEN_NAMED) continue;
        if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_SCAN, (double)index}) ||
            !ta_regexp_substring(state, &(ta_regexp_range){ta_unpack_scalar(driver->locals[TA_REGEXP_GUEST_TEMPLATE]),
                (uint32_t)(index - token.length + 2), (uint32_t)(index - 1)})) return false;
        ta_binary64 name = ta_pop_slot(state);
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){groups, name,
            ta_regexp_guest_step(TA_REGEXP_GUEST_REPLACE, 0, TA_REGEXP_GUEST_REPLACE_NAMED_GOT)});
    }
    return ta_regexp_guest_substitute(state, driver);
}

/* The next result's replacement, or, past the last, the accumulated result with the rest of S. */
static bool ta_regexp_guest_replace_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals;
    uint32_t index = (uint32_t)ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_INDEX);
    if (index < ta_regexp_guest_count(state, locals[TA_REGEXP_GUEST_RESULTS]))
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){ta_regexp_guest_element(state, locals[TA_REGEXP_GUEST_RESULTS], index),
            ta_regexp_guest_key(TA_FIELD_LENGTH), ta_regexp_guest_step(TA_REGEXP_GUEST_REPLACE, 0, TA_REGEXP_GUEST_REPLACE_LENGTH_GOT)});
    double size, next = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_NEXT);
    if (!ta_regexp_guest_size(state, driver, &size)) return false;
    if (next < size && !ta_regexp_guest_piece(state, locals[TA_REGEXP_GUEST_PARTS], &(ta_regexp_range){ta_unpack_scalar(locals[TA_REGEXP_GUEST_S]), (uint32_t)next, (uint32_t)size}))
        return false;
    ta_binary64 parts = locals[TA_REGEXP_GUEST_PARTS];
    uint32_t first = ta_stack_depth(state), count = ta_regexp_guest_count(state, parts);
    for (uint32_t part = 0; part < count; ++part)
        if (!ta_push(state, ta_unpack_scalar(ta_regexp_guest_element(state, parts, part)))) return false;
    if (!ta_join_text_parts(state, first)) return false;
    return ta_driver_return(state, driver, ta_pop_slot(state));
}

/* The current result's next capture read, or its groups. */
static bool ta_regexp_guest_replace_capture(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 result = ta_regexp_guest_element(state, driver->locals[TA_REGEXP_GUEST_RESULTS],
        (uint32_t)ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_INDEX));
    double capture = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_CAPTURE);
    if (capture <= ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_CAPTURES))
        return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){result, ta_pack_value(TA_NUMBER, capture),
            ta_regexp_guest_step(TA_REGEXP_GUEST_REPLACE, 0, TA_REGEXP_GUEST_REPLACE_CAPTURE_GOT)});
    return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){result, ta_regexp_guest_key(TA_FIELD_GROUPS),
        ta_regexp_guest_step(TA_REGEXP_GUEST_REPLACE, 0, TA_REGEXP_GUEST_REPLACE_GROUPS_GOT)});
}

/* A value appended to the current result's captures. */
static bool ta_regexp_guest_capture(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    return ta_regexp_guest_append(state, driver->locals[TA_REGEXP_GUEST_CAPTURES], value);
}

/* The named captures read: the replacement function's call, or GetSubstitution's named reads. */
static bool ta_regexp_guest_groups(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 groups)
{
    ta_binary64 *locals = driver->locals, function = locals[TA_REGEXP_GUEST_TEMPLATE];
    uint8_t kind = ta_tag_kind(groups.bits);
    if (ta_callable(function)) {
        /* replacerArgs: matched, the captures, the position, S, and the groups unless undefined. */
        ta_binary64 arguments, captures = locals[TA_REGEXP_GUEST_CAPTURES];
        if (!ta_regexp_guest_new_array(state, &arguments) || !ta_push_slot(state, arguments)) return false;
        uint32_t count = ta_regexp_guest_count(state, captures);
        for (uint32_t index = 0; index < count; ++index)
            if (!ta_regexp_guest_append(state, arguments, ta_regexp_guest_element(state, captures, index))) return false;
        if (!ta_regexp_guest_append(state, arguments, ta_regexp_guest_number_at(state, driver, TA_REGEXP_GUEST_REPLACE_POSITION)) ||
            !ta_regexp_guest_append(state, arguments, locals[TA_REGEXP_GUEST_S]) ||
            (kind != TA_VOID && !ta_regexp_guest_append(state, arguments, groups))) return false;
        ta_drop(state, 1);
        const ta_binary64 apply[2] = {ta_pack_value(TA_VOID, 0), arguments};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_APPLY), function,
            apply, 2, ta_regexp_guest_step(TA_REGEXP_GUEST_REPLACE, 0, TA_REGEXP_GUEST_REPLACE_CALLED)});
    }
    if (kind != TA_VOID && !ta_object_type(kind)) {
        /* ToObject(namedCaptures). */
        if (kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert null to an object");
        if (!ta_box_object(state, groups, TA_BOX_TO_OBJECT)) return false;
        groups = ta_pop_slot(state);
    }
    if (!ta_regexp_guest_keep(state, driver, (ta_regexp_guest_kept){TA_REGEXP_GUEST_REPLACE_GROUPS, groups}) ||
        !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_SCAN, 0})) return false;
    return ta_regexp_guest_named(state, driver);
}

static bool ta_regexp_guest_replace(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value, regexp = locals[TA_REGEXP_GUEST_R];
    unsigned method = resume->method;
    switch (resume->phase) {
        case TA_REGEXP_GUEST_REPLACE_TEMPLATE:
            locals[TA_REGEXP_GUEST_TEMPLATE] = value;
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_REGEX_FLAGS),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_FLAGS_GOT)});
        case TA_REGEXP_GUEST_REPLACE_NEXT_EXEC:
            return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_EXECUTED));
        case TA_REGEXP_GUEST_REPLACE_EXECUTED:
            if (ta_tag_kind(value.bits) != TA_NULL) {
                if (!ta_regexp_guest_append(state, locals[TA_REGEXP_GUEST_RESULTS], value)) return false;
                if (ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_GLOBAL) != 0)
                    return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){value, ta_pack_value(TA_NUMBER, 0),
                        ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_ZERO_GOT)});
            }
            if (!ta_regexp_guest_new_array(state, &locals[TA_REGEXP_GUEST_PARTS])) return false;
            return ta_regexp_guest_replace_next(state, driver);
        case TA_REGEXP_GUEST_REPLACE_ZERO_GOT:
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_ZERO)});
        case TA_REGEXP_GUEST_REPLACE_ZERO: {
            ta_string_view view;
            if (!ta_regexp_guest_units(state, value, &view)) return false;
            if (view.units.length) return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_EXECUTED));
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_INDEX_GOT)});
        }
        case TA_REGEXP_GUEST_REPLACE_INDEX_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_LAST_INDEX)});
        case TA_REGEXP_GUEST_REPLACE_LAST_INDEX: {
            double index;
            bool unicode = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_UNICODE) != 0;
            if (!ta_regexp_guest_length(state, value, &index) ||
                !ta_regexp_guest_advance(state, &(ta_regexp_guest_text){locals[TA_REGEXP_GUEST_S], unicode}, &index)) return false;
            return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){regexp, index, method, TA_REGEXP_GUEST_REPLACE_NEXT_EXEC});
        }
        case TA_REGEXP_GUEST_REPLACE_LENGTH_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_LENGTH)});
        case TA_REGEXP_GUEST_REPLACE_LENGTH: {
            double length;
            if (!ta_regexp_guest_length(state, value, &length) ||
                !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_CAPTURES, length > 1 ? length - 1 : 0}))
                return false;
            ta_binary64 result = ta_regexp_guest_element(state, locals[TA_REGEXP_GUEST_RESULTS],
                (uint32_t)ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_INDEX));
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){result, ta_pack_value(TA_NUMBER, 0),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_MATCHED_GOT)});
        }
        case TA_REGEXP_GUEST_REPLACE_MATCHED_GOT:
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_MATCHED)});
        case TA_REGEXP_GUEST_REPLACE_MATCHED: {
            if (!ta_regexp_guest_new_array(state, &locals[TA_REGEXP_GUEST_CAPTURES]) || !ta_regexp_guest_capture(state, driver, value)) return false;
            ta_binary64 result = ta_regexp_guest_element(state, locals[TA_REGEXP_GUEST_RESULTS],
                (uint32_t)ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_INDEX));
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){result, ta_regexp_guest_key(TA_FIELD_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_POSITION_GOT)});
        }
        case TA_REGEXP_GUEST_REPLACE_POSITION_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_POSITION_NUMBER)});
        case TA_REGEXP_GUEST_REPLACE_POSITION_NUMBER: {
            /* position: ToIntegerOrInfinity, clamped between 0 and the length of S. */
            double number, size;
            if (!ta_regexp_guest_number(state, value, &number) || !ta_regexp_guest_size(state, driver, &size)) return false;
            double position = !(number > 0) ? 0 : number > size ? size : (double)(uint64_t)number;
            if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_POSITION, position}) ||
                !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_CAPTURE, 1})) return false;
            return ta_regexp_guest_replace_capture(state, driver);
        }
        case TA_REGEXP_GUEST_REPLACE_CAPTURE_GOT:
            if (ta_tag_kind(value.bits) != TA_VOID)
                return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_CAPTURE_TEXT)});
            /* fallthrough: undefined is kept as it is */
        case TA_REGEXP_GUEST_REPLACE_CAPTURE_TEXT:
            if (!ta_regexp_guest_capture(state, driver, value) ||
                !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_CAPTURE,
                    ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_CAPTURE) + 1})) return false;
            return ta_regexp_guest_replace_capture(state, driver);
        case TA_REGEXP_GUEST_REPLACE_GROUPS_GOT: return ta_regexp_guest_groups(state, driver, value);
        case TA_REGEXP_GUEST_REPLACE_CALLED:
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_REPLACEMENT)});
        case TA_REGEXP_GUEST_REPLACE_NAMED_GOT:
            if (ta_tag_kind(value.bits) != TA_VOID)
                return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_REPLACE_NAMED)});
            /* fallthrough: undefined is kept as it is, an empty replacement */
        case TA_REGEXP_GUEST_REPLACE_NAMED:
            if (!ta_regexp_guest_capture(state, driver, value)) return false;
            return ta_regexp_guest_named(state, driver);
        case TA_REGEXP_GUEST_REPLACE_REPLACEMENT: {
            /* Accumulated when position >= nextSourcePosition: S from there to position, then the replacement. */
            double position = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_POSITION);
            double next = ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_NEXT);
            uint32_t index = (uint32_t)ta_regexp_guest_number_value(state, driver, TA_REGEXP_GUEST_REPLACE_INDEX);
            if (position >= next) {
                ta_string_view matched;
                if (!ta_regexp_guest_element_units(state, ta_regexp_guest_element(state, locals[TA_REGEXP_GUEST_CAPTURES], 0), &matched) ||
                    !ta_regexp_guest_piece(state, locals[TA_REGEXP_GUEST_PARTS], &(ta_regexp_range){ta_unpack_scalar(locals[TA_REGEXP_GUEST_S]), (uint32_t)next, (uint32_t)position}) ||
                    !ta_regexp_guest_append(state, locals[TA_REGEXP_GUEST_PARTS], value) ||
                    !ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_NEXT,
                        position + (double)(matched.units.length / 2)})) return false;
            }
            if (!ta_regexp_guest_set_number(state, driver, (ta_regexp_guest_number_write){TA_REGEXP_GUEST_REPLACE_INDEX, index + 1})) return false;
            return ta_regexp_guest_replace_next(state, driver);
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* The RegExp String Iterator's state, which a step changes. */
static ta_iterator *ta_regexp_guest_iteration(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(driver->locals[TA_REGEXP_GUEST_ITERATION]));
    return object ? object->value.iterator : NULL;
}

/* { value: the match, done: false }, the step's result. */
static bool ta_regexp_guest_iterated(ta_tinyscript_executor *state, ta_frame *driver)
{
    if (!ta_iteration_result(state, driver->locals[TA_REGEXP_GUEST_MATCHED], false)) return false;
    return ta_driver_return(state, driver, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* %RegExpStringIteratorPrototype%.next (22.2.9.2.1) past its checks, R its matcher and S its string. */
static bool ta_regexp_guest_iterator(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value, regexp = locals[TA_REGEXP_GUEST_R];
    unsigned method = resume->method;
    ta_iterator *iterator = ta_regexp_guest_iteration(state, driver);
    if (!iterator) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    switch (resume->phase) {
        case TA_REGEXP_GUEST_ITERATOR_EXECUTED:
            if (ta_tag_kind(value.bits) == TA_NULL) {
                iterator->done = true;
                iterator->current = ta_tag_prefix(TA_VOID);
                if (!ta_iteration_result(state, ta_pack_value(TA_VOID, 0), true)) return false;
                return ta_driver_return(state, driver, ta_pack_value(TA_RECORD, ta_pop(state)));
            }
            locals[TA_REGEXP_GUEST_MATCHED] = value;
            if (!(iterator->table.hint & TA_REGEXP_STRING_GLOBAL)) {
                iterator->table.hint |= TA_REGEXP_STRING_LAST; /* Done after this match. */
                return ta_regexp_guest_iterated(state, driver);
            }
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){value, ta_pack_value(TA_NUMBER, 0),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_ITERATOR_TEXT_GOT)});
        case TA_REGEXP_GUEST_ITERATOR_TEXT_GOT:
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_ITERATOR_TEXT)});
        case TA_REGEXP_GUEST_ITERATOR_TEXT: {
            ta_string_view view;
            if (!ta_regexp_guest_units(state, value, &view)) return false;
            if (view.units.length) return ta_regexp_guest_iterated(state, driver);
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){regexp, ta_regexp_guest_key(TA_FIELD_LAST_INDEX),
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_ITERATOR_INDEX_GOT)});
        }
        case TA_REGEXP_GUEST_ITERATOR_INDEX_GOT:
            return ta_regexp_guest_numeric(state, driver, &(ta_regexp_guest_conversion){value, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_ITERATOR_INDEX)});
        case TA_REGEXP_GUEST_ITERATOR_INDEX: {
            double index;
            bool unicode = (iterator->table.hint & TA_REGEXP_STRING_UNICODE) != 0;
            if (!ta_regexp_guest_length(state, value, &index) ||
                !ta_regexp_guest_advance(state, &(ta_regexp_guest_text){locals[TA_REGEXP_GUEST_S], unicode}, &index)) return false;
            return ta_regexp_guest_set(state, driver, &(ta_regexp_guest_write){regexp, index, method, TA_REGEXP_GUEST_ITERATOR_SET});
        }
        case TA_REGEXP_GUEST_ITERATOR_SET: return ta_regexp_guest_iterated(state, driver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* RegExp(pattern, flags) (22.2.4.1): IsRegExp(pattern) (7.2.8), a read of @@match. */
static bool ta_regexp_guest_is_regexp(ta_tinyscript_executor *state, ta_frame *driver)
{
    return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){driver->locals[TA_REGEXP_GUEST_R],
        ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_MATCH), ta_regexp_guest_step(TA_REGEXP_GUEST_CONSTRUCT, 0, TA_REGEXP_GUEST_CONSTRUCT_MATCH_GOT)});
}

/* P and F chosen: RegExpInitialize's ToString of each, then RegExp of the two strings, which C
 * answers: a RegExp of %RegExp.prototype%, as the new target is RegExp itself. */
static bool ta_regexp_guest_initialize(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 pattern = driver->locals[TA_REGEXP_GUEST_P];
    uint32_t step = ta_regexp_guest_step(TA_REGEXP_GUEST_CONSTRUCT, 0, TA_REGEXP_GUEST_CONSTRUCT_PATTERN_TEXT);
    if (ta_tag_kind(pattern.bits) == TA_VOID)
        return ta_regexp_guest_steps_on(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, step, ta_pack_value(TA_STRING, INT32_MIN)});
    return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){pattern, step});
}

/* RegExp(pattern, flags) through guest code, and String.prototype's Invoke of a RegExp it creates
 * (TA_REGEXP_GUEST_INVOKE), which ends in a call of RegExp too. */
static bool ta_regexp_guest_construct(ta_tinyscript_executor *state, ta_frame *driver, const ta_regexp_guest_resume *resume)
{
    ta_binary64 *locals = driver->locals, value = resume->value, pattern = locals[TA_REGEXP_GUEST_R], flags = locals[TA_REGEXP_GUEST_S];
    unsigned method = resume->method;
    bool absent = ta_tag_kind(flags.bits) == TA_VOID;
    switch (resume->phase) {
        case TA_REGEXP_GUEST_CONSTRUCT_MATCH_GOT: {
            bool like;
            if (ta_tag_kind(value.bits) == TA_VOID) like = ta_regexp_descriptor(state, pattern) != 0;
            else {
                if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
                like = ta_pop(state) != 0;
            }
            locals[TA_REGEXP_GUEST_REGEXP_LIKE] = ta_pack_value(TA_BOOLEAN, like);
            /* Called with a RegExp and no flags: the pattern itself when its constructor is RegExp. */
            if (like && absent && locals[TA_REGEXP_GUEST_CONSTRUCTING].bits != ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){pattern, ta_regexp_guest_key(TA_FIELD_CONSTRUCTOR),
                    ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_CONSTRUCT_CONSTRUCTOR_GOT)});
        } /* fallthrough */
        case TA_REGEXP_GUEST_CONSTRUCT_CONSTRUCTOR_GOT: {
            if (resume->phase == TA_REGEXP_GUEST_CONSTRUCT_CONSTRUCTOR_GOT && value.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP).bits)
                return ta_driver_return(state, driver, pattern);
            uint32_t descriptor = ta_regexp_descriptor(state, pattern);
            if (descriptor) {
                locals[TA_REGEXP_GUEST_P] = (ta_binary64){.bits = ta_regexp_fact(state, descriptor, TA_REGEXP_FACT_SOURCE)};
                locals[TA_REGEXP_GUEST_F] = absent ? (ta_binary64){.bits = ta_regexp_fact(state, descriptor, TA_REGEXP_FACT_FLAGS)} : flags;
                return ta_regexp_guest_initialize(state, driver);
            }
            if (locals[TA_REGEXP_GUEST_REGEXP_LIKE].bits == ta_pack_value(TA_BOOLEAN, 1).bits)
                return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){pattern, ta_regexp_guest_key(TA_FIELD_REGEX_SOURCE),
                    ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_CONSTRUCT_SOURCE_GOT)});
            locals[TA_REGEXP_GUEST_P] = pattern;
            locals[TA_REGEXP_GUEST_F] = flags;
            return ta_regexp_guest_initialize(state, driver);
        }
        case TA_REGEXP_GUEST_CONSTRUCT_SOURCE_GOT:
            locals[TA_REGEXP_GUEST_P] = value;
            if (absent)
                return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){pattern, ta_regexp_guest_key(TA_FIELD_REGEX_FLAGS),
                    ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_CONSTRUCT_FLAGS_GOT)});
            value = flags;
            /* fallthrough */
        case TA_REGEXP_GUEST_CONSTRUCT_FLAGS_GOT:
            locals[TA_REGEXP_GUEST_F] = value;
            return ta_regexp_guest_initialize(state, driver);
        case TA_REGEXP_GUEST_CONSTRUCT_PATTERN_TEXT: {
            locals[TA_REGEXP_GUEST_P] = value;
            ta_binary64 text = locals[TA_REGEXP_GUEST_F];
            uint32_t step = ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_CONSTRUCT_FLAGS_TEXT);
            if (ta_tag_kind(text.bits) == TA_VOID)
                return ta_regexp_guest_steps_on(state, driver, &(ta_driver_input){TA_DRIVER_INPUT_RETURNED, step, text});
            return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){text, step});
        }
        case TA_REGEXP_GUEST_INVOKE_TEXT: {
            /* rx = RegExpCreate(pattern, flags), then Invoke(rx, @@match, @@matchAll or @@search, « S »). */
            const ta_binary64 arguments[2] = {locals[TA_REGEXP_GUEST_R], locals[TA_REGEXP_GUEST_CREATE_FLAGS]};
            locals[TA_REGEXP_GUEST_S] = value;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP),
                ta_pack_value(TA_VOID, 0), arguments, 2, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_INVOKE_CREATED)});
        }
        case TA_REGEXP_GUEST_INVOKE_CREATED:
            locals[TA_REGEXP_GUEST_R] = value;
            return ta_regexp_guest_get(state, driver, &(ta_regexp_guest_read){value, locals[TA_REGEXP_GUEST_SYMBOL],
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_INVOKE_METHOD)});
        case TA_REGEXP_GUEST_INVOKE_METHOD:
            if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp protocol method is not callable");
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, locals[TA_REGEXP_GUEST_R], &locals[TA_REGEXP_GUEST_S], 1,
                ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_RETURN)});
        case TA_REGEXP_GUEST_CONSTRUCT_FLAGS_TEXT: {
            const ta_binary64 arguments[2] = {locals[TA_REGEXP_GUEST_P], value};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP),
                ta_pack_value(TA_VOID, 0), arguments, 2, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_RETURN)});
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
            if (method == TA_REGEXP_GUEST_INVOKE)
                return ta_regexp_guest_string(state, driver, &(ta_regexp_guest_conversion){locals[TA_REGEXP_GUEST_S],
                    ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_INVOKE_TEXT)});
            if (!ta_object_type(ta_tag_kind(locals[TA_REGEXP_GUEST_R].bits)))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp method requires an object");
            if (method == TA_REGEXP_GUEST_FLAGS_GETTER) return ta_regexp_guest_flag(state, driver);
            if (method == TA_REGEXP_GUEST_ITERATOR) return ta_regexp_guest_exec(state, driver, ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_ITERATOR_EXECUTED));
            if (method == TA_REGEXP_GUEST_CONSTRUCT) return ta_regexp_guest_is_regexp(state, driver);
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
        case TA_REGEXP_GUEST_REPLACE: return ta_regexp_guest_replace(state, driver, &resume);
        case TA_REGEXP_GUEST_ITERATOR: return ta_regexp_guest_iterator(state, driver, &resume);
        case TA_REGEXP_GUEST_CONSTRUCT: return ta_regexp_guest_construct(state, driver, &resume);
        case TA_REGEXP_GUEST_INVOKE: return ta_regexp_guest_construct(state, driver, &resume);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_regexp_guest_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    return ta_regexp_guest_steps_on(state, driver, input);
}

bool ta_regexp_guest_start(ta_tinyscript_executor *state, const ta_regexp_guest_request *request)
{
    const ta_iterator_method *call = &request->call;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    unsigned method = call->id == TA_NATIVE_PROTO_REGEXP_SEARCH ? TA_REGEXP_GUEST_SEARCH :
        call->id == TA_NATIVE_PROTO_REGEXP_MATCH ? TA_REGEXP_GUEST_MATCH : call->id == TA_NATIVE_PROTO_REGEXP_SPLIT ? TA_REGEXP_GUEST_SPLIT :
        call->id == TA_NATIVE_PROTO_REGEXP_MATCHALL ? TA_REGEXP_GUEST_MATCHALL :
        call->id == TA_NATIVE_PROTO_REGEXP_REPLACE ? TA_REGEXP_GUEST_REPLACE :
        call->id == TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT ? TA_REGEXP_GUEST_ITERATOR :
        call->id == TA_NATIVE_GLOBAL_REGEXP ? TA_REGEXP_GUEST_CONSTRUCT :
        call->id == TA_NATIVE_PROTO_STRING_MATCH || call->id == TA_NATIVE_PROTO_STRING_MATCHALL || call->id == TA_NATIVE_PROTO_STRING_SEARCH ?
            TA_REGEXP_GUEST_INVOKE : TA_REGEXP_GUEST_FLAGS_GETTER;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {call->frame[0], call->count ? call->frame[2] : undefined, undefined, undefined, undefined, undefined, undefined};
    if (method == TA_REGEXP_GUEST_INVOKE) {
        operands[TA_REGEXP_GUEST_R - 1] = call->count ? call->frame[2] : undefined;
        operands[TA_REGEXP_GUEST_S - 1] = call->frame[0];
        operands[TA_REGEXP_GUEST_SYMBOL - 1] = ta_pack_value(TA_SYMBOL, call->id == TA_NATIVE_PROTO_STRING_MATCH ? TA_WELL_KNOWN_MATCH :
            call->id == TA_NATIVE_PROTO_STRING_MATCHALL ? TA_WELL_KNOWN_MATCHALL : TA_WELL_KNOWN_SEARCH);
        if (call->id == TA_NATIVE_PROTO_STRING_MATCHALL) operands[TA_REGEXP_GUEST_CREATE_FLAGS - 1] = ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + 'g');
    } else if (method == TA_REGEXP_GUEST_CONSTRUCT) {
        operands[TA_REGEXP_GUEST_R - 1] = call->frame[2];
        operands[TA_REGEXP_GUEST_S - 1] = call->count > 1 ? call->frame[3] : undefined;
        operands[TA_REGEXP_GUEST_CONSTRUCTING - 1] = ta_pack_value(TA_BOOLEAN, request->construct);
    } else if (method == TA_REGEXP_GUEST_FLAGS_GETTER) {
        operands[TA_REGEXP_GUEST_LETTERS - 1] = ta_pack_value(TA_NUMBER, 0);
        operands[TA_REGEXP_GUEST_FLAG - 1] = ta_pack_value(TA_NUMBER, 0);
    } else if (method == TA_REGEXP_GUEST_SPLIT) {
        if (!ta_regexp_guest_new_array(state, &operands[TA_REGEXP_GUEST_ARRAY - 1]) ||
            !ta_push_slot(state, operands[TA_REGEXP_GUEST_ARRAY - 1]) ||
            !ta_regexp_guest_numbers(state, &(ta_regexp_guest_box){call->count > 1 ? call->frame[3] : undefined, TA_REGEXP_GUEST_NUMBER_COUNT}, &operands[TA_REGEXP_GUEST_NUMBERS - 1])) return false;
    } else if (method == TA_REGEXP_GUEST_ITERATOR) {
        const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(call->frame[0]));
        if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        operands[TA_REGEXP_GUEST_R - 1] = (ta_binary64){.bits = object->value.iterator->index};
        operands[TA_REGEXP_GUEST_S - 1] = ta_pack_value(TA_STRING, object->value.iterator->receiver);
        operands[TA_REGEXP_GUEST_ITERATION - 1] = call->frame[0];
    } else if (method == TA_REGEXP_GUEST_REPLACE) {
        operands[TA_REGEXP_GUEST_TEMPLATE - 1] = call->count > 1 ? call->frame[3] : undefined;
        if (!ta_regexp_guest_numbers(state, &(ta_regexp_guest_box){ta_pack_value(TA_NUMBER, 0), TA_REGEXP_GUEST_REPLACE_COUNT},
                &operands[TA_REGEXP_GUEST_NUMBERS - 1])) return false;
    }
    state->hot.value_count = call->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_REGEXP, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_regexp_guest_step(method, 0, TA_REGEXP_GUEST_START));
    return true;
}
