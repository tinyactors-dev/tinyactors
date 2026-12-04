/* Built-in String: concatenation, positions and searches, trimming, well-formedness, padding and
 * repetition, code units and text methods. */
#include "runtime.h"
/* Conversions have finished before copying. The native operand stack holds
 * one UTF-16 string reference per piece. A single piece can be returned
 * directly, including an immediate surrogate pair produced by fromCodePoint. */
bool ta_join_text_parts(ta_tinyscript_invocation *state, uint32_t first)
{
    uint32_t count = state->hot.value_count - first;
    if (count < 2) {
        double reference = count ? ta_pop(state) : (double)INT32_MIN;
        return ta_push_slot(state, ta_pack_value(TA_STRING, reference));
    }
    ta_arena *arena = &state->hot.managed;
    size_t before = arena->used;
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){arena->data + arena->used, arena->capacity - arena->used, 0};
    ta_writer output = {storage, false};
    for (uint32_t i = first; i < state->hot.value_count; ++i) {
        ta_string_view text;
        if (!ta_string_view_at(state, state->hot.values[i].number, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_write(&output, text.units);
    }
    if (output.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->hot.value_count = first;
    if (!ta_finish_string(state, storage, before)) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

bool ta_string_codes(ta_tinyscript_invocation *state, ta_native_arguments args, bool points)
{
    uint32_t first = state->hot.value_count;
    for (uint32_t i = 0; i < args.count; ++i) {
        double number;
        if (!ta_require_number(state, args.values[i], &number)) return false;
        uint32_t code;
        if (points) {
            if (!(number >= 0 && number <= 0x10ffff) || (uint32_t)number != number)
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid code point");
            code = (uint32_t)number;
        } else code = ta_number_word(number) & 0xffffu;
        if (!ta_push(state, (double)INT32_MIN + 1 + code)) return false;
    }
    return ta_join_text_parts(state, first);
}

bool ta_string_concat_arguments(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_native_arguments args)
{
    uint32_t first = state->hot.value_count;
    if (ta_tag_kind(receiver.bits) == TA_VOID || ta_tag_kind(receiver.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.concat requires a receiver");
    for (uint32_t i = 0; i <= args.count; ++i) {
        ta_binary64 value = i == 0 ? receiver : args.values[i - 1];
        if (ta_tag_kind(value.bits) == TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, value)) return false;
    }
    return ta_join_text_parts(state, first);
}

static bool ta_string_concat(ta_tinyscript_invocation *invocation, ta_string_view left, ta_bytes right)
{
    if (right.length > SIZE_MAX - left.units.length) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    size_t length = left.units.length + right.length;
    if (length / 2 > INT32_MAX) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    ta_buffer *storage = left.storage;
    /* Only the newest prefix may append to a backing buffer. Older aliases
     * retain their lengths, even if a different branch later appends to them. */
    if (storage == NULL || left.units.length != storage->length || length > storage->capacity) {
        ta_arena *arena = &invocation->hot.managed;
        storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
        if (storage == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        size_t available = arena->capacity - arena->used;
        if (length > available) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        size_t capacity = length <= available / 2 ? length * 2 : length;
        uint8_t *bytes = ta_allocate(arena, capacity, 1);
        *storage = (ta_buffer){bytes, capacity, left.units.length};
        ta_copy(bytes, left.units.data, left.units.length);
    }
    ta_copy(storage->data + left.units.length, right.data, right.length);
    storage->length = length;
    return ta_store_object(invocation, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, length}});
}

static uint32_t ta_text_unit(ta_bytes text, size_t index)
{
    return text.data[index * 2] | ((uint32_t)text.data[index * 2 + 1] << 8);
}

bool ta_require_number(ta_tinyscript_invocation *state, ta_binary64 value, double *out)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_NUMBER) { *out = value.number; return true; }
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    *out = ta_pop(state);
    return true;
}

/* Clamp before casting, including infinities and out-of-range Numbers.
 * A negative fraction between -1 and 0 truncates to index zero. */
static size_t ta_text_position(double number, size_t length, bool relative)
{
    if (number >= (double)length) return length;
    if (number >= 1) return (size_t)number;
    if (relative && number <= -1 && number > -(double)length) return length - (size_t)-number;
    return 0;
}

static bool ta_text_range(ta_tinyscript_invocation *state, double ref, const ta_string_view *view,
                          size_t first, size_t last)
{
    if (last <= first) return ta_push(state, INT32_MIN);
    if (!first && last == view->units.length / 2) return ta_push(state, ref);
    if (!first && view->storage)
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {view->storage, last * 2}});
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
        .bytes = {view->units.data + first * 2, (last - first) * 2}};
    ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &value);
    return status == TA_TINYSCRIPT_OK || ta_runtime_error(state, status);
}

