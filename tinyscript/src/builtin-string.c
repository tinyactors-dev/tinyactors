/* Built-in String: concatenation, positions and searches, trimming, well-formedness, padding and
 * repetition, code units and text methods. */
#include "builtin.h"
#include "regexp.h"
#define TA_UNICODE_TEXT
#include "unicode.inc"

typedef struct { ta_binary64 receiver, first, second; } ta_text_arguments;

static bool ta_text_protocol_method(ta_tinyscript_executor *state, uint32_t id, const ta_text_arguments *call);

bool ta_begin_text(ta_tinyscript_executor *state, ta_text_builder *builder)
{
    ta_arena *arena = ta_heap_arena(state);
    builder->before = arena->used;
    builder->room = arena->capacity - arena->used;
    builder->storage = (ta_buffer){arena->data + arena->used, builder->room, 0};
    builder->writer = (ta_writer){&builder->storage, false};
    return true;
}

/* After a pass of writes: true when the text outgrew its room and a larger one is ready for the
 * next pass; false when it is written, or when no larger room is left (ta_end_text says which). */
bool ta_text_again(ta_tinyscript_executor *state, ta_text_builder *builder)
{
    if (!builder->writer.failed) return false;
    builder->storage = (ta_buffer){builder->storage.data, builder->room, 0};
    if (!ta_heap_room_grow(ta_heap_arena(state), &builder->storage)) return false;
    builder->room = builder->storage.capacity;
    builder->writer.failed = false;
    return true;
}

bool ta_text_within_limit(ta_tinyscript_executor *state, uint64_t bytes)
{
    return bytes <= TA_TEXT_LIMIT_BYTES || ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string length");
}

/* Pushes the finished string's reference. */
bool ta_end_text(ta_tinyscript_executor *state, ta_text_builder *builder)
{
    if (builder->writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_finish_string(state, &builder->storage, builder->before);
}

/* Conversions have finished before copying. The native operand stack holds
 * one UTF-16 string reference per piece. A single piece can be returned
 * directly, including an immediate surrogate pair produced by fromCodePoint. */
bool ta_join_text_parts(ta_tinyscript_executor *state, uint32_t first)
{
    uint32_t count = ta_stack_depth(state) - first;
    if (count < 2) {
        double reference = count ? ta_pop(state) : (double)INT32_MIN;
        return ta_push_slot(state, ta_pack_value(TA_STRING, reference));
    }
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        for (uint32_t i = first; i < ta_stack_depth(state) && !builder.writer.failed; ++i) {
            ta_string_view text;
            if (!ta_string_view_at(state, ta_stack_at(state, i)->number, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_write(&builder.writer, text.units);
        }
    } while (ta_text_again(state, &builder));
    if (!ta_end_text(state, &builder)) return false;
    double reference = ta_pop(state);
    ta_drop(state, ta_stack_depth(state) - first);
    return ta_push_slot(state, ta_pack_value(TA_STRING, reference));
}

bool ta_join_levels_settle(ta_tinyscript_executor *state, ta_join_levels *levels, uint32_t added)
{
    levels->count[0] += added;
    /* A full level, always the stack's top, collapses into one string of the next. */
    for (uint32_t level = 0; level + 1 < TA_JOIN_LEVELS && levels->count[level] >= TA_JOIN_BATCH; ++level) {
        if (!ta_join_text_parts(state, ta_stack_depth(state) - levels->count[level])) return false;
        ta_binary64 joined = ta_pop_slot(state);
        if (!ta_push(state, ta_unpack_scalar(joined))) return false;
        levels->count[level] = 0;
        ++levels->count[level + 1];
    }
    return true;
}

bool ta_string_codes(ta_tinyscript_executor *state, ta_native_arguments args, bool points)
{
    /* The units gather in levels, so a long argument list does not take a stack slot per unit. */
    uint32_t first = ta_stack_depth(state);
    ta_join_levels levels = {{0}};
    for (uint32_t i = 0; i < args.count; ++i) {
        double number;
        if (!ta_require_number(state, args.values[i], &number)) return false;
        uint32_t code;
        if (points) {
            if (!(number >= 0 && number <= 0x10ffff) || (uint32_t)number != number)
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid code point");
            code = (uint32_t)number;
        } else code = ta_number_word(number) & 0xffffu;
        if (!ta_push(state, (double)INT32_MIN + 1 + code) || !ta_join_levels_settle(state, &levels, 1)) return false;
    }
    return ta_join_text_parts(state, first);
}

bool ta_string_concat_arguments(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args)
{
    uint32_t first = ta_stack_depth(state);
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

typedef struct { ta_string_view left; ta_bytes right; } ta_string_pair;

static inline bool ta_store_string_ref(ta_tinyscript_executor *invocation, ta_object object, double *out)
{
    ta_hot_state *hot = ta_hot(invocation);
    uint32_t id = hot->free_head;
    if (id) hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
    else {
        if (hot->object_count == TA_IMAGE_BASE - 1 || !ta_arena_lower_top(&hot->managed, sizeof(ta_object)))
            return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        id = ++hot->object_count;
    }
    hot->objects[-(ptrdiff_t)id] = object;
    *out = -(double)id;
    return true;
}

static bool ta_string_concat_ref(ta_tinyscript_executor *invocation, ta_string_pair pair, double *out)
{
    ta_string_view left = pair.left;
    ta_bytes right = pair.right;
    if (right.length > SIZE_MAX - left.units.length) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    size_t length = left.units.length + right.length;
    if (length / 2 > INT32_MAX) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    ta_buffer *storage = left.storage;
    /* Only the newest prefix may append to a backing buffer. Older aliases
     * retain their lengths, even if a different branch later appends to them. */
    if (storage == NULL || left.units.length != storage->length || length > storage->capacity) {
        ta_arena *arena = ta_heap_arena(invocation);
        storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
        if (storage == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        /* Room to append doubles the string: in the gap while it holds the string, else from the
         * overflow path, sized to the doubled string rather than the path's opening block. */
        ta_buffer room = {arena->data + arena->used, arena->capacity - arena->used, 0};
        if (__builtin_expect(length > room.capacity, 0)) {
            room.length = length <= SIZE_MAX / 2 ? length * 2 : length;
            room.data = ta_allocate(arena, room.length, 1);
            if (room.data == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        } else {
            room.length = length <= room.capacity / 2 ? length * 2 : length;
            arena->used += room.length;
        }
        *storage = (ta_buffer){room.data, room.length, left.units.length};
        ta_copy(room.data, left.units.data, left.units.length);
    }
    ta_copy(storage->data + left.units.length, right.data, right.length);
    storage->length = length;
    return ta_store_string_ref(invocation, (ta_object){.kind = TA_OBJECT_STRING,
        .value.string = {.storage = storage, .length = (uint32_t)length, .hash = 0}}, out);
}

static bool ta_string_concat(ta_tinyscript_executor *invocation, ta_string_view left, ta_bytes right)
{
    double ref;
    return ta_string_concat_ref(invocation, (ta_string_pair){left, right}, &ref) && ta_push(invocation, ref);
}

static uint32_t ta_text_unit(ta_bytes text, size_t index)
{
    return text.data[index * 2] | ((uint32_t)text.data[index * 2 + 1] << 8);
}

bool ta_require_number(ta_tinyscript_executor *state, ta_binary64 value, double *out)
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

/* Code units first to last of the string ref, whose view is view. */
typedef struct { double ref; const ta_string_view *view; size_t first, last; } ta_text_span;

static bool ta_text_range(ta_tinyscript_executor *state, const ta_text_span *slice)
{
    double ref = slice->ref;
    const ta_string_view *view = slice->view;
    size_t first = slice->first, last = slice->last;
    if (last <= first) return ta_push(state, INT32_MIN);
    if (!first && last == view->units.length / 2) return ta_push(state, ref);
    if (!first && view->storage)
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {.storage = view->storage, .length = (uint32_t)(last * 2), .hash = 0}});
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
        .bytes = {view->units.data + first * 2, (last - first) * 2}};
    ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &value);
    return status == TA_TINYSCRIPT_OK || ta_runtime_error(state, status);
}

static bool ta_string_position_method(ta_tinyscript_executor *state, uint32_t method)
{
    bool at = method == TA_INTRINSIC_STRING_AT;
    bool single = at || method == TA_INTRINSIC_STRING_CODE_POINT_AT;
    ta_binary64 end = single ? ta_pack_value(TA_VOID, 0) : ta_pop_slot(state);
    ta_binary64 start = ta_pop_slot(state);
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
        return ta_text_range(state, &(ta_text_span){ref, &view, last, first});
    return ta_text_range(state, &(ta_text_span){ref, &view, first, last});
}

static bool ta_text_matches(ta_bytes haystack, size_t position, ta_bytes needle)
{
    return ta_equal((ta_bytes){haystack.data + position * 2, needle.length}, needle);
}

bool ta_is_regexp(ta_tinyscript_executor *state, ta_binary64 value, bool *regexp)
{
    *regexp = false;
    if (!ta_object_type(ta_tag_kind(value.bits))) return true;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_MATCH);
    uint64_t match = ta_tag_prefix(TA_VOID);
    if (ta_chain_lookup(state, (ta_key_query){value, &key}, &match) && ta_tag_kind(match) != TA_VOID) {
        if (ta_tag_kind(match) == TA_ACCESSOR) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (!ta_push_slot(state, (ta_binary64){.bits = match}) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        *regexp = ta_pop(state) != 0;
        return true;
    }
    const ta_object *entry = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    *regexp = entry && entry->kind == TA_OBJECT_RECORD && entry->value.ordinary.regexp;
    return true;
}

static bool ta_string_search(ta_tinyscript_executor *state, uint32_t method)
{
    ta_binary64 offset = ta_pop_slot(state);
    ta_binary64 needle = ta_pop_slot(state);
    ta_string_view haystack, search;
    if (!ta_string_view_at(state, ta_pop(state), &haystack)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool numeric = method == TA_INTRINSIC_STRING_INDEX_OF || method == TA_INTRINSIC_STRING_LAST_INDEX_OF;
    bool regexp = false;
    if (!numeric && !ta_is_regexp(state, needle, &regexp)) return false;
    if (regexp) return ta_language_error(state, TA_ERROR_TYPEERROR, "The search string must not be a regular expression");
    if (ta_tag_kind(needle.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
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

static bool ta_string_trim(ta_tinyscript_executor *state, uint32_t method)
{
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t first = 0, last = view.units.length / 2;
    if (method != TA_INTRINSIC_STRING_TRIM_END)
        while (first < last && ta_js_space(ta_text_unit(view.units, first))) ++first;
    if (method != TA_INTRINSIC_STRING_TRIM_START)
        while (first < last && ta_js_space(ta_text_unit(view.units, last - 1))) --last;
    return ta_text_range(state, &(ta_text_span){ref, &view, first, last});
}

static bool ta_string_well_formed(ta_tinyscript_executor *state, bool repair)
{
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t *copy = NULL;
    size_t pos = 0;
    while (pos < view.units.length) {
        size_t begin = pos;
        uint32_t point = ta_next_codepoint(view.units, &pos);
        if (point < 0xd800 || point > 0xdfff) continue;
        if (!repair) return ta_push(state, 0);
        if (!copy) {
            if (view.units.length == 2) return ta_push(state, (double)INT32_MIN + 1 + 0xfffd);
            copy = ta_allocate(ta_heap_arena(state), view.units.length, 1);
            if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_copy(copy, view.units.data, view.units.length);
        }
        copy[begin] = 0xfd;
        copy[begin + 1] = 0xff;
    }
    if (!copy) return ta_push(state, repair ? ref : 1);
    return ta_store_object(state, ta_flat_string(copy, (uint32_t)view.units.length));
}

typedef struct {
    ta_bytes pattern;
    size_t bytes;
    bool before;
} ta_text_fill;

/* The final length is known. Write the fixed part once and grow the filled
 * region from its own prefix, including a truncated final pattern. */
static bool ta_filled_string(ta_tinyscript_executor *state, ta_bytes fixed, ta_text_fill fill)
{
    size_t length = fixed.length + fill.bytes;
    uint8_t *output = ta_allocate(ta_heap_arena(state), length, 1);
    if (!output) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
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
    return ta_store_object(state, ta_flat_string(output, (uint32_t)length));
}

static bool ta_string_repeat(ta_tinyscript_executor *state)
{
    ta_binary64 argument = ta_pop_slot(state);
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

static bool ta_string_pad(ta_tinyscript_executor *state, bool before)
{
    ta_binary64 filler = ta_pop_slot(state), width = ta_pop_slot(state);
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

static bool ta_string_character(ta_tinyscript_executor *invocation, uint32_t intrinsic)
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

bool ta_apply_text_method(ta_tinyscript_executor *invocation, uint32_t intrinsic)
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

bool ta_invoke_text_method(ta_tinyscript_executor *state, const ta_method_call *method)
{
    uint32_t id = method->id;
    ta_binary64 receiver = method->receiver, first = method->argument, second = method->second;
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (id == TA_NATIVE_PROTO_STRING_TOSTRING || id == TA_NATIVE_PROTO_STRING_VALUEOF)
        return ta_primitive_receiver(state, &receiver, TA_STRING) && ta_push_slot(state, receiver);
    if (id >= TA_NATIVE_PROTO_STRING_SPLIT) {
        if (kind == TA_VOID || kind == TA_NULL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid receiver for string conversion");
        ta_text_arguments call = {receiver, first, second};
        return ta_text_protocol_method(state, id, &call);
    }
    if (kind == TA_VOID || kind == TA_NULL || kind == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid receiver for string conversion");
    if (kind == TA_STRING) {
        if (!ta_push(state, ta_unpack_scalar(receiver))) return false;
    } else if (!ta_value_string(state, receiver)) return false;
    uint16_t intrinsic = ta_native_method_at(id)->intrinsic;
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
    uint8_t result = ta_native_method_at(id)->result;
    if (result == TA_DYNAMIC) return true;
    return ta_push_slot(state, ta_pack_value(result, ta_pop(state)));
}

bool ta_string_operation(ta_tinyscript_executor *invocation, uint32_t intrinsic)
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

static size_t ta_int32_utf16(int32_t value, uint8_t *units)
{
    uint8_t reversed[12];
    size_t digits = 0;
    uint32_t magnitude = value < 0 ? (uint32_t)(-(int64_t)value) : (uint32_t)value;
    do {
        reversed[digits++] = (uint8_t)('0' + (magnitude % 10u));
        magnitude /= 10u;
    } while (magnitude != 0);
    size_t pos = 0;
    if (value < 0) {
        units[pos++] = '-';
        units[pos++] = 0;
    }
    while (digits > 0) {
        units[pos++] = reversed[--digits];
        units[pos++] = 0;
    }
    return pos;
}

bool ta_string_units(ta_tinyscript_executor *state, double reference, ta_bytes *units)
{
    ta_string_view view;
    if (!ta_string_view_at(state, reference, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *units = view.units;
    if (view.units.data != view.single) return true;
    uint8_t *copy = ta_allocate(ta_heap_arena(state), sizeof view.single, _Alignof(uint16_t));
    if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_copy(copy, view.single, view.units.length);
    *units = (ta_bytes){copy, view.units.length};
    return true;
}

int ta_bc_string_add(ta_tinyscript_executor *state, ta_bc_binary_op *op)
{
    ta_arena *arena = ta_heap_arena(state);
    size_t room = arena->capacity - arena->used;
    uint8_t left_kind = ta_tag_kind(op->left.bits), right_kind = ta_tag_kind(op->right.bits);
    if (left_kind == TA_STRING && right_kind == TA_STRING) {
        double left_ref = ta_unpack_scalar(op->left), right_ref = ta_unpack_scalar(op->right);
        ta_string_view left, right;
        if (!ta_string_view_at(state, left_ref, &left) || !ta_string_view_at(state, right_ref, &right)) return 0;
        if (right.units.length == 0) { op->result = op->left; return 1; }
        if (left.units.length == 0) { op->result = op->right; return 1; }
        if (left.units.length + right.units.length + sizeof(ta_buffer) + sizeof(ta_object) + 64u > room) return 0;
        double ref;
        if (!ta_string_concat_ref(state, (ta_string_pair){left, right.units}, &ref)) return -1;
        op->result = ta_pack_value(TA_STRING, ref);
        return 1;
    }
    if (left_kind == TA_STRING && right_kind == TA_NUMBER) {
        double number = op->right.number;
        if (!(number >= -2147483648.0 && number <= 2147483647.0)) return 0;
        int32_t iv = (int32_t)number;
        if ((double)iv != number) return 0;
        ta_string_view left;
        if (!ta_string_view_at(state, ta_unpack_scalar(op->left), &left)) return 0;
        uint8_t units[24];
        size_t bytes = ta_int32_utf16(iv, units);
        if (left.units.length + bytes + sizeof(ta_buffer) + sizeof(ta_object) + 64u > room) return 0;
        double ref;
        if (!ta_string_concat_ref(state, (ta_string_pair){left, {units, bytes}}, &ref)) return -1;
        op->result = ta_pack_value(TA_STRING, ref);
        return 1;
    }
    if (left_kind == TA_NUMBER && right_kind == TA_STRING) {
        double number = op->left.number;
        if (!(number >= -2147483648.0 && number <= 2147483647.0)) return 0;
        int32_t iv = (int32_t)number;
        if ((double)iv != number) return 0;
        ta_string_view right;
        if (!ta_string_view_at(state, ta_unpack_scalar(op->right), &right)) return 0;
        uint8_t units[24];
        size_t bytes = ta_int32_utf16(iv, units);
        if (bytes + right.units.length + sizeof(ta_buffer) + sizeof(ta_object) + 64u > room) return 0;
        ta_string_view left = {.units = {units, bytes}, .storage = NULL};
        double ref;
        if (!ta_string_concat_ref(state, (ta_string_pair){left, right.units}, &ref)) return -1;
        op->result = ta_pack_value(TA_STRING, ref);
        return 1;
    }
    return 0;
}

enum { TA_JOIN_SCRATCH_BYTES = 64 };

typedef struct {
    uint8_t *scratch;
    ta_bytes units;
} ta_join_part_buffer;

static size_t ta_ascii_to_utf16(ta_bytes ascii, uint8_t *units)
{
    for (size_t i = 0; i < ascii.length; ++i) {
        units[2 * i] = ascii.data[i];
        units[2 * i + 1] = 0;
    }
    return 2 * ascii.length;
}

/* Formats one non-Symbol primitive operand of an n-ary string join into stack scratch or a
 * borrowed string view. Returns 1 on success, 0 for BigInt (handled by ta_text_builder), -1 on
 * an invalid handle or unexpected kind. */
static int ta_format_join_part(ta_tinyscript_executor *state, ta_binary64 value, ta_join_part_buffer *out)
{
    static const uint8_t true_units[] = {'t', 0, 'r', 0, 'u', 0, 'e', 0};
    static const uint8_t false_units[] = {'f', 0, 'a', 0, 'l', 0, 's', 0, 'e', 0};
    static const uint8_t null_units[] = {'n', 0, 'u', 0, 'l', 0, 'l', 0};
    static const uint8_t void_units[] = {'u', 0, 'n', 0, 'd', 0, 'e', 0, 'f', 0, 'i', 0, 'n', 0, 'e', 0, 'd', 0};
    switch (ta_tag_kind(value.bits)) {
        case TA_STRING: {
            ta_string_view view;
            if (!ta_string_view_at(state, ta_unpack_scalar(value), &view)) return -1;
            if (view.units.data == view.single) {
                ta_copy(out->scratch, view.single, view.units.length);
                out->units = (ta_bytes){out->scratch, view.units.length};
            } else {
                out->units = view.units;
            }
            return 1;
        }
        case TA_NUMBER: {
            double number = value.number;
            if (number >= -2147483648.0 && number <= 2147483647.0) {
                int32_t integer = (int32_t)number;
                if ((double)integer == number) {
                    out->units = (ta_bytes){out->scratch, ta_int32_utf16(integer, out->scratch)};
                    return 1;
                }
            }
            uint8_t ascii[32];
            size_t count = ta_number_ascii(number, ascii);
            out->units = (ta_bytes){out->scratch, ta_ascii_to_utf16((ta_bytes){ascii, count}, out->scratch)};
            return 1;
        }
        case TA_BOOLEAN:
            out->units = ta_unpack_scalar(value) != 0 ?
                (ta_bytes){true_units, sizeof true_units} : (ta_bytes){false_units, sizeof false_units};
            return 1;
        case TA_NULL:
            out->units = (ta_bytes){null_units, sizeof null_units};
            return 1;
        case TA_VOID:
            out->units = (ta_bytes){void_units, sizeof void_units};
            return 1;
        case TA_BIGINT:
            return 0;
        default:
            return -1;
    }
}

/* Converts one dynamic operand of a flattened '+' chain (hint DEFAULT) or template literal
 * (hint STRING) to a non-Symbol primitive without allocating an intermediate string for
 * numbers, booleans, null, undefined or BigInts. */
bool ta_string_part(ta_tinyscript_executor *state, bool text)
{
    ta_binary64 value = ta_pop_slot(state);
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (ta_object_type(kind)) {
        if (!ta_binary_primitive(state, &value, text ? TA_HINT_STRING : TA_HINT_DEFAULT)) return false;
        if (ta_tag_kind(value.bits) == TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    }
    return ta_push_slot(state, value);
}

static bool ta_string_join_bigint(ta_tinyscript_executor *state, const ta_binary64 *parts, uint32_t count)
{
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        for (uint32_t i = 0; i < count && !builder.writer.failed; ++i) {
            if (ta_tag_kind(parts[i].bits) == TA_BIGINT) {
                const ta_bigint *integer = ta_bigint_at(state, ta_unpack_scalar(parts[i]));
                if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (!ta_bigint_format(integer, (ta_bigint_notation){.radix = 10, .utf16 = true}, builder.writer.output))
                    builder.writer.failed = true;
                continue;
            }
            uint8_t scratch[TA_JOIN_SCRATCH_BYTES];
            ta_join_part_buffer part = {.scratch = scratch};
            if (ta_format_join_part(state, parts[i], &part) != 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_write(&builder.writer, part.units);
        }
    } while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder);
}

bool ta_string_join(ta_tinyscript_executor *state, uint32_t count)
{
    ta_hot_state *hot = ta_hot(state);
    if (count < 2u || count > TA_STRING_JOIN_MAX || hot->value_count < count)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 parts[TA_STRING_JOIN_MAX];
    const ta_binary64 *base = hot->values + hot->value_count - count;
    for (uint32_t i = 0; i < count; ++i) parts[i] = base[i];
    hot->value_count -= count;
    ta_bytes views[TA_STRING_JOIN_MAX];
    uint8_t scratch[TA_STRING_JOIN_MAX][TA_JOIN_SCRATCH_BYTES];
    uint64_t total = 0;
    uint32_t non_empty = 0, single_index = 0;
    for (uint32_t i = 0; i < count; ++i) {
        ta_join_part_buffer part = {.scratch = scratch[i]};
        int formatted = ta_format_join_part(state, parts[i], &part);
        if (formatted == 0) return ta_string_join_bigint(state, parts, count);
        if (formatted < 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        views[i] = part.units;
        if (part.units.length != 0) {
            total += part.units.length;
            single_index = i;
            ++non_empty;
        }
    }
    if (total == 0) return ta_push(state, (double)INT32_MIN);
    if (non_empty == 1u && ta_tag_kind(parts[single_index].bits) == TA_STRING)
        return ta_push(state, ta_unpack_scalar(parts[single_index]));
    if (total == 2u) {
        const uint8_t *unit = views[single_index].data;
        return ta_push(state, (double)INT32_MIN + 1u + unit[0] + ((uint32_t)unit[1] << 8));
    }
    if (!ta_text_within_limit(state, total)) return false;
    uint8_t *units = ta_allocate(ta_heap_arena(state), (size_t)total, 1);
    if (!units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    size_t position = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!views[i].length) continue;
        ta_copy(units + position, views[i].data, views[i].length);
        position += views[i].length;
    }
    double ref;
    return ta_store_string_ref(state, ta_flat_string(units, (uint32_t)total), &ref) && ta_push(state, ref);
}

/* String patterns: split, replace, replaceAll, match and matchAll take a string pattern here. An
 * object pattern's Symbol method is a guest call, which native code cannot make, unless it is
 * RegExp's own (builtin, by native id: found is set and the caller runs it). Any other method, and a
 * callable replacement, end the invocation with UNSUPPORTED until the compiled protocol calls them.
 * A primitive pattern's Symbol method is never read (ECMA-262, 22.1.3.19 step 2). */
typedef struct { ta_binary64 pattern; int symbol; uint32_t builtin; bool found; } ta_pattern_method;

static bool ta_pattern_protocol(ta_tinyscript_executor *state, ta_pattern_method *method)
{
    method->found = false;
    if (!ta_object_type(ta_tag_kind(method->pattern.bits))) return true;
    ta_key key = ta_protocol_key(method->symbol);
    uint64_t value;
    if (!ta_chain_lookup(state, (ta_key_query){method->pattern, &key}, &value)) return true;
    uint8_t kind = ta_tag_kind(value);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    method->found = method->builtin && value == ta_pack_value(TA_NATIVE, method->builtin).bits;
    return method->found || ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
}

/* Whether an ordinary object has a callable Symbol.toPrimitive, toString or valueOf: without one,
 * ToPrimitive throws a TypeError (ECMA-262, 7.1.1.1 step 6). */
static bool ta_convertible_record(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(value));
    ta_key keys[] = {ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE), ta_native_key(TA_NATIVE_TOSTRING), ta_native_key(TA_NATIVE_VALUEOF)};
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; ++i) {
        uint64_t method = ta_tag_prefix(TA_VOID);
        if (ta_record_lookup(state, (ta_record_key){record, &keys[i]}, &method) &&
            (ta_callable((ta_binary64){.bits = method}) || ta_tag_kind(method) == TA_ACCESSOR)) return true;
    }
    return !record;
}

/* ToString of an argument, its reference pushed; a Symbol is a TypeError. */
static bool ta_text_argument(ta_tinyscript_executor *state, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (kind == TA_RECORD && !ta_convertible_record(state, value))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert an object to a primitive value");
    return ta_value_string(state, value);
}

static bool ta_text_view(ta_tinyscript_executor *state, double ref, ta_string_view *view)
{
    return ta_string_view_at(state, ref, view) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* StringIndexOf (ECMA-262, 6.1.4.1) over UTF-16 units; SIZE_MAX when absent. */
static size_t ta_text_index(ta_bytes text, ta_bytes search, size_t from)
{
    size_t length = text.length / 2, width = search.length / 2;
    if (width > length) return SIZE_MAX;
    for (size_t position = from; position <= length - width; ++position)
        if (ta_text_matches(text, position, search)) return position;
    return SIZE_MAX;
}

/* A fresh array of `count` elements, every one the empty string, its reference pushed as a slot. */
static bool ta_text_array(ta_tinyscript_executor *state, uint32_t count)
{
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    uint64_t *values = count ? ta_allocate(ta_heap_arena(state), (size_t)count * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (!array || (count && !values)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i < count; ++i) values[i] = ta_pack_value(TA_STRING, INT32_MIN).bits;
    *array = (ta_array){.length = count, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count, .values = values}};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

/* Store the string on top of the stack as element `index` of the array below it, which this
 * operation made. */
static void ta_set_text_element(ta_tinyscript_executor *state, uint32_t index)
{
    double piece = ta_pop(state);
    ta_array *array = ta_new_array_at(state, ta_unpack_scalar(*ta_peek(state, 0)));
    array->elements.values[index] = ta_pack_value(TA_STRING, piece).bits;
}

typedef struct { double text, separator; uint32_t limit; } ta_split_input;

static bool ta_split_text(ta_tinyscript_executor *state, const ta_split_input *input)
{
    ta_string_view text, separator;
    if (!ta_text_view(state, input->text, &text) || !ta_text_view(state, input->separator, &separator)) return false;
    size_t length = text.units.length / 2, width = separator.units.length / 2;
    uint32_t count = 0;
    if (!width) count = length < input->limit ? (uint32_t)length : input->limit;
    else if (!length) count = 1;
    else {
        size_t position = 0, found;
        while (count < input->limit && (found = ta_text_index(text.units, separator.units, position)) != SIZE_MAX) {
            ++count;
            position = found + width;
        }
        if (count < input->limit) ++count;
    }
    if (!ta_text_array(state, count)) return false;
    size_t position = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (!ta_text_view(state, input->text, &text) || !ta_text_view(state, input->separator, &separator)) return false;
        size_t end = !width ? i + 1 : !length ? 0 : ta_text_index(text.units, separator.units, position);
        if (end == SIZE_MAX) end = length;
        if (!ta_text_range(state, &(ta_text_span){input->text, &text, width ? position : i, end})) return false;
        ta_set_text_element(state, i);
        position = end + width;
    }
    return true;
}

/* String.prototype.split (ECMA-262, 22.1.3.23) with a string separator; the receiver is neither
 * undefined nor null. */
static bool ta_string_split(ta_tinyscript_executor *state, const ta_text_arguments *call)
{
    ta_binary64 separator = call->first, limit = call->second;
    uint8_t kind = ta_tag_kind(call->receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.split requires a receiver");
    ta_pattern_method method = {separator, TA_WELL_KNOWN_SPLIT, TA_NATIVE_PROTO_REGEXP_SPLIT, false};
    if (!ta_pattern_protocol(state, &method)) return false;
    if (method.found) return ta_regexp_method(state, &(ta_method_call){method.builtin, separator, call->receiver, limit});
    if (!ta_text_argument(state, call->receiver)) return false;
    double text = ta_pop(state), number;
    uint32_t count = UINT32_MAX;
    if (ta_tag_kind(limit.bits) != TA_VOID) {
        if (!ta_require_number(state, limit, &number)) return false;
        count = ta_number_word(number);
    }
    if (!ta_text_argument(state, separator)) return false;
    double split = ta_pop(state);
    if (!count) return ta_text_array(state, 0);
    if (ta_tag_kind(separator.bits) == TA_VOID) {
        if (!ta_text_array(state, 1) || !ta_push(state, text)) return false;
        ta_set_text_element(state, 0);
        return true;
    }
    return ta_split_text(state, &(ta_split_input){text, split, count});
}

static ta_bytes ta_text_slice(ta_bytes text, size_t first, size_t last)
{
    return (ta_bytes){text.data + first * 2, (last - first) * 2};
}

typedef struct { ta_bytes text, search, replacement; } ta_replace_texts;

/* GetSubstitution (ECMA-262, 22.1.3.19.1) for a string pattern, which has no captures: $$, $&, $`
 * and $' are replaced, and every other $ is literal. Returns the bytes it writes, or would where
 * they do not fit. */
static uint64_t ta_substitute(const ta_replace_texts *texts, size_t position, ta_writer *out)
{
    uint64_t written = texts->replacement.length;
    size_t units = texts->replacement.length / 2, length = texts->text.length / 2;
    size_t tail = position + texts->search.length / 2, start = 0;
    for (size_t i = 0; i + 1 < units; ++i) {
        if (ta_text_unit(texts->replacement, i) != '$') continue;
        ta_bytes piece;
        switch (ta_text_unit(texts->replacement, i + 1)) {
            case '$': piece = ta_text_slice(texts->replacement, i, i + 1); break;
            case '&': piece = texts->search; break;
            case '`': piece = ta_text_slice(texts->text, 0, position); break;
            case '\'': piece = ta_text_slice(texts->text, tail < length ? tail : length, length); break;
            default: continue;
        }
        ta_write(out, ta_text_slice(texts->replacement, start, i));
        ta_write(out, piece);
        written = written + piece.length - 4u; /* $ and its letter give way to the piece. */
        start = ++i + 1;
    }
    ta_write(out, ta_text_slice(texts->replacement, start, units));
    return written;
}

typedef struct { ta_replace_texts texts; size_t first; bool all; } ta_replace_plan;

/* The replaced text, from the first match on. Returns its bytes: once they outgrow out, the scan
 * goes on to count them, until they pass a string's limit, so a text longer than a string can be
 * is known before a larger room. */
static uint64_t ta_replace_into(const ta_replace_plan *plan, ta_writer *out)
{
    const ta_replace_texts *texts = &plan->texts;
    size_t width = texts->search.length / 2, length = texts->text.length / 2, previous = 0, position = plan->first;
    uint64_t written = 0;
    do {
        ta_write(out, ta_text_slice(texts->text, previous, position));
        written += 2u * (uint64_t)(position - previous) + ta_substitute(texts, position, out);
        previous = position + width;
        position = !plan->all ? SIZE_MAX : ta_text_index(texts->text, texts->search, position + (width ? width : 1));
    } while (position != SIZE_MAX && !(out->failed && written > TA_TEXT_LIMIT_BYTES));
    ta_write(out, ta_text_slice(texts->text, previous, length));
    return written + 2u * (uint64_t)(length - previous);
}

/* String.prototype.replace and replaceAll (ECMA-262, 22.1.3.19 and 22.1.3.20) with a string
 * pattern and a string replacement. */
static bool ta_string_replace(ta_tinyscript_executor *state, const ta_text_arguments *call, bool all)
{
    bool regexp = false;
    uint32_t flags = 0;
    if (all && (!ta_is_regexp(state, call->first, &regexp) || (regexp && !ta_regexp_flags(state, call->first, &flags)))) return false;
    if (regexp && (flags & TA_REGEX_FLAGS_NULLISH))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.replaceAll requires the RegExp's flags");
    if (regexp && !(flags & TA_REGEXP_GLOBAL))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.replaceAll requires a global RegExp");
    uint8_t kind = ta_tag_kind(call->receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.replace requires a receiver");
    ta_pattern_method method = {call->first, TA_WELL_KNOWN_REPLACE, TA_NATIVE_PROTO_REGEXP_REPLACE, false};
    if (!ta_pattern_protocol(state, &method)) return false;
    /* RegExp's @@replace pushes a packed string; this function's callers pack a reference. */
    if (method.found)
        return ta_regexp_method(state, &(ta_method_call){method.builtin, call->first, call->receiver, call->second}) &&
               ta_push(state, ta_unpack_scalar(ta_pop_slot(state)));
    if (!ta_text_argument(state, call->receiver) || !ta_text_argument(state, call->first)) return false;
    if (ta_callable(call->second)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (!ta_text_argument(state, call->second)) return false;
    double replacement = ta_pop(state), search = ta_pop(state), text = ta_pop(state);
    ta_string_view views[3];
    if (!ta_text_view(state, text, &views[0]) || !ta_text_view(state, search, &views[1]) ||
        !ta_text_view(state, replacement, &views[2])) return false;
    ta_replace_plan plan = {{views[0].units, views[1].units, views[2].units}, 0, all};
    plan.first = ta_text_index(plan.texts.text, plan.texts.search, 0);
    if (plan.first == SIZE_MAX) return ta_push(state, text);
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do if (!ta_text_within_limit(state, ta_replace_into(&plan, &builder.writer))) return false;
    while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder);
}

/* Appends value to an internal array. */
static bool ta_text_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length)) || !ta_push_slot(state, value) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

bool ta_string_replace_matches(ta_tinyscript_executor *state, const ta_method_call *call, ta_replace_matches *matches)
{
    matches->started = false;
    matches->text = call->receiver;
    uint8_t kind = ta_tag_kind(call->argument.bits);
    if (ta_tag_kind(call->receiver.bits) != TA_STRING || kind == TA_SYMBOL) return true;
    if (ta_object_type(kind)) { /* A RegExp's own @@replace; any other object stays with the guest body. */
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_REPLACE);
        uint64_t method = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){call->argument, &key}, &method);
        if (method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_REPLACE).bits) return true;
        return ta_regexp_replace_matches(state, call->argument, matches);
    }
    if (!ta_text_argument(state, call->argument)) return false;
    ta_binary64 search = ta_pack_value(TA_STRING, ta_pop(state));
    if (!ta_push_slot(state, search) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    matches->calls = ta_pack_value(TA_ARRAY, ta_pop(state));
    matches->position_at = 1;
    if (!ta_push_slot(state, matches->text) || !ta_push_slot(state, matches->calls)) return false;
    ta_string_view views[2];
    if (!ta_text_view(state, ta_unpack_scalar(matches->text), &views[0]) || !ta_text_view(state, ta_unpack_scalar(search), &views[1]))
        return false;
    size_t width = views[1].units.length / 2;
    for (size_t position = ta_text_index(views[0].units, views[1].units, 0); position != SIZE_MAX;
         position = matches->all ? ta_text_index(views[0].units, views[1].units, position + (width ? width : 1)) : SIZE_MAX) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        ta_binary64 arguments = ta_pack_value(TA_ARRAY, ta_pop(state));
        if (!ta_push_slot(state, arguments) || !ta_text_append(state, arguments, search) ||
            !ta_text_append(state, arguments, ta_pack_value(TA_NUMBER, (double)position)) ||
            !ta_text_append(state, arguments, matches->text) || !ta_text_append(state, matches->calls, arguments)) return false;
        ta_drop(state, 1);
        /* Read again: the arrays' allocations may have moved the heap's strings. */
        if (!ta_text_view(state, ta_unpack_scalar(matches->text), &views[0]) || !ta_text_view(state, ta_unpack_scalar(search), &views[1]))
            return false;
    }
    matches->started = true;
    return true;
}

/* String.prototype.match and matchAll (ECMA-262, 22.1.3.13 and 22.1.3.14): RegExp's @@match or
 * @@matchAll runs, on the pattern or on RegExpCreate(pattern, undefined or "g"). */
static bool ta_string_match(ta_tinyscript_executor *state, const ta_text_arguments *call, bool all)
{
    uint8_t kind = ta_tag_kind(call->receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.match requires a receiver");
    if (!all && kind == TA_STRING && ta_tag_kind(call->first.bits) == TA_RECORD) {
        ta_bc_binary_op op = {.left = call->first, .right = call->receiver};
        if (ta_regexp_string_match(state, &op)) return ta_push_slot(state, op.result);
    }
    bool regexp = false;
    uint32_t flags = 0;
    if (all && (!ta_is_regexp(state, call->first, &regexp) || (regexp && !ta_regexp_flags(state, call->first, &flags)))) return false;
    if (regexp && (flags & TA_REGEX_FLAGS_NULLISH))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.matchAll requires the RegExp's flags");
    if (regexp && !(flags & TA_REGEXP_GLOBAL))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.matchAll requires a global RegExp");
    ta_pattern_method method = {call->first, all ? TA_WELL_KNOWN_MATCHALL : TA_WELL_KNOWN_MATCH,
                                all ? TA_NATIVE_PROTO_REGEXP_MATCHALL : TA_NATIVE_PROTO_REGEXP_MATCH, false};
    if (!ta_pattern_protocol(state, &method)) return false;
    if (method.found)
        return ta_regexp_method(state, &(ta_method_call){method.builtin, call->first, call->receiver, ta_pack_value(TA_VOID, 0)});
    if (!ta_text_argument(state, call->receiver)) return false;
    double global = (double)INT32_MIN + 1 + 'g';
    if (!ta_regexp_create(state, call->first, all ? ta_pack_value(TA_STRING, global) : ta_pack_value(TA_VOID, 0))) return false;
    method.pattern = ta_pop_slot(state);
    ta_binary64 text = ta_pack_value(TA_STRING, ta_pop(state));
    if (!ta_pattern_protocol(state, &method)) return false;
    if (!method.found) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_regexp_method(state, &(ta_method_call){method.builtin, method.pattern, text, ta_pack_value(TA_VOID, 0)});
}

static const uint8_t ta_raw_name[] = {'r', 0, 'a', 0, 'w', 0};

/* A value Get read, or UNSUPPORTED when it is an accessor: its getter would be a guest call. */
static bool ta_data_value(ta_tinyscript_executor *state, uint64_t raw, ta_binary64 *value)
{
    if (ta_tag_kind(raw) == TA_ACCESSOR) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *value = (ta_binary64){.bits = raw};
    return true;
}

/* String.raw (ECMA-262, 22.1.2.4): the raw strings of the template object interleaved with the
 * substitutions, up to ToLength(raw.length) strings. */
bool ta_string_raw(ta_tinyscript_executor *state, ta_native_arguments args)
{
    ta_binary64 template = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(template.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.raw requires a template object");
    ta_binary64 raw = ta_pack_value(TA_VOID, 0);
    if (ta_object_type(kind)) {
        ta_tinyscript_value name = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {ta_raw_name, sizeof ta_raw_name}};
        ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &name);
        if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
        ta_key key;
        if (!ta_compute_property_key(state, ta_pack_value(TA_STRING, ta_pop(state)), &key)) return false;
        uint64_t found;
        if (ta_chain_lookup(state, (ta_key_query){template, &key}, &found) && !ta_data_value(state, found, &raw)) return false;
    }
    kind = ta_tag_kind(raw.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.raw requires a raw property");
    uint64_t count;
    if (!ta_array_like_length(state, raw, &count)) return false;
    uint32_t first = ta_stack_depth(state);
    for (uint64_t i = 0; i < count; ++i) {
        uint64_t element;
        ta_binary64 segment;
        if (!ta_array_like_index(state, (ta_index_read){.receiver = raw, .index = i}, &element) || !ta_data_value(state, element, &segment) ||
            !ta_text_argument(state, segment)) return false;
        if (i + 1 == count) break;
        if (i + 1 < args.count && !ta_text_argument(state, args.values[i + 1])) return false;
    }
    return ta_join_text_parts(state, first);
}


/* Case mapping (ECMA-262, 22.1.3.28 and 22.1.3.30): Unicode's full mappings in the root locale. */

static bool ta_ucd_has(const uint32_t *bounds, size_t count, uint32_t point)
{
    size_t low = 0, high = count; /* low becomes the number of bounds at or below point */
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (bounds[middle] <= point) low = middle + 1;
        else high = middle;
    }
    return low & 1;
}

static bool ta_cased(uint32_t point)
{
    return ta_ucd_has(ta_ucd_cased, sizeof ta_ucd_cased / sizeof *ta_ucd_cased, point);
}

static bool ta_case_ignorable(uint32_t point)
{
    return ta_ucd_has(ta_ucd_case_ignorable, sizeof ta_ucd_case_ignorable / sizeof *ta_ucd_case_ignorable, point);
}

static uint32_t ta_simple_case(uint32_t point, bool upper)
{
    if (point < 128) {
        if (upper) return point >= 'a' && point <= 'z' ? point - 32 : point;
        return point >= 'A' && point <= 'Z' ? point + 32 : point;
    }
    const uint32_t *runs = upper ? ta_ucd_upper_runs : ta_ucd_lower_runs;
    const int32_t *deltas = upper ? ta_ucd_upper_deltas : ta_ucd_lower_deltas;
    size_t low = 0, high = upper ? sizeof ta_ucd_upper_runs / sizeof *ta_ucd_upper_runs
                                 : sizeof ta_ucd_lower_runs / sizeof *ta_ucd_lower_runs;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if ((runs[middle] & 0x1FFFFF) <= point) low = middle + 1;
        else high = middle;
    }
    if (!low) return point;
    uint32_t run = runs[low - 1], start = run & 0x1FFFFF, count = ((run >> 21) & 0x3FF) + 1, stride = (run >> 31) + 1;
    uint32_t offset = point - start;
    if (offset % stride || offset / stride >= count) return point;
    return (uint32_t)((int32_t)point + deltas[low - 1]);
}

/* SpecialCasing's mapping of point, packed as (offset << 2) | length, or 0. */
static uint16_t ta_special_case(uint32_t point, bool upper)
{
    size_t low = 0, high = sizeof ta_ucd_specials / sizeof *ta_ucd_specials, end = high;
    if (point < ta_ucd_specials[0].code) return 0;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ta_ucd_specials[middle].code < point) low = middle + 1;
        else high = middle;
    }
    if (low == end || ta_ucd_specials[low].code != point) return 0;
    return upper ? ta_ucd_specials[low].upper : ta_ucd_specials[low].lower;
}

/* The code point at index, and its width in units; an unpaired surrogate is itself. */
static uint32_t ta_point_at(ta_bytes text, size_t index, size_t *width)
{
    uint32_t unit = ta_text_unit(text, index);
    *width = 1;
    if (unit >= 0xD800 && unit < 0xDC00 && index + 1 < text.length / 2) {
        uint32_t next = ta_text_unit(text, index + 1);
        if (next >= 0xDC00 && next < 0xE000) {
            *width = 2;
            return 0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00);
        }
    }
    return unit;
}

/* The code point that ends before index. */
static uint32_t ta_point_before(ta_bytes text, size_t index, size_t *width)
{
    uint32_t unit = ta_text_unit(text, index - 1);
    *width = 1;
    if (unit >= 0xDC00 && unit < 0xE000 && index >= 2) {
        uint32_t previous = ta_text_unit(text, index - 2);
        if (previous >= 0xD800 && previous < 0xDC00) {
            *width = 2;
            return 0x10000 + ((previous - 0xD800) << 10) + (unit - 0xDC00);
        }
    }
    return unit;
}

/* Final_Sigma (Unicode 3.13, Table 3-17): a cased letter and then case-ignorable ones before the
 * sigma at index, and not case-ignorable ones and then a cased letter after it. A letter both cased
 * and case-ignorable (U+0345) is skipped as case-ignorable, as ICU does and test262 expects. */
static bool ta_final_sigma(ta_bytes text, size_t index)
{
    size_t width, position = index;
    bool before = false;
    while (position) {
        uint32_t point = ta_point_before(text, position, &width);
        if (!ta_case_ignorable(point)) { before = ta_cased(point); break; }
        position -= width;
    }
    if (!before) return false;
    for (position = index + 1; position < text.length / 2; position += width) {
        uint32_t point = ta_point_at(text, position, &width);
        if (!ta_case_ignorable(point)) return !ta_cased(point);
    }
    return true;
}

static void ta_text_point(ta_writer *out, uint32_t point)
{
    uint8_t units[4];
    size_t length = 2;
    if (point >= 0x10000) {
        uint32_t high = 0xD800 + ((point - 0x10000) >> 10), low = 0xDC00 + ((point - 0x10000) & 0x3FF);
        units[0] = (uint8_t)high, units[1] = (uint8_t)(high >> 8), units[2] = (uint8_t)low, units[3] = (uint8_t)(low >> 8);
        length = 4;
    } else units[0] = (uint8_t)point, units[1] = (uint8_t)(point >> 8);
    ta_write(out, (ta_bytes){units, length});
}

typedef struct { ta_bytes text; size_t index; bool upper; } ta_case_site;

/* Emits the mapping of the code point at the site, or with out NULL only reports whether it
 * changes; width receives the code point's width in units. */
static bool ta_map_case(const ta_case_site *site, ta_writer *out, size_t *width)
{
    uint32_t point = ta_point_at(site->text, site->index, width);
    uint16_t special = ta_special_case(point, site->upper);
    if (special) {
        if (out)
            for (uint16_t i = 0; i < (special & 3); ++i) ta_text_point(out, ta_ucd_special_pool[(special >> 2) + i]);
        return true;
    }
    uint32_t mapped = !site->upper && point == 0x3A3 && ta_final_sigma(site->text, site->index)
        ? 0x3C2 : ta_simple_case(point, site->upper);
    if (out) ta_text_point(out, mapped);
    return mapped != point;
}

/* The mapped text from the site's index on. */
static void ta_case_into(ta_case_site site, ta_writer *out)
{
    size_t length = site.text.length / 2, width;
    ta_write(out, ta_text_slice(site.text, 0, site.index));
    for (; site.index < length && !out->failed; site.index += width) ta_map_case(&site, out, &width);
}

static bool ta_string_case(ta_tinyscript_executor *state, ta_binary64 receiver, bool upper)
{
    if (!ta_text_argument(state, receiver)) return false;
    double text = ta_pop(state);
    ta_string_view view;
    if (!ta_text_view(state, text, &view)) return false;
    size_t length = view.units.length / 2, width;
    ta_case_site site = {view.units, 0, upper};
    for (; site.index < length && !ta_map_case(&site, NULL, &width); site.index += width) {}
    if (site.index == length) return ta_push_slot(state, ta_pack_value(TA_STRING, text));
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do ta_case_into(site, &builder.writer);
    while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* Normalization (Unicode Standard Annex #15; ECMA-262, 22.1.3.15) and the code point comparison of
 * canonically equivalent forms localeCompare makes without Intl (22.1.3.12). */

typedef enum {
    TA_HANGUL_S = 0xAC00, TA_HANGUL_L = 0x1100, TA_HANGUL_V = 0x1161, TA_HANGUL_T = 0x11A7,
    TA_HANGUL_L_COUNT = 19, TA_HANGUL_V_COUNT = 21, TA_HANGUL_T_COUNT = 28,
    TA_HANGUL_N_COUNT = TA_HANGUL_V_COUNT * TA_HANGUL_T_COUNT, TA_HANGUL_S_COUNT = TA_HANGUL_L_COUNT * TA_HANGUL_N_COUNT
} ta_hangul;

static const uint32_t ta_no_composite = UINT32_MAX;

uint32_t ta_unicode_combining_class(uint32_t point)
{
    if (point < 0x300) return 0;
    size_t low = 0, high = sizeof ta_ucd_combining_classes / sizeof *ta_ucd_combining_classes;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if ((ta_ucd_combining_classes[middle] >> 8) <= point) low = middle + 1;
        else high = middle;
    }
    return low ? ta_ucd_combining_classes[low - 1] & 0xFF : 0;
}

typedef struct { const uint32_t *runs; const uint16_t *pool; size_t count; } ta_decomposition_table;

/* The UTF-16 units of point's full decomposition in table, or none. */
static ta_bytes ta_decomposition_units(const ta_decomposition_table *table, uint32_t point)
{
    size_t low = 0, high = table->count;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if ((table->runs[2 * middle] & 0x1FFFFF) <= point) low = middle + 1;
        else high = middle;
    }
    if (!low) return (ta_bytes){NULL, 0};
    uint32_t head = table->runs[2 * (low - 1)], place = table->runs[2 * (low - 1) + 1];
    uint32_t start = head & 0x1FFFFF, units = (head >> 21) + 1;
    if (point - start >= (place & 0xFFFF)) return (ta_bytes){NULL, 0};
    const uint16_t *first = table->pool + (place >> 16) + (point - start) * units;
    return (ta_bytes){(const uint8_t *)first, units * 2};
}

typedef struct { uint32_t *points; size_t count; bool compatibility; } ta_point_list;

static void ta_append_point(ta_point_list *list, uint32_t point)
{
    if (list->points) list->points[list->count] = point;
    ++list->count;
}

/* Appends point's full decomposition: Hangul syllables by arithmetic (Unicode 3.12), the rest from
 * the tables, compatibility mappings first when the form asks for them. */
static void ta_decompose_point(ta_point_list *list, uint32_t point)
{
    if (point >= TA_HANGUL_S && point < TA_HANGUL_S + TA_HANGUL_S_COUNT) {
        uint32_t index = point - TA_HANGUL_S;
        ta_append_point(list, TA_HANGUL_L + index / TA_HANGUL_N_COUNT);
        ta_append_point(list, TA_HANGUL_V + index % TA_HANGUL_N_COUNT / TA_HANGUL_T_COUNT);
        if (index % TA_HANGUL_T_COUNT) ta_append_point(list, TA_HANGUL_T + index % TA_HANGUL_T_COUNT);
        return;
    }
    static const ta_decomposition_table canonical = {ta_ucd_canonical_runs, ta_ucd_canonical_pool,
        sizeof ta_ucd_canonical_runs / sizeof *ta_ucd_canonical_runs / 2};
    static const ta_decomposition_table compatible = {ta_ucd_compatibility_runs, ta_ucd_compatibility_pool,
        sizeof ta_ucd_compatibility_runs / sizeof *ta_ucd_compatibility_runs / 2};
    ta_bytes units = {NULL, 0};
    if (point >= 0xA0) {
        if (list->compatibility) units = ta_decomposition_units(&compatible, point);
        if (!units.length) units = ta_decomposition_units(&canonical, point);
    }
    if (!units.length) {
        ta_append_point(list, point);
        return;
    }
    size_t width;
    for (size_t index = 0; index < units.length / 2; index += width) ta_append_point(list, ta_point_at(units, index, &width));
}

/* Canonical ordering (Unicode 3.11, D109): each run of non-starters sorted by class, stably. */
static void ta_order_marks(ta_point_list *list)
{
    for (size_t index = 1; index < list->count; ++index) {
        uint32_t point = list->points[index], class = ta_unicode_combining_class(point);
        size_t place = index;
        for (; class && place > 0 && ta_unicode_combining_class(list->points[place - 1]) > class; --place)
            list->points[place] = list->points[place - 1];
        list->points[place] = point;
    }
}

static uint32_t ta_composite(uint32_t first, uint32_t second)
{
    if (first >= TA_HANGUL_L && first < TA_HANGUL_L + TA_HANGUL_L_COUNT && second >= TA_HANGUL_V &&
        second < TA_HANGUL_V + TA_HANGUL_V_COUNT)
        return TA_HANGUL_S + ((first - TA_HANGUL_L) * TA_HANGUL_V_COUNT + second - TA_HANGUL_V) * TA_HANGUL_T_COUNT;
    if (first >= TA_HANGUL_S && first < TA_HANGUL_S + TA_HANGUL_S_COUNT && (first - TA_HANGUL_S) % TA_HANGUL_T_COUNT == 0 &&
        second > TA_HANGUL_T && second < TA_HANGUL_T + TA_HANGUL_T_COUNT)
        return first + second - TA_HANGUL_T;
    if (first >= 1u << 17) return ta_no_composite;
    size_t low = 0, high = sizeof ta_ucd_composition_seconds / sizeof *ta_ucd_composition_seconds;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ta_ucd_composition_seconds[middle] < second) low = middle + 1;
        else high = middle;
    }
    if (low == sizeof ta_ucd_composition_seconds / sizeof *ta_ucd_composition_seconds || ta_ucd_composition_seconds[low] != second)
        return ta_no_composite;
    uint32_t key = (uint32_t)low << 17 | first;
    low = 0, high = sizeof ta_ucd_composition_keys / sizeof *ta_ucd_composition_keys;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (ta_ucd_composition_keys[middle] < key) low = middle + 1;
        else high = middle;
    }
    if (low == sizeof ta_ucd_composition_keys / sizeof *ta_ucd_composition_keys || ta_ucd_composition_keys[low] != key)
        return ta_no_composite;
    return (uint32_t)((int32_t)first + ta_ucd_composition_deltas[low]);
}