static bool ta_string_position_method(ta_tinyscript_invocation *state, uint32_t method)
{
    bool at = method == TA_INTRINSIC_STRING_AT;
    bool single = at || method == TA_INTRINSIC_STRING_CODE_POINT_AT;
    ta_binary64 end = single ? ta_pack_value(TA_VOID, 0) : state->hot.values[--state->hot.value_count];
    ta_binary64 start = state->hot.values[--state->hot.value_count];
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double position;
    if (!ta_require_number(state, start, &position)) return false;
    size_t length = view.units.length / 2;
    size_t first = ta_text_position(position, length, at || method == TA_INTRINSIC_STRING_SLICE);
    if (single) {
        if (first >= length || (at ? position <= -(double)length - 1 : position <= -1))
            return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        size_t cursor = first * 2;
        uint32_t value = at ? ta_text_unit(view.units, first) : ta_next_codepoint(view.units, &cursor);
        return ta_push_slot(state, at ? ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + value) :
            ta_pack_value(TA_NUMBER, value));
    }
    size_t last = length;
    if (ta_tag_kind(end.bits) != TA_VOID) {
        if (!ta_require_number(state, end, &position)) return false;
        last = ta_text_position(position, length, method == TA_INTRINSIC_STRING_SLICE);
    }
    if (method == TA_INTRINSIC_STRING_SUBSTRING && first > last)
        return ta_text_range(state, ref, &view, last, first);
    return ta_text_range(state, ref, &view, first, last);
}

static bool ta_text_matches(ta_bytes haystack, size_t position, ta_bytes needle)
{
    return ta_equal((ta_bytes){haystack.data + position * 2, needle.length}, needle);
}