/* Canonical composition (Unicode 3.11, D117), in place: a character combines with the last starter
 * when nothing between them blocks it. */
static void ta_compose_points(ta_point_list *list)
{
    if (list->count < 2) return;
    size_t starter = 0, written = 1;
    uint32_t last = ta_unicode_combining_class(list->points[0]) ? 256 : 0;
    for (size_t index = 1; index < list->count; ++index) {
        uint32_t point = list->points[index], class = ta_unicode_combining_class(point);
        uint32_t composite = last < class || last == 0 ? ta_composite(list->points[starter], point) : ta_no_composite;
        if (composite != ta_no_composite && (last < class || last == 0)) {
            list->points[starter] = composite;
            continue;
        }
        if (class == 0) starter = written;
        last = class;
        list->points[written++] = point;
    }
    list->count = written;
}

typedef enum { TA_FORM_NFC, TA_FORM_NFD, TA_FORM_NFKC, TA_FORM_NFKD } ta_normal_form;

/* Pushes nothing: fills list with text's code points in form, from scratch at the heap's end. */
typedef struct { ta_bytes text; ta_normal_form form; } ta_normalization;

static bool ta_normal_points(ta_tinyscript_executor *state, ta_normalization normalization, ta_point_list *list)
{
    ta_bytes text = normalization.text;
    ta_normal_form form = normalization.form;
    *list = (ta_point_list){NULL, 0, form == TA_FORM_NFKC || form == TA_FORM_NFKD};
    size_t width;
    for (int pass = 0; pass < 2; ++pass) {
        for (size_t index = 0; index < text.length / 2; index += width) ta_decompose_point(list, ta_point_at(text, index, &width));
        if (pass) break;
        if (list->count > SIZE_MAX / sizeof *list->points) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        list->points = list->count ? ta_allocate(ta_heap_arena(state), list->count * sizeof *list->points, _Alignof(uint32_t)) : NULL;
        if (list->count && !list->points) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!list->count) return true;
        list->count = 0;
    }
    ta_order_marks(list);
    if (form == TA_FORM_NFC || form == TA_FORM_NFKC) ta_compose_points(list);
    return true;
}

static const uint8_t ta_form_names[][8] = {
    {'N', 0, 'F', 0, 'C', 0}, {'N', 0, 'F', 0, 'D', 0}, {'N', 0, 'F', 0, 'K', 0, 'C', 0}, {'N', 0, 'F', 0, 'K', 0, 'D', 0}};

static bool ta_string_normalize(ta_tinyscript_executor *state, const ta_text_arguments *call)
{
    if (!ta_text_argument(state, call->receiver)) return false;
    ta_normal_form form = TA_FORM_NFC;
    if (ta_tag_kind(call->first.bits) != TA_VOID) {
        if (!ta_text_argument(state, call->first)) return false;
        ta_string_view name;
        if (!ta_text_view(state, ta_pop(state), &name)) return false;
        for (form = TA_FORM_NFC; form <= TA_FORM_NFKD; ++form) {
            size_t length = form < TA_FORM_NFKC ? 6 : 8;
            if (name.units.length == length && ta_text_matches(name.units, 0, (ta_bytes){ta_form_names[form], length})) break;
        }
        if (form > TA_FORM_NFKD)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "The normalization form should be one of NFC, NFD, NFKC, NFKD");
    }
    double text = ta_pop(state);
    ta_string_view view;
    if (!ta_text_view(state, text, &view)) return false;
    size_t index = 0;
    while (index < view.units.length / 2 && ta_text_unit(view.units, index) < 0xA0) ++index;
    if (index == view.units.length / 2) return ta_push_slot(state, ta_pack_value(TA_STRING, text));
    ta_point_list list;
    if (!ta_normal_points(state, (ta_normalization){view.units, form}, &list)) return false;
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do
        for (size_t point = 0; point < list.count && !builder.writer.failed; ++point) ta_text_point(&builder.writer, list.points[point]);
    while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_string_locale_compare(ta_tinyscript_executor *state, const ta_text_arguments *call)
{
    if (!ta_text_argument(state, call->receiver) || !ta_text_argument(state, call->first)) return false;
    double that = ta_pop(state), text = ta_pop(state);
    ta_string_view views[2];
    ta_point_list lists[2];
    if (!ta_text_view(state, text, &views[0]) || !ta_text_view(state, that, &views[1])) return false;
    if (!ta_normal_points(state, (ta_normalization){views[0].units, TA_FORM_NFD}, &lists[0]) ||
        !ta_normal_points(state, (ta_normalization){views[1].units, TA_FORM_NFD}, &lists[1])) return false;
    double order = 0;
    for (size_t index = 0; order == 0; ++index) {
        bool ended = index == lists[0].count, other = index == lists[1].count;
        if (ended || other) {
            order = ended == other ? 0 : ended ? -1 : 1;
            break;
        }
        uint32_t left = lists[0].points[index], right = lists[1].points[index];
        if (left != right) order = left < right ? -1 : 1;
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, order));
}