static bool ta_string_search(ta_tinyscript_invocation *state, uint32_t method)
{
    ta_binary64 offset = state->hot.values[--state->hot.value_count];
    ta_binary64 needle = state->hot.values[--state->hot.value_count];
    ta_string_view haystack, search;
    if (!ta_string_view_at(state, ta_pop(state), &haystack)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool numeric = method == TA_INTRINSIC_STRING_INDEX_OF || method == TA_INTRINSIC_STRING_LAST_INDEX_OF;
    if (!numeric && ta_tag_kind(needle.bits) == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(needle));
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_MATCH);
        uint64_t match;
        if (ta_record_lookup(state, record, &key, &match)) {
            if (!ta_push_slot(state, (ta_binary64){.bits = match}) ||
                !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            if (ta_pop(state) != 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
    }
    if (ta_tag_kind(needle.bits) == TA_SYMBOL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_value_string(state, needle)) return false;
    if (!ta_string_view_at(state, ta_pop(state), &search)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t length = haystack.units.length / 2, width = search.units.length / 2;
    double number;
    if (!ta_require_number(state, offset, &number)) return false;
    bool reverse = method == TA_INTRINSIC_STRING_LAST_INDEX_OF;
    size_t pos = (reverse && number != number) ||
        (method == TA_INTRINSIC_STRING_ENDS_WITH && ta_tag_kind(offset.bits) == TA_VOID) ?
        length : ta_text_position(number, length, false);
    if (method == TA_INTRINSIC_STRING_ENDS_WITH)
        return ta_push(state, pos >= width && ta_text_matches(haystack.units, pos - width, search.units));
    if (method == TA_INTRINSIC_STRING_STARTS_WITH)
        return ta_push(state, width <= length - pos && ta_text_matches(haystack.units, pos, search.units));
    if (width <= length) {
        size_t limit = length - width;
        if (reverse && pos > limit) pos = limit;
        while (pos <= limit) {
            if (ta_text_matches(haystack.units, pos, search.units)) return ta_push(state, numeric ? (double)pos : 1);
            if (reverse && !pos) break;
            pos = reverse ? pos - 1 : pos + 1;
        }
    }
    return ta_push(state, numeric ? -1 : 0);
}

static bool ta_string_trim(ta_tinyscript_invocation *state, uint32_t method)
{
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t first = 0, last = view.units.length / 2;
    if (method != TA_INTRINSIC_STRING_TRIM_END)
        while (first < last && ta_js_space(ta_text_unit(view.units, first))) ++first;
    if (method != TA_INTRINSIC_STRING_TRIM_START)
        while (first < last && ta_js_space(ta_text_unit(view.units, last - 1))) --last;
    return ta_text_range(state, ref, &view, first, last);
}

static bool ta_string_well_formed(ta_tinyscript_invocation *state, bool repair)
{
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_buffer *copy = NULL;
    size_t pos = 0;
    while (pos < view.units.length) {
        size_t begin = pos;
        uint32_t point = ta_next_codepoint(view.units, &pos);
        if (point < 0xd800 || point > 0xdfff) continue;
        if (!repair) return ta_push(state, 0);
        if (!copy) {
            if (view.units.length == 2) return ta_push(state, (double)INT32_MIN + 1 + 0xfffd);
            copy = ta_allocate(&state->hot.managed, sizeof *copy, _Alignof(ta_buffer));
            uint8_t *units = ta_allocate(&state->hot.managed, view.units.length, 1);
            if (!units || !copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_copy(units, view.units.data, view.units.length);
            *copy = (ta_buffer){units, view.units.length, view.units.length};
        }
        copy->data[begin] = 0xfd;
        copy->data[begin + 1] = 0xff;
    }
    if (!copy) return ta_push(state, repair ? ref : 1);
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {copy, copy->length}});
}

typedef struct {
    ta_bytes pattern;
    size_t bytes;
    bool before;
} ta_text_fill;

/* The final length is known. Write the fixed part once and grow the filled
 * region from its own prefix, including a truncated final pattern. */
static bool ta_filled_string(ta_tinyscript_invocation *state, ta_bytes fixed, ta_text_fill fill)
{
    size_t length = fixed.length + fill.bytes;
    ta_buffer *storage = ta_allocate(&state->hot.managed, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *output = ta_allocate(&state->hot.managed, length, 1);
    if (!storage || !output) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_copy(output + (fill.before ? fill.bytes : 0), fixed.data, fixed.length);
    uint8_t *start = output + (fill.before ? 0 : fixed.length);
    size_t copied = fill.pattern.length < fill.bytes ? fill.pattern.length : fill.bytes;
    ta_copy(start, fill.pattern.data, copied);
    while (copied < fill.bytes) {
        size_t remaining = fill.bytes - copied;
        size_t chunk = remaining < copied ? remaining : copied;
        ta_copy(start + copied, start, chunk);
        copied += chunk;
    }
    *storage = (ta_buffer){output, length, length};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, length}});
}

static bool ta_string_repeat(ta_tinyscript_invocation *state)
{
    ta_binary64 argument = state->hot.values[--state->hot.value_count];
    double ref = ta_pop(state), count;
    ta_string_view text;
    if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_require_number(state, argument, &count)) return false;
    if (count <= -1 || count == ta_binary64_infinity())
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string repeat count");
    if (!(count >= 1) || !text.units.length) return ta_push(state, INT32_MIN);
    if (count < 2) return ta_push(state, ref);
    if (count >= (double)(INT32_MAX / (text.units.length / 2)) + 1)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string length");
    return ta_filled_string(state, (ta_bytes){0}, (ta_text_fill){text.units, (size_t)count * text.units.length, false});
}