/* split, replace, replaceAll, match and matchAll: a RegExp kernel they reach may pause, since a
 * replay repeats them (ta_native_journal). */
static bool ta_text_pattern_method(ta_tinyscript_executor *state, uint32_t id, const ta_text_arguments *call)
{
    switch (id) {
        case TA_NATIVE_PROTO_STRING_SPLIT: return ta_string_split(state, call);
        case TA_NATIVE_PROTO_STRING_REPLACE: case TA_NATIVE_PROTO_STRING_REPLACEALL:
            return ta_string_replace(state, call, id == TA_NATIVE_PROTO_STRING_REPLACEALL) &&
                ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        case TA_NATIVE_PROTO_STRING_MATCH: return ta_string_match(state, call, false);
        default: return ta_string_match(state, call, true);
    }
}

/* String.prototype.substr (B.2.2.1): a negative start counts from the end; the length, when given,
 * is clamped to what remains. */
static bool ta_string_substr(ta_tinyscript_executor *state, const ta_text_arguments *call)
{
    if (!ta_text_argument(state, call->receiver)) return false;
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_text_view(state, ref, &view)) return false;
    size_t length = view.units.length / 2;
    double start, count = (double)length;
    if (!ta_require_number(state, call->first, &start)) return false;
    if (ta_tag_kind(call->second.bits) != TA_VOID && !ta_require_number(state, call->second, &count)) return false;
    size_t first = ta_text_position(start, length, true);
    size_t width = ta_text_position(count, length - first, false);
    return ta_text_range(state, &(ta_text_span){ref, &view, first, first + width}) &&
        ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* CreateHTML's tag and attribute (B.2.2.2.1) for each HTML method, by native id from
 * PROTO_STRING_ANCHOR, in the ids' order. */
typedef struct { const char *tag, *attribute; } ta_html_method;
static const ta_html_method ta_html_methods[] = {
    {"a", "name"}, {"big", ""}, {"blink", ""}, {"b", ""}, {"tt", ""}, {"font", "color"}, {"font", "size"},
    {"i", ""}, {"a", "href"}, {"small", ""}, {"strike", ""}, {"sub", ""}, {"sup", ""},
};
_Static_assert(sizeof ta_html_methods / sizeof ta_html_methods[0] == TA_NATIVE_PROTO_STRING_SUP - TA_NATIVE_PROTO_STRING_ANCHOR + 1,
    "one HTML method per native id from anchor to sup");

/* UTF-16 units copied into the text; in an attribute value each quotation mark becomes &quot;. */
static void ta_html_units(ta_writer *out, ta_bytes units, bool attribute)
{
    for (size_t index = 0; index < units.length / 2; ++index) {
        if (attribute && ta_text_unit(units, index) == '"') {
            ta_write_ascii_units(out, ta_text("&quot;"));
            continue;
        }
        ta_write_byte(out, units.data[index * 2]);
        ta_write_byte(out, units.data[index * 2 + 1]);
    }
}

static bool ta_string_html(ta_tinyscript_executor *state, uint32_t id, const ta_text_arguments *call)
{
    const ta_html_method *method = &ta_html_methods[id - TA_NATIVE_PROTO_STRING_ANCHOR];
    ta_bytes tag = ta_text(method->tag), attribute = ta_text(method->attribute);
    if (!ta_text_argument(state, call->receiver)) return false;
    if (attribute.length && !ta_text_argument(state, call->first)) return false;
    ta_string_view value = {0}, text;
    if (attribute.length && !ta_text_view(state, ta_pop(state), &value)) return false;
    if (!ta_text_view(state, ta_pop(state), &text)) return false;
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        ta_writer *out = &builder.writer;
        ta_write_ascii_units(out, ta_text("<"));
        ta_write_ascii_units(out, tag);
        if (attribute.length) {
            ta_write_ascii_units(out, ta_text(" "));
            ta_write_ascii_units(out, attribute);
            ta_write_ascii_units(out, ta_text("=\""));
            ta_html_units(out, value.units, true);
            ta_write_ascii_units(out, ta_text("\""));
        }
        ta_write_ascii_units(out, ta_text(">"));
        ta_html_units(out, text.units, false);
        ta_write_ascii_units(out, ta_text("</"));
        ta_write_ascii_units(out, tag);
        ta_write_ascii_units(out, ta_text(">"));
    } while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_text_protocol_method(ta_tinyscript_executor *state, uint32_t id, const ta_text_arguments *call)
{
    if (id >= TA_NATIVE_PROTO_STRING_ANCHOR && id <= TA_NATIVE_PROTO_STRING_SUP) return ta_string_html(state, id, call);
    if (id == TA_NATIVE_PROTO_STRING_SUBSTR) return ta_string_substr(state, call);
    switch (id) {
        case TA_NATIVE_PROTO_STRING_SPLIT: case TA_NATIVE_PROTO_STRING_REPLACE: case TA_NATIVE_PROTO_STRING_REPLACEALL:
        case TA_NATIVE_PROTO_STRING_MATCH: case TA_NATIVE_PROTO_STRING_MATCHALL: {
            ta_native_journal_begin(state);
            bool ok = ta_text_pattern_method(state, id, call);
            ta_native_journal_end(state);
            return ok;
        }
        case TA_NATIVE_PROTO_STRING_TOLOWERCASE: return ta_string_case(state, call->receiver, false);
        case TA_NATIVE_PROTO_STRING_TOUPPERCASE: return ta_string_case(state, call->receiver, true);
        case TA_NATIVE_PROTO_STRING_TOLOCALELOWERCASE: case TA_NATIVE_PROTO_STRING_TOLOCALEUPPERCASE: {
            bool upper = id == TA_NATIVE_PROTO_STRING_TOLOCALEUPPERCASE;
            ta_binary64 text = call->receiver;
            if (!(ta_unbuilt_families(state) & TA_FAMILY_INTL) && !ta_intl_case_text(state, &(ta_intl_case){text, call->first, upper}, &text)) return false;
            return ta_string_case(state, text, upper);
        }
        case TA_NATIVE_PROTO_STRING_LOCALECOMPARE: return ta_string_locale_compare(state, call);
        case TA_NATIVE_PROTO_STRING_NORMALIZE: return ta_string_normalize(state, call);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* The case tables, for the regular expression engine's Canonicalize (regexp.h). */
uint32_t ta_unicode_simple_case(uint32_t point, bool upper)
{
    return ta_simple_case(point, upper);
}

bool ta_unicode_special_upper(uint32_t point)
{
    return ta_special_case(point, true) != 0;
}

const uint32_t *ta_unicode_cased_bounds(size_t *count)
{
    *count = sizeof ta_ucd_cased / sizeof *ta_ucd_cased;
    return ta_ucd_cased;
}