static bool ta_string_pad(ta_tinyscript_invocation *state, bool before)
{
    ta_binary64 filler = state->hot.values[--state->hot.value_count], width = state->hot.values[--state->hot.value_count];
    double ref = ta_pop(state), target;
    ta_string_view text;
    if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_require_number(state, width, &target)) return false;
    if (!(target >= (double)(text.units.length / 2) + 1)) return ta_push(state, ref);

    static const uint8_t space[] = {' ', 0};
    ta_string_view pattern = {.units = {space, sizeof space}};
    if (ta_tag_kind(filler.bits) != TA_VOID) {
        if (ta_tag_kind(filler.bits) == TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot use a Symbol as string padding");
        if (!ta_value_string(state, filler)) return false;
        if (!ta_string_view_at(state, ta_pop(state), &pattern)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (!pattern.units.length) return ta_push(state, ref);
    if (target >= (double)INT32_MAX + 1)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string length");
    size_t fill = (size_t)target * 2 - text.units.length;
    return ta_filled_string(state, text.units, (ta_text_fill){pattern.units, fill, before});
}

static bool ta_string_character(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    double index = ta_pop(invocation);
    ta_string_view text;
    if (!ta_string_view_at(invocation, ta_pop(invocation), &text)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (index != index) index = 0;
    bool code = intrinsic == TA_INTRINSIC_STRING_CHAR_CODE_AT;
    /* Truncate finite indices toward zero only after bounding the C cast. */
    if (index <= -1 || index >= (double)(text.units.length / 2) || text.units.length == 0)
        return ta_push(invocation, code ? ta_binary64_nan() : (double)INT32_MIN);
    size_t position = index < 0 ? 0 : (size_t)index * 2;
    uint32_t unit = text.units.data[position] | ((uint32_t)text.units.data[position + 1] << 8);
    return ta_push(invocation, code ? (double)unit : (double)INT32_MIN + 1 + unit);
}

bool ta_apply_text_method(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_STRING_REPEAT) return ta_string_repeat(invocation);
    if (intrinsic == TA_INTRINSIC_STRING_PAD_START || intrinsic == TA_INTRINSIC_STRING_PAD_END)
        return ta_string_pad(invocation, intrinsic == TA_INTRINSIC_STRING_PAD_START);
    if (intrinsic >= TA_INTRINSIC_STRING_AT && intrinsic <= TA_INTRINSIC_STRING_SUBSTRING)
        return ta_string_position_method(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_STRING_INDEX_OF && intrinsic <= TA_INTRINSIC_STRING_ENDS_WITH)
        return ta_string_search(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_STRING_TRIM && intrinsic <= TA_INTRINSIC_STRING_TRIM_END)
        return ta_string_trim(invocation, intrinsic);
    if (intrinsic == TA_INTRINSIC_STRING_IS_WELL_FORMED || intrinsic == TA_INTRINSIC_STRING_TO_WELL_FORMED)
        return ta_string_well_formed(invocation, intrinsic == TA_INTRINSIC_STRING_TO_WELL_FORMED);
    if (intrinsic == TA_INTRINSIC_STRING_CHAR_AT || intrinsic == TA_INTRINSIC_STRING_CHAR_CODE_AT)
        return ta_string_character(invocation, intrinsic);
    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
}

bool ta_invoke_text_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                                  ta_binary64 first, ta_binary64 second)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (id == TA_NATIVE_PROTO_STRING_TOSTRING || id == TA_NATIVE_PROTO_STRING_VALUEOF)
        return ta_primitive_receiver(state, receiver, TA_STRING, &receiver) && ta_push_slot(state, receiver);
    if (kind == TA_VOID || kind == TA_NULL || kind == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid receiver for string conversion");
    if (kind == TA_STRING) {
        if (!ta_push(state, ta_unpack_scalar(receiver))) return false;
    } else if (!ta_value_string(state, receiver)) return false;
    uint8_t intrinsic = ta_native_methods[id].intrinsic;
    unsigned signature = ta_intrinsics[intrinsic].type;
    unsigned inputs = ta_signatures[signature].count;
    if (inputs >= 2) {
        if (ta_signatures[signature].arguments[1] == TA_NUMBER) {
            double index;
            if (!ta_require_number(state, first, &index) || !ta_push(state, index)) return false;
        } else if (!ta_push_slot(state, first)) return false;
    }
    if (inputs >= 3 && !ta_push_slot(state, second)) return false;
    if (!ta_apply_text_method(state, intrinsic)) return false;
    uint8_t result = ta_native_methods[id].result;
    if (result == TA_DYNAMIC) return true;
    return ta_push_slot(state, ta_pack_value(result, ta_pop(state)));
}

bool ta_string_operation(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    double right_ref = ta_pop(invocation);
    ta_string_view right;
    if (!ta_string_view_at(invocation, right_ref, &right)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_STRING_LENGTH) return ta_push(invocation, (double)(right.units.length / 2));
    double left_ref = ta_pop(invocation);
    ta_string_view left;
    if (!ta_string_view_at(invocation, left_ref, &left)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_STRING_EQUAL)
        return ta_push(invocation, left_ref == right_ref || ta_equal(left.units, right.units));
    if (right.units.length == 0) return ta_push(invocation, left_ref);
    if (left.units.length == 0) return ta_push(invocation, right_ref);
    return ta_string_concat(invocation, left, right.units);
}
