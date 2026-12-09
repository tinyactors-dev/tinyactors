/* Built-in RegExp: the constructor, the prototype, objects over their image descriptors or over
 * programs compiled at run time, and the native kernels that run the backtracking engine
 * (d-regexp-engine): exec, test, the flag getters, toString, @@search, @@match, @@matchAll and its
 * iterator, @@replace and @@split. */
#include "builtin.h"
#include "regexp.h"

/* An image descriptor's words: the spelling, the flags text, the DFA's classes (0: none),
 * transitions, accepting, width and end_only, the ta_regexp_flag set, and the program's index in
 * tinyscript.regexp. */
enum { TA_DESCRIPTOR_CLASSES = 2, TA_DESCRIPTOR_FLAGS = 7, TA_DESCRIPTOR_PROGRAM = 8, TA_DESCRIPTOR_BYTES = 36 };
/* A RegExp made at run time names its entry (TA_REGEXP_RUNTIME): an array of its source as
 * EscapeRegExpPattern spells it, its flags text and ta_regexp_flag set (in ta_regexp_fact's order),
 * then its program, whose bytes are a string's units (an odd length padded with a zero byte). The
 * session's cache (TA_WELL_KNOWN_REGEXP_CACHE) holds the last entries by source and flag set,
 * direct-mapped, so RegExps of one pattern share a program; the RegExps hold their entries, so an
 * entry the cache drops lives while one refers to it. */
enum { TA_REGEXP_ENTRY_PROGRAM = TA_REGEXP_FACT_SET + 1, TA_REGEXP_ENTRY_FIELDS, TA_REGEXP_CACHE_SLOTS = 8 };
/* The cache's slots past its entries: the legacy features' array, then the prototype and the field
 * epoch of the last check that found its RegExps' protocol plain (ta_regexp_chain_known). */
enum { TA_REGEXP_PLAIN_PROTOTYPE = TA_REGEXP_CACHE_SLOTS + 1, TA_REGEXP_PLAIN_EPOCH, TA_REGEXP_BUILTIN_PROTOTYPE,
       TA_REGEXP_BUILTIN_EPOCH, TA_REGEXP_CACHE_LENGTH };
/* The cache's slot after its entries holds what the RegExp legacy features read (Annex B, the
 * constructor's input, lastMatch, ... and $1 to $9): an array of input, which RegExp.input sets,
 * the string the last successful match ran on, the start and end of its groups 0 to 9 and of its
 * last group, as numbers (TA_REGEXP_UNSET for none). An engine's load makes it, so a match only
 * writes it. */
enum {
    TA_LEGACY_INPUT, TA_LEGACY_SUBJECT, TA_LEGACY_GROUPS, TA_LEGACY_GROUP_COUNT = 10,
    TA_LEGACY_LAST_PAREN = TA_LEGACY_GROUPS + 2 * TA_LEGACY_GROUP_COUNT, TA_LEGACY_FIELDS = TA_LEGACY_LAST_PAREN + 2
};
/* The steps an engine run may take where it cannot pause: outside a kernel a replay repeats, or
 * once its log is full (d-native-fuel). */
static const uint64_t ta_regexp_steps = (uint64_t)1 << 32;
/* A resume object (hot.pending): its kind, the paused call (ta_pending_call), the value the kernel
 * set aside, its log of finished engine runs (their words as a string's units) and how many it
 * holds, and the paused run's words: TA_PAUSED_HEADER words of its registers, then its slots and
 * its backtrack stack. */
enum {
    TA_PENDING_KIND, TA_PENDING_NATIVE, TA_PENDING_RECEIVER, TA_PENDING_ARGUMENT, TA_PENDING_SECOND,
    TA_PENDING_TRUTH, TA_PENDING_ASIDE, TA_PENDING_LOG, TA_PENDING_COUNT, TA_PENDING_PAUSED, TA_PENDING_FIELDS
};
enum { TA_PAUSED_PC, TA_PAUSED_POSITION, TA_PAUSED_START, TA_PAUSED_PHASE, TA_PAUSED_SLOTS, TA_PAUSED_STACK, TA_PAUSED_HEADER };

static uint32_t ta_regex_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* The regexp field of a RegExp object (an image descriptor or TA_REGEXP_RUNTIME and an entry), or
 * 0 for any other value. */
uint32_t ta_regexp_descriptor(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return 0;
    const ta_object *entry = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return entry && entry->kind == TA_OBJECT_RECORD ? entry->value.ordinary.regexp : 0;
}

static uint32_t ta_descriptor_word(const ta_tinyscript_executor *state, uint32_t descriptor, unsigned field)
{
    return ta_regex_word(ta_module_data(state).data + descriptor + 4 * field);
}

static const uint64_t *ta_regexp_entry(const ta_tinyscript_executor *state, uint32_t regexp)
{
    return ta_array_at(state, regexp & ~TA_REGEXP_RUNTIME)->elements.values;
}

uint64_t ta_regexp_fact(const ta_tinyscript_executor *state, uint32_t regexp, enum ta_regexp_fact fact)
{
    if (regexp & TA_REGEXP_RUNTIME) return ta_regexp_entry(state, regexp)[fact];
    if (fact == TA_REGEXP_FACT_SET) return ta_pack_value(TA_NUMBER, ta_descriptor_word(state, regexp, TA_DESCRIPTOR_FLAGS)).bits;
    return ta_pack_value(TA_STRING, ta_descriptor_word(state, regexp, fact)).bits;
}

static uint32_t ta_regexp_set(const ta_tinyscript_executor *state, uint32_t regexp)
{
    return (uint32_t)ta_unpack_scalar((ta_binary64){.bits = ta_regexp_fact(state, regexp, TA_REGEXP_FACT_SET)});
}

uint32_t ta_regexp_automaton(const ta_tinyscript_executor *state, uint32_t regexp)
{
    return (regexp & TA_REGEXP_RUNTIME) || !ta_descriptor_word(state, regexp, TA_DESCRIPTOR_CLASSES) ? 0 : regexp;
}

const char *const ta_regexp_flag_names[TA_REGEX_FLAG_GETTERS] = {"hasIndices", "global", "ignoreCase", "multiline",
                                                                       "dotAll", "unicode", "unicodeSets", "sticky"};
const uint8_t ta_regexp_flag_letters[TA_REGEX_FLAG_GETTERS] = {'d', 'g', 'i', 'm', 's', 'u', 'v', 'y'};

bool ta_regexp_object_flags(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *bits)
{
    uint8_t text[TA_REGEX_FLAG_GETTERS];
    size_t length = 0;
    for (uint32_t bit = 0; bit < TA_REGEX_FLAG_GETTERS; ++bit) {
        ta_accessor_call call = {0};
        if (!ta_push_slot(state, receiver) || !ta_ascii_value(state, ta_text(ta_regexp_flag_names[bit])) ||
            !ta_property_access_plan(state, (ta_property_access_request){TA_INTRINSIC_PROPERTY_READ, NULL}, &call)) return false;
        if (call.target.bits) {
            /* A getter or a Proxy trap: the getter runs in bytecode (rxFlags) as a call the caller plans.
             * The flags read so far were plain reads, so nothing is undone. */
            ta_drop(state, 1);
            *bits = ta_proxy_on_chain();
            return true;
        }
        if (!ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        if (ta_pop(state) != 0) text[length++] = ta_regexp_flag_letters[bit];
    }
    if (!ta_ascii_value(state, (ta_bytes){text, length})) return false;
    *bits = ta_pop_slot(state).bits;
    return true;
}

bool ta_regexp_prototype(ta_tinyscript_executor *state)
{
    if (ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE)) return ta_push(state, ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE));
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_record *proto = ta_new_record_at(state, ta_pop(state));
    static const uint32_t methods[] = {TA_NATIVE_PROTO_REGEXP_EXEC, TA_NATIVE_PROTO_REGEXP_TEST,
                                       TA_NATIVE_PROTO_REGEXP_TOSTRING, TA_NATIVE_PROTO_REGEXP_COMPILE};
    for (size_t index = 0; index < sizeof methods / sizeof methods[0]; ++index)
        if (!ta_hidden_field(state, proto, (ta_property_entry){.key = ta_native_key(methods[index]), .value = ta_pack_value(TA_NATIVE, methods[index])})) return false;
    if (!ta_hidden_field(state, proto, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP)})) return false;
    if (!ta_hidden_field(state, proto, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_SEARCH), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SEARCH)}) ||
        !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_MATCH), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_MATCH)}) ||
        !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_REPLACE), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_REPLACE)}) ||
        !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_SPLIT), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SPLIT)}) ||
        !ta_hidden_field(state, proto, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_MATCHALL), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_MATCHALL)})) return false;
    ta_key source = ta_fixed_key(TA_FIELD_REGEX_SOURCE), flags = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
    source.read_only = true;
    flags.read_only = true;
    if (!ta_hidden_field(state, proto, (ta_property_entry){.key = source, .value = (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_SOURCE_GETTER}}) ||
        !ta_hidden_field(state, proto, (ta_property_entry){.key = flags, .value = (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_FLAGS_GETTER}})) return false;
    for (uint32_t bit = 0; bit < TA_REGEX_FLAG_GETTERS; ++bit) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(ta_regexp_flag_names[bit])) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = true;
        if (!ta_hidden_field(state, proto, (ta_property_entry){.key = key, .value = (ta_binary64){.bits = ta_tag_prefix(0) | (TA_REGEX_FLAG_GETTER + bit)}})) return false;
    }
    /* Every RegExp it makes has it as prototype: a write to it moves the field epoch. */
    proto->is_prototype = true;
    ta_set_well_known(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE, proto->identity);
    return ta_push(state, proto->identity);
}

/* RegExpAlloc (22.2.3.2) with the regexp field RegExpInitialize then sets and its lastIndex of 0;
 * the object's handle, pushed. */
static bool ta_regexp_alloc(ta_tinyscript_executor *state, ta_binary64 prototype, uint32_t regexp)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, NULL, NULL)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    ta_record *obj = ta_new_record_at(state, handle);
    obj->prototype = prototype;
    ta_object *object = ta_object_at(state, handle, TA_OBJECT_RECORD);
    object->value.ordinary.regexp = regexp;
    if (regexp & TA_REGEXP_RUNTIME) object->value.ordinary.brand = TA_BRAND_REGEXP;
    ta_key last = ta_fixed_key(TA_FIELD_LAST_INDEX);
    last.permanent = true;
    return ta_hidden_field(state, obj, (ta_property_entry){.key = last, .value = ta_pack_value(TA_NUMBER, 0)}) && ta_push(state, handle);
}

bool ta_regexp_object(ta_tinyscript_executor *state)
{
    double word = ta_pop(state);
    uint32_t offset = word > 0 && word < 4294967296.0 ? (uint32_t)word : 0;
    ta_bytes image = ta_module_data(state);
    if (offset & TA_REGEXP_RUNTIME ? !ta_object_at(state, offset & ~TA_REGEXP_RUNTIME, TA_OBJECT_ARRAY) :
        !offset || offset > image.length || image.length - offset < TA_DESCRIPTOR_BYTES)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_regexp_prototype(state) && ta_regexp_alloc(state, ta_pack_value(TA_RECORD, ta_pop(state)), offset);
}

/* Get(object, name), pushed. */
static bool ta_regexp_get(ta_tinyscript_executor *state, ta_binary64 object, int32_t name)
{
    return ta_push_slot(state, object) && ta_push_slot(state, ta_pack_value(TA_STRING, name)) &&
           ta_property_access(state, TA_INTRINSIC_PROPERTY_READ);
}

/* ToString of the value on top, replaced by its string's reference; a Symbol is a TypeError. */
static bool ta_regexp_text(ta_tinyscript_executor *state)
{
    ta_binary64 value = ta_pop_slot(state);
    if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    return ta_value_string(state, value);
}

/* RegExp.prototype.toString (22.2.6.17): "/" + ToString(source) + "/" + ToString(flags). */
static bool ta_regexp_to_string(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (!ta_object_type(ta_tag_kind(receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.toString requires an object");
    uint32_t first = ta_stack_depth(state);
    double slash = (double)INT32_MIN + 1 + '/';
    return ta_push(state, slash) && ta_regexp_get(state, receiver, TA_FIELD_REGEX_SOURCE) && ta_regexp_text(state) &&
           ta_push(state, slash) && ta_regexp_get(state, receiver, TA_FIELD_REGEX_FLAGS) && ta_regexp_text(state) &&
           ta_join_text_parts(state, first);
}

/* Set(R, "lastIndex", value, true). */
static bool ta_regexp_set_last_index(ta_tinyscript_executor *state, ta_binary64 regexp, ta_binary64 value)
{
    if (!ta_push_slot(state, regexp) || !ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_LAST_INDEX)) ||
        !ta_push_slot(state, value) || !ta_property_access(state, TA_INTRINSIC_PROPERTY_WRITE)) return false;
    ta_drop(state, 1);
    return true;
}

static bool ta_regexp_set_index(ta_tinyscript_executor *state, ta_binary64 regexp, uint32_t index)
{
    if (ta_tag_kind(regexp.bits) == TA_RECORD) {
        double handle = ta_unpack_scalar(regexp);
        if (handle >= 0) {
            ta_record *record = ta_new_record_at(state, handle);
            if (record && record->field_count > 0 && record->field_count < TA_RECORD_TABLE &&
                ta_record_pairs(record)[0].key.type == TA_STRING && ta_record_pairs(record)[0].key.value == (double)TA_FIELD_LAST_INDEX &&
                !ta_record_pairs(record)[0].key.read_only && ta_tag_kind(ta_record_pairs(record)[0].value) != TA_ACCESSOR) {
                ta_record_pairs(record)[0].value = ta_pack_value(TA_NUMBER, index).bits;
                return true;
            }
        }
    }
    return ta_regexp_set_last_index(state, regexp, ta_pack_value(TA_NUMBER, index));
}

/* A fresh array of count undefined elements, pushed. */
static bool ta_regexp_array(ta_tinyscript_executor *state, uint32_t count)
{
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    uint64_t *values = count ? ta_allocate(ta_heap_arena(state), (size_t)count * sizeof *values, _Alignof(uint64_t)) : NULL;
    if (!array || (count && !values)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t index = 0; index < count; ++index) values[index] = ta_pack_value(TA_VOID, 0).bits;
    *array = (ta_array){.length = count, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count, .values = values}};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

/* A fresh RegExp match array pre-sized for captures plus named fields (index, input, groups,
 * optional indices), avoiding dense->hash materialization and rehashing. */
static bool ta_regexp_match_array(ta_tinyscript_executor *state, uint32_t count, uint32_t extra)
{
    ta_array *array = ta_allocate(ta_heap_arena(state), sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *array = (ta_array){.length = count};
    if (!ta_map_prepare_indexed(&array->elements, (ta_indexed_table_spec){count, extra}, ta_heap_arena(state)))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

/* The array `depth` entries below the top of the stack, which this operation made. */
static ta_array *ta_regexp_array_at(ta_tinyscript_executor *state, uint32_t depth)
{
    return ta_new_array_at(state, ta_unpack_scalar(*ta_peek(state, depth)));
}

/* Pop the value on top into the named property of the array below it. */
static bool ta_regexp_array_field(ta_tinyscript_executor *state, int32_t name)
{
    ta_binary64 value = ta_pop_slot(state);
    ta_map_pair pair = {.key = ta_fixed_key(name), .value = value.bits};
    return ta_array_put(state, ta_regexp_array_at(state, 0), &pair);
}

/* EscapeRegExpPattern (22.2.6.13.1): a slash outside a class escaped, a line terminator written as
 * its escape, and the empty pattern as (?:). */
static void ta_regexp_write_escaped(ta_writer *out, ta_bytes units)
{
    if (!units.length) ta_write_ascii_units(out, ta_text("(?:)"));
    bool escaped = false, in_class = false;
    for (size_t index = 0; index + 1 < units.length; index += 2) {
        uint32_t unit = ta_regexp_u16(units.data + index);
        const char *terminator = unit == '\n' ? "n" : unit == '\r' ? "r" : unit == 0x2028 ? "u2028" : unit == 0x2029 ? "u2029" : NULL;
        if (terminator) {
            if (!escaped) ta_write_ascii_units(out, ta_text("\\"));
            ta_write_ascii_units(out, ta_text(terminator));
            escaped = false;
            continue;
        }
        if (!escaped && !in_class && unit == '/') ta_write_ascii_units(out, ta_text("\\"));
        if (!escaped && (unit == '[' || unit == ']')) in_class = unit == '[';
        escaped = !escaped && unit == '\\';
        ta_write(out, (ta_bytes){units.data + index, 2});
    }
}

/* The pattern's text escaped, pushed. */
static bool ta_regexp_escaped(ta_tinyscript_executor *state, double pattern)
{
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        ta_string_view view;
        if (!ta_string_view_at(state, pattern, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_regexp_write_escaped(&builder.writer, view.units);
    } while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The program of a pattern compiled into a string at the heap's end, pushed: the program in the
 * first half of the room, the compiler's scratch in the second. A pattern its flags do not allow
 * is a SyntaxError. */
static bool ta_regexp_build(ta_tinyscript_executor *state, const ta_regexp_source *source)
{
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    for (;;) {
        size_t half = builder.room / 2 & ~(size_t)7;
        ta_buffer program = {builder.storage->data, half, 0};
        ta_buffer scratch = {builder.storage->data + half, builder.room - half, 0};
        ta_regexp_output output = {&program, &scratch, NULL};
        ta_regexp_status status = ta_regexp_compile(source, &output);
        if (status == TA_REGEXP_OK && program.length % 2) { /* A string holds whole units. */
            if (program.length < half) program.data[program.length++] = 0;
            else status = TA_REGEXP_SHORT;
        }
        if (status == TA_REGEXP_OK) {
            builder.storage->length = program.length;
            return ta_end_text(state, &builder) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        }
        if (status != TA_REGEXP_SHORT) {
            ta_heap_arena(state)->used = builder.before;
            return ta_language_error(state, TA_ERROR_SYNTAXERROR, output.error ? output.error : "Invalid regular expression");
        }
        builder.writer.failed = true;
        if (!ta_text_again(state, &builder)) return ta_end_text(state, &builder);
    }
}

/* The session's cache of entries (TA_WELL_KNOWN_REGEXP_CACHE), made when it has none. */
static bool ta_regexp_cache(ta_tinyscript_executor *state, uint32_t *cache)
{
    *cache = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_CACHE);
    if (*cache) return true;
    if (!ta_regexp_array(state, TA_REGEXP_CACHE_LENGTH)) return false;
    *cache = (uint32_t)ta_unpack_scalar(ta_pop_slot(state));
    ta_set_well_known(state, TA_WELL_KNOWN_REGEXP_CACHE, *cache);
    return true;
}

/* The legacy features' array, the session's own, or NULL when it has none: made by
 * ta_regexp_legacy_ready, so a match that writes it allocates nothing. */
static ta_array *ta_regexp_legacy_array(ta_tinyscript_executor *state)
{
    uint32_t cache = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_CACHE);
    const ta_array *slots = cache ? ta_array_at(state, cache) : NULL;
    if (!slots || slots->length <= TA_REGEXP_CACHE_SLOTS) return NULL; /* A cache from before it. */
    ta_binary64 legacy = {.bits = slots->elements.values[TA_REGEXP_CACHE_SLOTS]};
    if (ta_tag_kind(legacy.bits) != TA_ARRAY) return NULL;
    return ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(legacy)), ta_unpack_scalar(legacy));
}

/* The legacy features' array made, and the session's own, before an engine runs. */
static bool ta_regexp_legacy_ready(ta_tinyscript_executor *state)
{
    uint32_t cache;
    if (ta_regexp_legacy_array(state)) return true;
    if (!ta_regexp_cache(state, &cache)) return false;
    if (ta_array_at(state, cache)->length <= TA_REGEXP_CACHE_SLOTS) return true;
    if (!ta_regexp_array(state, TA_LEGACY_FIELDS)) return false;
    uint64_t *fields = ta_regexp_array_at(state, 0)->elements.values;
    for (uint32_t field = TA_LEGACY_GROUPS; field < TA_LEGACY_FIELDS; ++field)
        fields[field] = ta_pack_value(TA_NUMBER, TA_REGEXP_UNSET).bits;
    ta_array *slots = ta_writable_array(state, ta_array_at(state, cache), cache);
    if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    slots->elements.values[TA_REGEXP_CACHE_SLOTS] = ta_pop_slot(state).bits;
    return true;
}

static uint32_t ta_regexp_cache_slot(ta_bytes source, uint32_t set)
{
    uint32_t hash = UINT32_C(2166136261) ^ set;
    for (size_t index = 0; index < source.length; ++index) hash = (hash ^ source.data[index]) * UINT32_C(16777619);
    return hash % TA_REGEXP_CACHE_SLOTS;
}

/* A pattern's text and its flag set. */
typedef struct {
    double pattern;
    uint32_t set;
} ta_regexp_key;

/* The entry of key, whose escaped source is on top of the stack and is replaced: the cache's when
 * it holds one of that source and set, else a new one, compiled and put in the cache. The source
 * escapes injectively up to what compiles alike, so it keys the cache. */
static bool ta_regexp_entry_of(ta_tinyscript_executor *state, const ta_regexp_key *key, uint32_t *regexp)
{
    ta_binary64 source = *ta_peek(state, 0);
    ta_string_view text;
    if (!ta_string_view_at(state, ta_unpack_scalar(source), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t slot = ta_regexp_cache_slot(text.units, key->set), cache = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_CACHE);
    uint64_t found = cache ? ta_array_at(state, cache)->elements.values[slot] : ta_pack_value(TA_VOID, 0).bits;
    if (ta_tag_kind(found) == TA_ARRAY) {
        uint32_t entry = TA_REGEXP_RUNTIME | (uint32_t)ta_unpack_scalar((ta_binary64){.bits = found});
        ta_string_view cached;
        if (ta_regexp_set(state, entry) == key->set &&
            ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = ta_regexp_entry(state, entry)[TA_REGEXP_FACT_SOURCE]}), &cached) &&
            cached.units.length == text.units.length && ta_equal(cached.units, text.units)) {
            ta_drop(state, 1);
            *regexp = entry;
            return true;
        }
    }
    ta_string_view pattern;
    if (!ta_string_view_at(state, key->pattern, &pattern)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    char letters[TA_REGEXP_FLAG_COUNT];
    size_t count = ta_regexp_flags_text(key->set, letters);
    if (!ta_regexp_build(state, &(ta_regexp_source){pattern.units, key->set}) ||
        !ta_ascii_value(state, (ta_bytes){(const uint8_t *)letters, count}) || !ta_regexp_array(state, TA_REGEXP_ENTRY_FIELDS))
        return false;
    ta_binary64 entry = *ta_peek(state, 0);
    uint64_t *fields = ta_regexp_array_at(state, 0)->elements.values;
    fields[TA_REGEXP_FACT_SOURCE] = source.bits;
    fields[TA_REGEXP_FACT_FLAGS] = ta_peek(state, 1)->bits;
    fields[TA_REGEXP_FACT_SET] = ta_pack_value(TA_NUMBER, key->set).bits;
    fields[TA_REGEXP_ENTRY_PROGRAM] = ta_peek(state, 2)->bits;
    if (!ta_regexp_cache(state, &cache)) return false;
    ta_array *slots = ta_writable_array(state, ta_array_at(state, cache), cache);
    if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    slots->elements.values[slot] = entry.bits;
    ta_drop(state, 4);
    *regexp = TA_REGEXP_RUNTIME | (uint32_t)ta_unpack_scalar(entry);
    return true;
}

/* ToString(value), undefined as the empty string (RegExpInitialize's steps 1 and 2). */
static bool ta_regexp_initial_text(ta_tinyscript_executor *state, ta_binary64 value, double *text)
{
    if (ta_tag_kind(value.bits) == TA_VOID) {
        *text = INT32_MIN;
        return true;
    }
    if (!ta_push_slot(state, value) || !ta_regexp_text(state)) return false;
    *text = ta_pop(state);
    return true;
}

/* RegExpInitialize (22.2.3.3) short of its object: the pattern and flags on top of the stack, which
 * it drops, read into the entry of their program. */
static bool ta_regexp_initialize(ta_tinyscript_executor *state, uint32_t *regexp)
{
    ta_regexp_key key;
    double flags;
    ta_string_view letters;
    if (!ta_regexp_initial_text(state, *ta_peek(state, 1), &key.pattern) ||
        !ta_regexp_initial_text(state, *ta_peek(state, 0), &flags)) return false;
    if (!ta_string_view_at(state, flags, &letters)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_regexp_parse_flags(letters.units, &key.set))
        return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid regular expression flags");
    ta_drop(state, 2);
    return ta_regexp_escaped(state, key.pattern) && ta_regexp_entry_of(state, &key, regexp);
}

bool ta_regexp_uncompiled(ta_tinyscript_executor *state)
{
    ta_regexp_key key = {ta_pop(state), 0};
    uint32_t regexp;
    return ta_regexp_escaped(state, key.pattern) && ta_regexp_entry_of(state, &key, &regexp) && ta_push(state, regexp);
}

bool ta_regexp_create(ta_tinyscript_executor *state, ta_binary64 pattern, ta_binary64 flags)
{
    uint32_t regexp;
    if (!ta_push_slot(state, pattern) || !ta_push_slot(state, flags) || !ta_regexp_initialize(state, &regexp) ||
        !ta_regexp_prototype(state) || !ta_regexp_alloc(state, ta_pack_value(TA_RECORD, ta_pop(state)), regexp)) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* The entry of regexp's source under set: regexp itself when set is its own, as the RegExp that
 * Construct(%RegExp%, [regexp, flags]) makes would hold. */
static bool ta_regexp_reflagged(ta_tinyscript_executor *state, uint32_t set, uint32_t *regexp)
{
    if (set == ta_regexp_set(state, *regexp)) return true;
    ta_binary64 source = {.bits = ta_regexp_fact(state, *regexp, TA_REGEXP_FACT_SOURCE)};
    return ta_push_slot(state, source) && ta_regexp_entry_of(state, &(ta_regexp_key){ta_unpack_scalar(source), set}, regexp);
}

bool ta_regexp_construct(ta_tinyscript_executor *state, const ta_regexp_construction *call)
{
    ta_binary64 regexp_constructor = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP), new_target = call->new_target;
    bool pattern_regexp, no_flags = ta_tag_kind(call->flags.bits) == TA_VOID;
    if (!ta_is_regexp(state, call->pattern, &pattern_regexp)) return false;
    if (ta_tag_kind(new_target.bits) == TA_VOID) {
        new_target = regexp_constructor;
        if (pattern_regexp && no_flags) {
            if (!ta_regexp_get(state, call->pattern, TA_FIELD_CONSTRUCTOR)) return false;
            if (ta_pop_slot(state).bits == new_target.bits) return ta_push_slot(state, call->pattern);
        }
    }
    uint32_t original = ta_regexp_descriptor(state, call->pattern), regexp;
    /* P and F are read before RegExpAlloc's prototype getter, which may recompile the pattern: a retry
     * after it reads the program the first attempt read. */
    double kept = original;
    if (!ta_replay_snapshot(state, &kept)) return false;
    original = (uint32_t)kept;
    if (original) {
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_regexp_fact(state, original, TA_REGEXP_FACT_SOURCE)}) ||
            !ta_push_slot(state, no_flags ? (ta_binary64){.bits = ta_regexp_fact(state, original, TA_REGEXP_FACT_FLAGS)} : call->flags))
            return false;
    } else if (pattern_regexp) {
        if (!ta_regexp_get(state, call->pattern, TA_FIELD_REGEX_SOURCE) ||
            !(no_flags ? ta_regexp_get(state, call->pattern, TA_FIELD_REGEX_FLAGS) : ta_push_slot(state, call->flags))) return false;
    } else if (!ta_push_slot(state, call->pattern) || !ta_push_slot(state, call->flags)) return false;
    /* RegExpAlloc's GetPrototypeFromConstructor comes before RegExpInitialize's conversions. */
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (new_target.bits != regexp_constructor.bits && !ta_constructor_prototype(state, new_target, &prototype)) return false;
    uint8_t kind = ta_tag_kind(prototype.bits);
    if (kind == TA_NAMESPACE) return ta_unsupported(state, "a module namespace object as a prototype");
    if (!ta_object_type(kind)) {
        if (!ta_regexp_prototype(state)) return false;
        prototype = ta_pack_value(TA_RECORD, ta_pop(state));
    }
    return ta_regexp_initialize(state, &regexp) && ta_regexp_alloc(state, prototype, regexp) &&
           ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* RegExp.prototype.compile (B.2.4.1): RegExpInitialize of this RegExp, from another RegExp's source
 * and flags or from a pattern and flags. */
static bool ta_regexp_compile_method(ta_tinyscript_executor *state, const ta_method_call *call)
{
    uint32_t regexp, original = ta_regexp_descriptor(state, call->argument);
    if (!ta_regexp_descriptor(state, call->receiver))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.compile requires a RegExp");
    /* [[LegacyFeaturesEnabled]] is false for a RegExp a subclass made: taken as one whose prototype
     * is not %RegExp.prototype%. */
    const ta_record *self = ta_record_at(state, ta_unpack_scalar(call->receiver));
    if (!self || self->prototype.bits != ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE)).bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.compile requires a RegExp made by RegExp itself");
    if (original) {
        if (ta_tag_kind(call->second.bits) != TA_VOID)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.compile takes no flags with a RegExp");
        if (!ta_push_slot(state, (ta_binary64){.bits = ta_regexp_fact(state, original, TA_REGEXP_FACT_SOURCE)}) ||
            !ta_push_slot(state, (ta_binary64){.bits = ta_regexp_fact(state, original, TA_REGEXP_FACT_FLAGS)})) return false;
    } else if (!ta_push_slot(state, call->argument) || !ta_push_slot(state, call->second)) return false;
    if (!ta_regexp_initialize(state, &regexp)) return false;
    ta_object *object = ta_object_at(state, ta_unpack_scalar(call->receiver), TA_OBJECT_RECORD);
    object->value.ordinary.regexp = regexp;
    object->value.ordinary.brand = TA_BRAND_REGEXP;
    /* Reads of its source and flags getters are cached per object (ta_read_field): they change here. */
    ta_invalidate_record_fields(state, ta_record_at(state, ta_unpack_scalar(call->receiver)));
    return ta_regexp_set_index(state, call->receiver, 0) && ta_push_slot(state, call->receiver);
}

/* A match: the program, its slots, and the input string's reference. */
typedef struct {
    ta_regexp_program program;
    const uint32_t *slots;
    double input;
} ta_regexp_found;

bool ta_regexp_substring(ta_tinyscript_executor *state, const ta_regexp_range *range)
{
    double input = range->input;
    uint32_t start = range->start, end = range->end;
    ta_string_view view;
    if (!ta_string_view_at(state, input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (end <= start) return ta_push_slot(state, ta_pack_value(TA_STRING, INT32_MIN));
    if (!start && end == view.units.length / 2) return ta_push_slot(state, ta_pack_value(TA_STRING, input));
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
        .bytes = {view.units.data + 2 * (size_t)start, 2 * (size_t)(end - start)}};
    ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &value);
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The capture of a group, pushed: its substring of the input, or undefined. */
static bool ta_regexp_capture(ta_tinyscript_executor *state, const ta_regexp_found *found, uint32_t group)
{
    uint32_t start = found->slots[2 * group], end = found->slots[2 * group + 1];
    if (start == TA_REGEXP_UNSET || end == TA_REGEXP_UNSET) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    return ta_regexp_substring(state, &(ta_regexp_range){found->input, start, end});
}

/* The legacy features' accessors of the RegExp constructor: each name and its getter and setter
 * (0: none), the aliases after the names. */
static const struct { const char *name; uint16_t get, set; } ta_regexp_legacy_accessors[] = {
    {"input", TA_NATIVE_GET_REGEXP_INPUT, TA_NATIVE_SET_REGEXP_INPUT}, {"$_", TA_NATIVE_GET_REGEXP_INPUT, TA_NATIVE_SET_REGEXP_INPUT},
    {"lastMatch", TA_NATIVE_GET_REGEXP_LASTMATCH, 0}, {"$&", TA_NATIVE_GET_REGEXP_LASTMATCH, 0},
    {"lastParen", TA_NATIVE_GET_REGEXP_LASTPAREN, 0}, {"$+", TA_NATIVE_GET_REGEXP_LASTPAREN, 0},
    {"leftContext", TA_NATIVE_GET_REGEXP_LEFTCONTEXT, 0}, {"$`", TA_NATIVE_GET_REGEXP_LEFTCONTEXT, 0},
    {"rightContext", TA_NATIVE_GET_REGEXP_RIGHTCONTEXT, 0}, {"$'", TA_NATIVE_GET_REGEXP_RIGHTCONTEXT, 0},
    {"$1", TA_NATIVE_REGEXP_LEGACY_1, 0}, {"$2", TA_NATIVE_REGEXP_LEGACY_2, 0}, {"$3", TA_NATIVE_REGEXP_LEGACY_3, 0},
    {"$4", TA_NATIVE_REGEXP_LEGACY_4, 0}, {"$5", TA_NATIVE_REGEXP_LEGACY_5, 0}, {"$6", TA_NATIVE_REGEXP_LEGACY_6, 0},
    {"$7", TA_NATIVE_REGEXP_LEGACY_7, 0}, {"$8", TA_NATIVE_REGEXP_LEGACY_8, 0}, {"$9", TA_NATIVE_REGEXP_LEGACY_9, 0},
};

bool ta_regexp_legacy_install(ta_tinyscript_executor *state, ta_record *constructor)
{
    for (size_t index = 0; index < sizeof ta_regexp_legacy_accessors / sizeof ta_regexp_legacy_accessors[0]; ++index) {
        ta_key key;
        unsigned set = ta_regexp_legacy_accessors[index].set;
        ta_accessor_descriptor pair = {ta_pack_value(TA_NATIVE, ta_regexp_legacy_accessors[index].get),
            set ? ta_pack_value(TA_NATIVE, set) : ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text(ta_regexp_legacy_accessors[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key) ||
            !ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = pair})) return false;
        key.read_only = true; /* With a setter too: a write then finds it (ta_property_access_raw). */
        if (!ta_hidden_field(state, constructor, (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))})) return false;
    }
    return true;
}

/* GetLegacyRegExpStaticProperty and SetLegacyRegExpStaticProperty: the receiver must be %RegExp%;
 * before any match each is the empty string, as engines give it. */
bool ta_regexp_legacy(ta_tinyscript_executor *state, const ta_method_call *call)
{
    if (call->receiver.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP).bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "A RegExp legacy property requires RegExp as its receiver");
    ta_binary64 empty = ta_pack_value(TA_STRING, INT32_MIN);
    if (call->id == TA_NATIVE_SET_REGEXP_INPUT) {
        if (!ta_push_slot(state, call->argument) || !ta_regexp_text(state)) return false;
        ta_binary64 text = ta_pack_value(TA_STRING, ta_pop(state));
        if (!ta_push_slot(state, text) || !ta_regexp_legacy_ready(state)) return false; /* The text stays rooted while it allocates. */
        ta_drop(state, 1);
        ta_array *legacy = ta_regexp_legacy_array(state);
        if (legacy) legacy->elements.values[TA_LEGACY_INPUT] = text.bits;
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    const ta_array *legacy = ta_regexp_legacy_array(state);
    if (!legacy) return ta_push_slot(state, empty);
    const uint64_t *fields = legacy->elements.values;
    if (call->id == TA_NATIVE_GET_REGEXP_INPUT)
        return ta_push_slot(state, ta_tag_kind(fields[TA_LEGACY_INPUT]) == TA_STRING ? (ta_binary64){.bits = fields[TA_LEGACY_INPUT]} : empty);
    ta_binary64 subject = {.bits = fields[TA_LEGACY_SUBJECT]};
    ta_string_view view;
    if (ta_tag_kind(subject.bits) != TA_STRING) return ta_push_slot(state, empty);
    if (!ta_string_view_at(state, ta_unpack_scalar(subject), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    unsigned field = call->id == TA_NATIVE_GET_REGEXP_LASTPAREN ? (unsigned)TA_LEGACY_LAST_PAREN :
        call->id >= TA_NATIVE_REGEXP_LEGACY_1 && call->id <= TA_NATIVE_REGEXP_LEGACY_9 ?
            TA_LEGACY_GROUPS + 2 * (1 + call->id - TA_NATIVE_REGEXP_LEGACY_1) : (unsigned)TA_LEGACY_GROUPS;
    uint32_t start = (uint32_t)(ta_binary64){.bits = fields[field]}.number, end = (uint32_t)(ta_binary64){.bits = fields[field + 1]}.number;
    if (call->id == TA_NATIVE_GET_REGEXP_LEFTCONTEXT) {
        end = start;
        start = 0;
    } else if (call->id == TA_NATIVE_GET_REGEXP_RIGHTCONTEXT) {
        start = end;
        end = (uint32_t)(view.units.length / 2);
    }
    if (start == TA_REGEXP_UNSET || end == TA_REGEXP_UNSET) return ta_push_slot(state, empty);
    return ta_regexp_substring(state, &(ta_regexp_range){ta_unpack_scalar(subject), start, end});
}

/* The index pair [start, end] of a group, pushed, or undefined. */
static bool ta_regexp_pair(ta_tinyscript_executor *state, const ta_regexp_found *found, uint32_t group)
{
    uint32_t start = found->slots[2 * group], end = found->slots[2 * group + 1];
    if (start == TA_REGEXP_UNSET || end == TA_REGEXP_UNSET) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (!ta_regexp_array(state, 2)) return false;
    ta_array *pair = ta_regexp_array_at(state, 0);
    pair->elements.values[0] = ta_pack_value(TA_NUMBER, start).bits;
    pair->elements.values[1] = ta_pack_value(TA_NUMBER, end).bits;
    return true;
}

typedef bool (*ta_regexp_value)(ta_tinyscript_executor *state, const ta_regexp_found *found, uint32_t group);

/* Fill the array on top, still dense, with each group's value. */
static bool ta_regexp_elements(ta_tinyscript_executor *state, const ta_regexp_found *found, ta_regexp_value make)
{
    for (uint32_t group = 0; group < found->program.captures; ++group) {
        if (!make(state, found, group)) return false;
        uint64_t value = ta_pop_slot(state).bits;
        ta_regexp_array_at(state, 0)->elements.values[group] = value;
    }
    return true;
}

/* A match's groups, pushed: undefined when the pattern names none, else an object of null prototype
 * with each name's value, where a duplicate name takes the group that participated (22.2.7.2 steps
 * 30 to 33, 22.2.7.8). ta_regexp_groups gives them to the array on top. */
static bool ta_regexp_group_object(ta_tinyscript_executor *state, const ta_regexp_found *found, ta_regexp_value make)
{
    if (!found->program.names) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (!ta_new_record(state, NULL, NULL)) return false;
    double groups = ta_pop(state);
    if (!ta_push_slot(state, ta_pack_value(TA_RECORD, groups))) return false;
    for (uint32_t index = 0; index < found->program.names; ++index) {
        ta_bytes name;
        uint32_t group = ta_regexp_name_at(&found->program, index, &name);
        bool taken = false;
        for (uint32_t earlier = 0; earlier < index && !taken; ++earlier) {
            ta_bytes other;
            uint32_t before = ta_regexp_name_at(&found->program, earlier, &other);
            taken = ta_equal(name, other) && found->slots[2 * before] != TA_REGEXP_UNSET;
        }
        if (taken) continue;
        ta_tinyscript_value text = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = name};
        ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &text);
        if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
        if (!ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state))) || !make(state, found, group)) return false;
        ta_map_pair pair = {.value = ta_pop_slot(state).bits};
        if (!ta_property_key(state, *ta_peek(state, 0), &pair.key) ||
            !ta_put_data_field(state, ta_new_record_at(state, groups), &pair)) return false;
        ta_drop(state, 1);
    }
    return true;
}

static bool ta_regexp_groups(ta_tinyscript_executor *state, const ta_regexp_found *found, ta_regexp_value make)
{
    return ta_regexp_group_object(state, found, make) && ta_regexp_array_field(state, TA_FIELD_GROUPS);
}

/* A RegExp's program, its flags and the engine's workspace: two slots a capture, then the registers,
 * then the backtrack stack. */
typedef struct {
    ta_regexp_program program;
    uint32_t flags;
    uint32_t *slots;
    uint32_t words;
} ta_regexp_engine;

static bool ta_regexp_load(ta_tinyscript_executor *state, uint32_t regexp, ta_regexp_engine *engine)
{
    ta_bytes bytes;
    bool found;
    if (!ta_regexp_legacy_ready(state)) return false; /* Before the program's bytes are read: it allocates. */
    engine->flags = ta_regexp_set(state, regexp);
    if (regexp & TA_REGEXP_RUNTIME) {
        ta_string_view program;
        found = ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = ta_regexp_entry(state, regexp)[TA_REGEXP_ENTRY_PROGRAM]}), &program);
        bytes = program.units;
    } else found = ta_module_regexp(state, ta_descriptor_word(state, regexp, TA_DESCRIPTOR_PROGRAM), &bytes);
    if (!found || !ta_regexp_program_read(bytes, &engine->program)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    engine->slots = ta_regexp_workspace(state, &engine->words);
    if (2 * engine->program.captures + engine->program.registers > engine->words / 2)
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return true;
}

/* One run of the engine from start, at start only when sticky; nothing it does is observable. A match
 * that begins at before or past it, when before is not zero, is none. */
typedef struct {
    const ta_regexp_engine *engine;
    double input;
    uint32_t start;
    bool sticky;
    uint32_t before;
} ta_regexp_attempt;

/* A successful match of the attempt's engine, kept for the legacy features (UpdateLegacyRegExpStaticProperties). */
static void ta_regexp_legacy_note(ta_tinyscript_executor *state, const ta_regexp_attempt *attempt)
{
    ta_array *legacy = ta_regexp_legacy_array(state);
    if (!legacy) return;
    uint64_t *fields = legacy->elements.values;
    const uint32_t *slots = attempt->engine->slots;
    uint32_t captures = attempt->engine->program.captures;
    fields[TA_LEGACY_INPUT] = fields[TA_LEGACY_SUBJECT] = ta_pack_value(TA_STRING, attempt->input).bits;
    for (uint32_t slot = 0; slot < 2 * TA_LEGACY_GROUP_COUNT; ++slot)
        fields[TA_LEGACY_GROUPS + slot] = ta_pack_value(TA_NUMBER, slot / 2 < captures ? slots[slot] : TA_REGEXP_UNSET).bits;
    for (uint32_t end = 0; end < 2; ++end)
        fields[TA_LEGACY_LAST_PAREN + end] = ta_pack_value(TA_NUMBER, captures > 1 ? slots[2 * (captures - 1) + end] : TA_REGEXP_UNSET).bits;
}

/* The end of the engine's workspace: the log's entries go below it, the last one lowest. */
static uint32_t *ta_journal_top(ta_tinyscript_executor *state, uint32_t *words)
{
    uint32_t *workspace = ta_regexp_workspace(state, words);
    return workspace + *words;
}

void ta_native_journal_begin(ta_tinyscript_executor *state)
{
    ta_native_journal *journal = ta_native_journal_of(state);
    journal->pausable = true;
    if (journal->replaying) return;
    journal->overflowed = false;
    journal->count = journal->next = journal->words = 0;
    journal->resumed = UINT32_MAX;
    journal->aside = ta_pack_value(TA_VOID, 0).bits;
}

void ta_native_journal_end(ta_tinyscript_executor *state)
{
    ta_native_journal *journal = ta_native_journal_of(state);
    journal->pausable = journal->replaying = false;
}

/* words as a string's units, pushed: a log or a paused run kept in the session's heap. */
static bool ta_regexp_words(ta_tinyscript_executor *state, const uint32_t *words, size_t count)
{
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do ta_write(&builder.writer, (ta_bytes){(const uint8_t *)words, count * sizeof *words});
    while (ta_text_again(state, &builder));
    return ta_end_text(state, &builder) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The resume object of an engine run whose fuel ran out, as hot.pending: the kernel stops (false,
 * the session still running) and ta_call_native records its call (ta_pending_record). */
static bool ta_regexp_pause(ta_tinyscript_executor *state, const ta_regexp_state *paused, uint32_t slot_count)
{
    ta_native_journal *journal = ta_native_journal_of(state);
    uint32_t header[TA_PAUSED_HEADER] = {paused->pc, paused->position, paused->start, paused->phase, slot_count, paused->stack_count};
    uint32_t words;
    const uint32_t *log = ta_journal_top(state, &words) - journal->words;
    ta_text_builder builder;
    if (!ta_regexp_words(state, log, journal->words) || !ta_begin_text(state, &builder)) return false;
    do {
        ta_write(&builder.writer, (ta_bytes){(const uint8_t *)header, sizeof header});
        ta_write(&builder.writer, (ta_bytes){(const uint8_t *)paused->slots, slot_count * sizeof *paused->slots});
        ta_write(&builder.writer, (ta_bytes){(const uint8_t *)paused->stack, paused->stack_count * sizeof *paused->stack});
    } while (ta_text_again(state, &builder));
    if (!ta_end_text(state, &builder) || !ta_regexp_array(state, TA_PENDING_FIELDS)) return false;
    uint64_t *fields = ta_regexp_array_at(state, 0)->elements.values;
    fields[TA_PENDING_KIND] = ta_pack_value(TA_NUMBER, TA_PENDING_REGEXP).bits;
    fields[TA_PENDING_ASIDE] = journal->aside;
    fields[TA_PENDING_LOG] = ta_peek(state, 2)->bits;
    fields[TA_PENDING_COUNT] = ta_pack_value(TA_NUMBER, journal->count).bits;
    fields[TA_PENDING_PAUSED] = ta_pack_value(TA_STRING, ta_peek(state, 1)->number).bits;
    ta_hot(state)->pending = (uint32_t)ta_unpack_scalar(ta_pop_slot(state));
    ta_drop(state, 2);
    return false;
}

bool ta_pending_record(ta_tinyscript_executor *state, const ta_pending_call *call)
{
    uint64_t *fields = ta_new_array_at(state, ta_hot(state)->pending)->elements.values;
    fields[TA_PENDING_NATIVE] = ta_pack_value(TA_NUMBER, call->call.id).bits;
    fields[TA_PENDING_RECEIVER] = call->call.receiver.bits;
    fields[TA_PENDING_ARGUMENT] = call->call.argument.bits;
    fields[TA_PENDING_SECOND] = call->call.second.bits;
    fields[TA_PENDING_TRUTH] = ta_pack_value(TA_BOOLEAN, call->truth_result).bits;
    ta_hot(state)->pending_error = TA_ERROR_PAUSED; /* The run ends; the next one finishes the call. */
    return false;
}

bool ta_pending_replay(ta_tinyscript_executor *state, ta_pending_call *call)
{
    const uint64_t *fields = ta_array_at(state, ta_hot(state)->pending)->elements.values;
    ta_native_journal *journal = ta_native_journal_of(state);
    ta_string_view log;
    uint32_t words;
    uint32_t *top = ta_journal_top(state, &words);
    if (fields[TA_PENDING_KIND] != ta_pack_value(TA_NUMBER, TA_PENDING_REGEXP).bits ||
        !ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = fields[TA_PENDING_LOG]}), &log) ||
        log.units.length % sizeof *top || log.units.length / sizeof *top > words / 2)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *call = (ta_pending_call){{(uint32_t)ta_unpack_scalar((ta_binary64){.bits = fields[TA_PENDING_NATIVE]}),
        {.bits = fields[TA_PENDING_RECEIVER]}, {.bits = fields[TA_PENDING_ARGUMENT]}, {.bits = fields[TA_PENDING_SECOND]}},
        fields[TA_PENDING_TRUTH] == ta_pack_value(TA_BOOLEAN, 1).bits};
    journal->words = (uint32_t)(log.units.length / sizeof *top);
    ta_copy(top - journal->words, log.units.data, log.units.length);
    journal->count = journal->resumed = (uint32_t)ta_unpack_scalar((ta_binary64){.bits = fields[TA_PENDING_COUNT]});
    journal->next = 0;
    journal->overflowed = false;
    journal->aside = fields[TA_PENDING_ASIDE];
    journal->replaying = true;
    return true;
}

/* The paused run's registers, slots and stack back in the engine's workspace. */
static bool ta_regexp_resume(ta_tinyscript_executor *state, ta_regexp_state *resumed, uint32_t slot_count)
{
    const uint64_t *fields = ta_array_at(state, ta_hot(state)->pending)->elements.values;
    ta_string_view paused;
    uint32_t header[TA_PAUSED_HEADER];
    if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = fields[TA_PENDING_PAUSED]}), &paused) ||
        paused.units.length < sizeof header) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_copy(header, paused.units.data, sizeof header);
    size_t bytes = ((size_t)header[TA_PAUSED_SLOTS] + header[TA_PAUSED_STACK]) * sizeof *resumed->slots;
    if (header[TA_PAUSED_SLOTS] != slot_count || header[TA_PAUSED_STACK] > resumed->stack_capacity ||
        paused.units.length != sizeof header + bytes) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_copy(resumed->slots, paused.units.data + sizeof header, slot_count * sizeof *resumed->slots);
    ta_copy(resumed->stack, paused.units.data + sizeof header + slot_count * sizeof *resumed->slots,
            header[TA_PAUSED_STACK] * sizeof *resumed->stack);
    resumed->stack_count = header[TA_PAUSED_STACK];
    resumed->pc = header[TA_PAUSED_PC];
    resumed->position = header[TA_PAUSED_POSITION];
    resumed->start = header[TA_PAUSED_START];
    resumed->phase = header[TA_PAUSED_PHASE];
    return true;
}

/* The run's full backtrack stack moved to one twice its size (ta_regexp_grow_stack); false with a
 * LIMIT raised when memory refuses it. */
static bool ta_regexp_grow(ta_tinyscript_executor *state, ta_regexp_state *run)
{
    uint32_t words = run->stack_capacity;
    uint32_t *grown = ta_regexp_grow_stack(state, (ta_bytes){(const uint8_t *)run->stack, run->stack_count * sizeof *run->stack}, &words);
    if (!grown) return false;
    run->stack = grown;
    run->stack_capacity = words;
    return true;
}

/* One engine run in a kernel that may pause: taken from the log on a replay, else run on the run's
 * fuel and logged; its fuel out, it pauses. Elsewhere it runs on ta_regexp_steps. A logged run is
 * its outcome and its captures' slots, below the last logged run at the top of the workspace; a
 * kernel's runs share one program. The run's backtrack stack stops below the log; one that reaches
 * it takes the log's words and the call no longer pauses. */
typedef struct { const ta_regexp_match *match; ta_regexp_state *run; } ta_regexp_execution;

static bool ta_regexp_journaled(ta_tinyscript_executor *state, ta_regexp_execution execution, bool *matched)
{
    const ta_regexp_match *match = execution.match;
    ta_regexp_state *run = execution.run;
    ta_native_journal *journal = ta_native_journal_of(state);
    uint32_t captured = 2 * match->program->captures, width = 1 + captured;
    uint32_t slot_count = captured + match->program->registers, words;
    uint32_t *top = ta_journal_top(state, &words);
    if (journal->next < journal->count) {
        if ((size_t)(journal->next + 1) * width > journal->words) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        const uint32_t *entry = top - (size_t)++journal->next * width;
        *matched = entry[0] != 0;
        ta_copy(run->slots, entry + 1, captured * sizeof *run->slots);
        return true;
    }
    if (journal->overflowed) journal->words = 0;
    run->stack_capacity -= journal->words;
    if (journal->next == journal->resumed && !ta_regexp_resume(state, run, slot_count)) return false;
    uint64_t fuel = journal->overflowed ? ta_regexp_steps : journal->fuel;
    ta_regexp_status status = ta_regexp_run(match, run, &fuel);
    if (status == TA_REGEXP_SHORT && journal->words) {
        run->stack_capacity += journal->words; /* The stack takes the log's words: no pause from here. */
        if (!journal->overflowed) fuel += ta_regexp_steps - journal->fuel;
        journal->overflowed = true;
        journal->words = 0;
        status = ta_regexp_run(match, run, &fuel);
    }
    if (status == TA_REGEXP_SHORT) {
        /* A stack past the workspace's: no pause from here, as when it takes the log's words. */
        if (!journal->overflowed) fuel += ta_regexp_steps - journal->fuel;
        journal->overflowed = true;
        journal->words = 0;
        while (status == TA_REGEXP_SHORT) {
            if (!ta_regexp_grow(state, run)) return false;
            status = ta_regexp_run(match, run, &fuel);
        }
    }
    if (!journal->overflowed) journal->fuel = fuel;
    if (status == TA_REGEXP_PAUSED && !journal->overflowed) return ta_regexp_pause(state, run, slot_count);
    if (status != TA_REGEXP_MATCHED && status != TA_REGEXP_FAILED) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *matched = status == TA_REGEXP_MATCHED;
    if ((size_t)slot_count + journal->words + width > words / 2) journal->overflowed = true;
    if (!journal->overflowed) {
        uint32_t *entry = top - (size_t)(journal->next + 1) * width;
        entry[0] = *matched;
        ta_copy(entry + 1, run->slots, captured * sizeof *run->slots);
        journal->count = ++journal->next;
        journal->words = journal->count * width;
    }
    return true;
}

static bool ta_regexp_try(ta_tinyscript_executor *state, const ta_regexp_attempt *attempt, bool *matched)
{
    const ta_regexp_engine *engine = attempt->engine;
    ta_string_view view;
    if (!ta_string_view_at(state, attempt->input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *matched = false;
    if (attempt->start > view.units.length / 2) return true;
    uint32_t slot_count = 2 * engine->program.captures + engine->program.registers;
    ta_regexp_state match_state = {engine->slots, engine->slots + slot_count, engine->words - slot_count, 0, 0, 0, 0, 0};
    ta_regexp_match match = {&engine->program, view.units, attempt->start, attempt->sticky};
    if (ta_native_journal_of(state)->pausable) {
        if (!ta_regexp_journaled(state, (ta_regexp_execution){&match, &match_state}, matched)) return false;
    } else {
        uint64_t fuel = ta_regexp_steps;
        ta_regexp_status status = ta_regexp_run(&match, &match_state, &fuel);
        while (status == TA_REGEXP_SHORT) {
            if (!ta_regexp_grow(state, &match_state)) return false;
            status = ta_regexp_run(&match, &match_state, &fuel);
        }
        if (status != TA_REGEXP_MATCHED && status != TA_REGEXP_FAILED) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *matched = status == TA_REGEXP_MATCHED;
    }
    if (*matched && attempt->before && engine->slots[0] >= attempt->before) *matched = false;
    if (*matched) ta_regexp_legacy_note(state, attempt);
    return true;
}

uint32_t ta_regexp_advance(ta_bytes units, uint32_t index, bool unicode)
{
    if (!unicode || (size_t)index + 1 >= units.length / 2) return index + 1;
    uint32_t lead = ta_regexp_u16(units.data + 2 * (size_t)index), trail = ta_regexp_u16(units.data + 2 * (size_t)index + 2);
    return index + (lead >= 0xD800 && lead <= 0xDBFF && trail >= 0xDC00 && trail <= 0xDFFF ? 2 : 1);
}

/* A RegExp and its input string; the engine is loaded by the step. */
typedef struct {
    ta_binary64 regexp;
    double input;
    ta_regexp_engine engine;
} ta_regexp_subject;

/* RegExpBuiltinExec (22.2.7.2) short of its result: lastIndex read with ToLength, the program run,
 * lastIndex written under g or y. *matched says whether the engine's slots hold a match. */
static bool ta_regexp_step(ta_tinyscript_executor *state, ta_regexp_subject *subject, bool *matched)
{
    double number = 0;
    bool fast_index = false;
    if (ta_tag_kind(subject->regexp.bits) == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(subject->regexp));
        if (record && record->field_count > 0 && record->field_count < TA_RECORD_TABLE &&
            ta_record_pairs(record)[0].key.type == TA_STRING && ta_record_pairs(record)[0].key.value == (double)TA_FIELD_LAST_INDEX &&
            ta_tag_kind(ta_record_pairs(record)[0].value) == TA_NUMBER) {
            number = (ta_binary64){.bits = ta_record_pairs(record)[0].value}.number;
            fast_index = true;
        }
    }
    if (!fast_index) {
        if (!ta_regexp_get(state, subject->regexp, TA_FIELD_LAST_INDEX) ||
            !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        number = ta_pop(state);
    }
    /* ToLength, then a start past any string's length stays past it. */
    double last_index = !(number > 0) ? 0 : number > 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)number;
    if (!ta_regexp_load(state, ta_regexp_descriptor(state, subject->regexp), &subject->engine)) return false;
    bool global = (subject->engine.flags & TA_REGEXP_GLOBAL) != 0, sticky = (subject->engine.flags & TA_REGEXP_STICKY) != 0;
    uint32_t start = !global && !sticky ? 0 : last_index > (double)UINT32_MAX ? UINT32_MAX : (uint32_t)last_index;
    if (!ta_regexp_try(state, &(ta_regexp_attempt){&subject->engine, subject->input, start, sticky, 0}, matched)) return false;
    if (!global && !sticky) return true;
    return ta_regexp_set_index(state, subject->regexp, *matched ? subject->engine.slots[1] : 0);
}

/* RegExpBuiltinExec (22.2.7.2): the match array, or null, replaces the input string on top of the
 * stack. */
static bool ta_regexp_builtin_exec(ta_tinyscript_executor *state, ta_binary64 regexp)
{
    ta_regexp_subject subject = {.regexp = regexp, .input = ta_unpack_scalar(*ta_peek(state, 0))};
    bool matched;
    if (!ta_regexp_step(state, &subject, &matched)) return false;
    if (!matched) {
        ta_drop(state, 1);
        return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    }
    ta_regexp_found found = {subject.engine.program, subject.engine.slots, subject.input};
    bool has_indices = (subject.engine.flags & TA_REGEXP_HAS_INDICES) != 0;
    /* The stack holds the input; the result array goes above it. */
    if (!ta_regexp_match_array(state, found.program.captures, has_indices ? 4u : 3u) ||
        !ta_regexp_elements(state, &found, ta_regexp_capture)) return false;
    if (!ta_push_slot(state, ta_pack_value(TA_NUMBER, found.slots[0])) || !ta_regexp_array_field(state, TA_FIELD_INDEX) ||
        !ta_push_slot(state, ta_pack_value(TA_STRING, found.input)) || !ta_regexp_array_field(state, TA_FIELD_INPUT) ||
        !ta_regexp_groups(state, &found, ta_regexp_capture)) return false;
    if (has_indices) {
        if (!ta_regexp_match_array(state, found.program.captures, 1u) || !ta_regexp_elements(state, &found, ta_regexp_pair) ||
            !ta_regexp_groups(state, &found, ta_regexp_pair) ||
            !ta_regexp_array_field(state, TA_FIELD_INDICES)) return false;
    }
    ta_binary64 result = ta_pop_slot(state);
    ta_drop(state, 1);
    return ta_push_slot(state, result);
}

bool ta_bc_regexp_exec(ta_tinyscript_executor *state, ta_bc_binary_op *op, ta_regexp_exec_use use)
{
    ta_native_journal *journal = ta_native_journal_of(state);
    const ta_hot_state *hot = ta_hot_view(state);
    if (__builtin_expect(journal->replaying || hot->importing_data || hot->object_count >= TA_IMAGE_BASE - 12u, 0))
        return false;
    uint32_t descriptor = ta_regexp_descriptor(state, op->left);
    if (!descriptor || !ta_regexp_legacy_ready(state)) return false; /* It allocates: before the pointers below. */
    double handle = ta_unpack_scalar(op->left);
    if (handle <= 0 || handle > (double)TA_IMAGE_BASE) return false;
    ta_record *record = ta_new_record_at(state, handle);
    if (!record || record->field_count == 0 || record->field_count >= TA_RECORD_TABLE ||
        ta_record_pairs(record)[0].key.type != TA_STRING || ta_record_pairs(record)[0].key.value != (double)TA_FIELD_LAST_INDEX ||
        ta_record_pairs(record)[0].key.read_only || ta_tag_kind(ta_record_pairs(record)[0].value) != TA_NUMBER)
        return false;
    ta_string_view view;
    double input_ref = ta_unpack_scalar(op->right);
    if (!ta_string_view_at(state, input_ref, &view) || view.units.length > 512u) return false;
    ta_regexp_engine engine;
    if (!ta_regexp_load(state, descriptor, &engine)) return false;
    if ((engine.flags & TA_REGEXP_HAS_INDICES) != 0 || engine.program.names != 0 || engine.program.captures > 8u)
        return false;
    ta_arena *arena = ta_heap_arena(state);
    if (arena->capacity - arena->used < 6144u) return false;
    double number = (ta_binary64){.bits = ta_record_pairs(record)[0].value}.number;
    double last_index = !(number > 0) ? 0 : number > 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)number;
    bool global = (engine.flags & TA_REGEXP_GLOBAL) != 0, sticky = (engine.flags & TA_REGEXP_STICKY) != 0;
    uint32_t start = !global && !sticky ? 0 : last_index > (double)UINT32_MAX ? UINT32_MAX : (uint32_t)last_index;
    bool matched = false;
    if (start <= view.units.length / 2u) {
        uint32_t slot_count = 2u * engine.program.captures + engine.program.registers;
        ta_regexp_state match_state = {engine.slots, engine.slots + slot_count, engine.words - slot_count, 0, 0, 0, 0, 0};
        ta_regexp_match match = {&engine.program, view.units, start, sticky};
        uint64_t fuel = journal->fuel;
        ta_regexp_status status = ta_regexp_run(&match, &match_state, &fuel);
        if (status != TA_REGEXP_MATCHED && status != TA_REGEXP_FAILED) return false;
        journal->fuel = fuel;
        matched = status == TA_REGEXP_MATCHED;
        if (matched) ta_regexp_legacy_note(state, &(ta_regexp_attempt){&engine, input_ref, start, sticky, 0});
    }
    if (global || sticky)
        ta_record_pairs(record)[0].value = ta_pack_value(TA_NUMBER, matched ? engine.slots[1] : 0).bits;
    if (!matched || use == TA_REGEXP_EXEC_FOR_TEST) {
        op->result = matched ? op->left : ta_pack_value(TA_NULL, 0);
        return true;
    }
    uint32_t captures = engine.program.captures;
    ta_array *array = ta_allocate(arena, sizeof *array, _Alignof(ta_array));
    if (!array) return false;
    *array = (ta_array){.length = captures};
    if (!ta_map_prepare_indexed(&array->elements, (ta_indexed_table_spec){captures, 3u}, arena)) return false;
    for (uint32_t group = 0; group < captures; ++group) {
        uint32_t from = engine.slots[2u * group], to = engine.slots[2u * group + 1u];
        if (from == TA_REGEXP_UNSET || to == TA_REGEXP_UNSET) {
            array->elements.values[group] = ta_tag_prefix(TA_VOID);
        } else if (to <= from) {
            array->elements.values[group] = ta_pack_value(TA_STRING, INT32_MIN).bits;
        } else if (from == 0 && to == view.units.length / 2u) {
            array->elements.values[group] = op->right.bits;
        } else {
            size_t bytes = 2u * (size_t)(to - from);
            ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
            uint8_t *data = ta_allocate(arena, bytes, 1);
            if (!storage || !data) return false;
            ta_copy(data, view.units.data + 2u * (size_t)from, bytes);
            *storage = (ta_buffer){data, bytes, bytes};
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)bytes, 0}}))
                return false;
            array->elements.values[group] = ta_pack_value(TA_STRING, ta_pop(state)).bits;
        }
    }
    ta_map_pair index_pair = {.key = ta_fixed_key(TA_FIELD_INDEX), .value = ta_pack_value(TA_NUMBER, engine.slots[0]).bits};
    ta_map_pair input_pair = {.key = ta_fixed_key(TA_FIELD_INPUT), .value = op->right.bits};
    ta_map_pair groups_pair = {.key = ta_fixed_key(TA_FIELD_GROUPS), .value = ta_tag_prefix(TA_VOID)};
    if (!ta_map_put(&array->elements, &index_pair, arena) ||
        !ta_map_put(&array->elements, &input_pair, arena) ||
        !ta_map_put(&array->elements, &groups_pair, arena)) return false;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    op->result = ta_pack_value(TA_ARRAY, ta_pop(state));
    return true;
}

/* ToString of argument, pushed as a string value. */
static bool ta_regexp_input(ta_tinyscript_executor *state, ta_binary64 argument)
{
    if (ta_tag_kind(argument.bits) == TA_STRING) return ta_push_slot(state, argument);
    return ta_push_slot(state, argument) && ta_regexp_text(state) &&
           ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* Whether regexp's exec is the program's: a callable other than the built-in, or an accessor. */
static bool ta_regexp_exec_guest(ta_tinyscript_executor *state, ta_binary64 regexp)
{
    ta_key key = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC);
    uint64_t method;
    return ta_chain_lookup(state, (ta_key_query){regexp, &key}, &method) &&
        method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits &&
        (ta_callable((ta_binary64){.bits = method}) || ta_tag_kind(method) == TA_ACCESSOR);
}

/* RegExpExec (22.2.7.1) up to its choice of exec: true when R's exec is the built-in one, or not
 * callable, and R is a RegExp. A guest exec is a call native code cannot make: UNSUPPORTED. */
static bool ta_regexp_builtin(ta_tinyscript_executor *state, ta_binary64 regexp)
{
    if (ta_regexp_exec_guest(state, regexp)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (!ta_regexp_descriptor(state, regexp))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp exec requires a RegExp");
    return true;
}

static bool ta_regexp_receiver(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    return ta_object_type(ta_tag_kind(receiver.bits)) ||
           ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp method requires an object");
}

/* RegExp.prototype.exec (22.2.6.2). */
static bool ta_regexp_exec(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 argument)
{
    if (!ta_regexp_descriptor(state, receiver))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp.prototype.exec requires a RegExp");
    return ta_regexp_input(state, argument) && ta_regexp_builtin_exec(state, receiver);
}

/* RegExp.prototype.test (22.2.6.16). */
static bool ta_regexp_test(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 argument)
{
    if (!ta_regexp_receiver(state, receiver) || !ta_regexp_input(state, argument) || !ta_regexp_builtin(state, receiver)) return false;
    ta_regexp_subject subject = {.regexp = receiver, .input = ta_unpack_scalar(*ta_peek(state, 0))};
    bool matched;
    if (!ta_regexp_step(state, &subject, &matched)) return false;
    ta_drop(state, 1);
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, matched));
}

/* SameValue(left, right), as a C answer. */
static bool ta_regexp_same(ta_tinyscript_executor *state, ta_operands operands, bool *same)
{
    if (!ta_same_value(state, operands.left, operands.right)) return false;
    *same = ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
    return true;
}

/* RegExp.prototype[@@search] (22.2.6.12): lastIndex is 0 for the exec and restored after it. */
static bool ta_regexp_search(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 argument)
{
    if (!ta_regexp_receiver(state, receiver) || !ta_regexp_input(state, argument) ||
        !ta_regexp_get(state, receiver, TA_FIELD_LAST_INDEX)) return false;
    ta_binary64 previous = *ta_peek(state, 0);
    /* A replay reads back the 0 this call wrote: the value it read first was set aside. */
    ta_native_journal *journal = ta_native_journal_of(state);
    if (journal->replaying) previous.bits = ta_peek(state, 0)->bits = journal->aside;
    journal->aside = previous.bits;
    bool same;
    if (!ta_regexp_same(state, (ta_operands){previous, ta_pack_value(TA_NUMBER, 0)}, &same) ||
        (!same && !ta_regexp_set_index(state, receiver, 0)) || !ta_regexp_builtin(state, receiver)) return false;
    ta_regexp_subject subject = {.regexp = receiver, .input = ta_unpack_scalar(*ta_peek(state, 1))};
    bool matched;
    if (!ta_regexp_step(state, &subject, &matched)) return false;
    double index = matched ? (double)subject.engine.slots[0] : -1;
    if (!ta_regexp_get(state, receiver, TA_FIELD_LAST_INDEX)) return false;
    ta_binary64 current = ta_pop_slot(state);
    if (!ta_regexp_same(state, (ta_operands){current, previous}, &same) ||
        (!same && !ta_regexp_set_last_index(state, receiver, previous))) return false;
    ta_drop(state, 2);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, index));
}

/* The letters of ToString(Get(R, "flags")) as a ta_regexp_flag set, with TA_REGEX_FLAGS_IRREGULAR when
 * a letter is no flag or repeats and TA_REGEX_FLAGS_NULLISH when the value was undefined or null. */
static bool ta_regexp_builtin_flags(ta_tinyscript_executor *state, ta_binary64 regexp, uint32_t *flags);

/* A retry after a later conversion (lastIndex's valueOf, which may recompile R) takes the flags the
 * first attempt read, as the method read them once before it (22.2.6.8, 22.2.6.11). */
static bool ta_regexp_flags_kept(ta_tinyscript_executor *state, uint32_t *flags)
{
    double kept = *flags;
    if (!ta_replay_snapshot(state, &kept)) return false;
    *flags = (uint32_t)kept;
    return true;
}

bool ta_regexp_flags(ta_tinyscript_executor *state, ta_binary64 regexp, uint32_t *flags)
{
    if (ta_regexp_builtin_flags(state, regexp, flags)) return ta_regexp_flags_kept(state, flags);
    if (!ta_regexp_get(state, regexp, TA_FIELD_REGEX_FLAGS)) return false;
    uint8_t kind = ta_tag_kind(ta_peek(state, 0)->bits);
    if (!ta_regexp_text(state)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_pop(state), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    static const char letters[TA_REGEXP_FLAG_COUNT] = {'d', 'g', 'i', 'm', 's', 'u', 'v', 'y'};
    *flags = kind == TA_VOID || kind == TA_NULL ? TA_REGEX_FLAGS_NULLISH : 0;
    for (size_t index = 0; index < view.units.length / 2; ++index) {
        uint32_t unit = ta_regexp_u16(view.units.data + 2 * index), bit = 0;
        for (uint32_t letter = 0; letter < TA_REGEXP_FLAG_COUNT && !bit; ++letter)
            if (unit == (uint32_t)letters[letter]) bit = 1u << letter;
        *flags |= !bit || (*flags & bit) ? TA_REGEX_FLAGS_IRREGULAR : bit;
    }
    return ta_regexp_flags_kept(state, flags);
}

/* The loop of @@match and @@replace under g (22.2.6.8, 22.2.6.11) over the built-in exec, without
 * its observable steps: lastIndex was set to 0, the built-in exec reads back the number it last
 * wrote, and the loop ends at the exec that fails, which writes 0 again. */
typedef struct {
    ta_regexp_engine engine;
    double input;
    uint32_t last;     /* lastIndex as the built-in exec and the empty-match advance left it. */
    bool full_unicode; /* The flags hold u or v. */
} ta_regexp_scan;

static bool ta_regexp_scan_next(ta_tinyscript_executor *state, ta_regexp_scan *scan, bool *matched)
{
    bool global = (scan->engine.flags & TA_REGEXP_GLOBAL) != 0, sticky = (scan->engine.flags & TA_REGEXP_STICKY) != 0;
    if (!ta_regexp_try(state, &(ta_regexp_attempt){&scan->engine, scan->input, global || sticky ? scan->last : 0, sticky, 0}, matched))
        return false;
    if (!*matched) {
        scan->last = 0;
        return true;
    }
    /* flags claims g, but the exec neither reads nor writes lastIndex: the loop would not end. */
    if (!global && !sticky) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    scan->last = scan->engine.slots[1];
    if (scan->engine.slots[0] != scan->engine.slots[1]) return true;
    ta_string_view view;
    if (!ta_string_view_at(state, scan->input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    scan->last = ta_regexp_advance(view.units, scan->last, scan->full_unicode);
    return true;
}

/* Under g: lastIndex set to 0, the exec checked to be the built-in one, and the engine loaded for a
 * scan whose input and full_unicode the caller set. */
static bool ta_regexp_scan_begin(ta_tinyscript_executor *state, ta_binary64 regexp, ta_regexp_scan *scan)
{
    scan->last = 0;
    return ta_regexp_set_index(state, regexp, 0) && ta_regexp_builtin(state, regexp) &&
           ta_regexp_load(state, ta_regexp_descriptor(state, regexp), &scan->engine);
}

/* RegExp.prototype[@@match] (22.2.6.8). */
static bool ta_regexp_match_method(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 argument)
{
    uint32_t flags;
    if (!ta_regexp_receiver(state, receiver) || !ta_regexp_input(state, argument) ||
        !ta_regexp_flags(state, receiver, &flags)) return false;
    if (!(flags & TA_REGEXP_GLOBAL)) return ta_regexp_builtin(state, receiver) && ta_regexp_builtin_exec(state, receiver);
    ta_regexp_scan scan = {.input = ta_unpack_scalar(*ta_peek(state, 0)),
                           .full_unicode = (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0};
    if (!ta_regexp_scan_begin(state, receiver, &scan)) return false;
    uint32_t count = 0;
    bool matched;
    do {
        if (!ta_regexp_scan_next(state, &scan, &matched)) return false;
        count += matched;
    } while (matched);
    if (!count) {
        ta_drop(state, 1);
        return ta_push_slot(state, ta_pack_value(TA_NULL, 0));
    }
    if (!ta_regexp_array(state, count)) return false;
    ta_regexp_found found = {scan.engine.program, scan.engine.slots, scan.input};
    for (uint32_t index = 0; index < count; ++index) {
        if (!ta_regexp_scan_next(state, &scan, &matched)) return false;
        if (!matched) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_regexp_capture(state, &found, 0)) return false;
        uint64_t value = ta_pop_slot(state).bits;
        ta_regexp_array_at(state, 0)->elements.values[index] = value;
    }
    ta_binary64 result = ta_pop_slot(state);
    ta_drop(state, 1);
    return ta_push_slot(state, result);
}

/* GetSubstitution (22.1.3.19.1) for a match of the built-in exec: its captures are the engine's slots
 * and its named captures the program's names, so nothing is read through Get. */
typedef struct {
    ta_bytes input;       /* S, UTF-16 units. */
    ta_bytes replacement; /* The template. */
    const ta_regexp_program *program;
    const uint32_t *slots;
} ta_regexp_template;

static ta_bytes ta_regexp_slice(ta_bytes units, size_t first, size_t last)
{
    return (ta_bytes){units.data + 2 * first, 2 * (last - first)};
}

/* A group's text, empty when it did not participate. */
static ta_bytes ta_regexp_group_text(const ta_regexp_template *template, uint32_t group)
{
    uint32_t start = template->slots[2 * group], end = template->slots[2 * group + 1];
    if (start == TA_REGEXP_UNSET || end == TA_REGEXP_UNSET || end < start) return (ta_bytes){template->input.data, 0};
    return ta_regexp_slice(template->input, start, end);
}

/* $<name>: the text of the first group of that name that participated, else empty. */
static ta_bytes ta_regexp_named_text(const ta_regexp_template *template, ta_bytes name)
{
    for (uint32_t index = 0; index < template->program->names; ++index) {
        ta_bytes other;
        uint32_t group = ta_regexp_name_at(template->program, index, &other);
        if (ta_equal(name, other) && template->slots[2 * group] != TA_REGEXP_UNSET) return ta_regexp_group_text(template, group);
    }
    return (ta_bytes){template->input.data, 0};
}

static bool ta_regexp_digit(ta_bytes units, size_t index)
{
    if (index >= units.length / 2) return false;
    uint32_t unit = ta_regexp_u16(units.data + 2 * index);
    return unit >= '0' && unit <= '9';
}

/* Returns the bytes it writes, or would where they do not fit. */
static uint64_t ta_regexp_substitute(const ta_regexp_template *template, ta_writer *out)
{
    ta_bytes text = template->replacement;
    uint64_t written = text.length;
    size_t units = text.length / 2, length = template->input.length / 2, start = 0, index = 0;
    uint32_t captures = template->program->captures - 1, end = template->slots[1];
    while (index + 1 < units) {
        if (ta_regexp_u16(text.data + 2 * index) != '$') { ++index; continue; }
        uint32_t next = ta_regexp_u16(text.data + 2 * index + 2);
        size_t consumed = 2;
        ta_bytes piece;
        if (next == '$') piece = ta_regexp_slice(text, index, index + 1);
        else if (next == '&') piece = ta_regexp_group_text(template, 0);
        else if (next == '`') piece = ta_regexp_slice(template->input, 0, template->slots[0]);
        else if (next == '\'') piece = ta_regexp_slice(template->input, end < length ? end : length, length);
        else if (ta_regexp_digit(text, index + 1)) {
            /* $nn when nn names a group, else $n when n does; otherwise the $ is text. */
            uint32_t group = next - '0';
            if (ta_regexp_digit(text, index + 2)) {
                uint32_t two = group * 10 + ta_regexp_u16(text.data + 2 * index + 4) - '0';
                if (two >= 1 && two <= captures) { group = two; consumed = 3; }
            }
            if (group < 1 || group > captures) { ++index; continue; }
            piece = ta_regexp_group_text(template, group);
        } else if (next == '<' && template->program->names) {
            size_t close = index + 2;
            while (close < units && ta_regexp_u16(text.data + 2 * close) != '>') ++close;
            if (close == units) { ++index; continue; }
            piece = ta_regexp_named_text(template, ta_regexp_slice(text, index + 2, close));
            consumed = close + 1 - index;
        } else { ++index; continue; }
        ta_write(out, ta_regexp_slice(text, start, index));
        ta_write(out, piece);
        written = written + piece.length - 2u * consumed; /* The $ form gives way to the piece. */
        index += consumed;
        start = index;
    }
    ta_write(out, ta_regexp_slice(text, start, units));
    return written;
}

/* RegExp.prototype[@@replace] (22.2.6.11) with a string replacement; a function's is a guest call
 * (Q5). Without g one exec runs, with its observable steps; with g the scan replays the loop. */
static bool ta_regexp_replace(ta_tinyscript_executor *state, const ta_method_call *call)
{
    ta_binary64 regexp = call->receiver;
    if (!ta_regexp_receiver(state, regexp) || !ta_regexp_input(state, call->argument)) return false;
    if (ta_callable(call->second)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    uint32_t flags;
    if (!ta_regexp_input(state, call->second) || !ta_regexp_flags(state, regexp, &flags)) return false;
    ta_regexp_scan scan = {.input = ta_unpack_scalar(*ta_peek(state, 1)),
                           .full_unicode = (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0};
    double replacement = ta_unpack_scalar(*ta_peek(state, 0));
    bool global = (flags & TA_REGEXP_GLOBAL) != 0, matched;
    if (global) {
        if (!ta_regexp_scan_begin(state, regexp, &scan) || !ta_regexp_scan_next(state, &scan, &matched)) return false;
    } else {
        ta_regexp_subject subject = {.regexp = regexp, .input = scan.input};
        if (!ta_regexp_builtin(state, regexp) || !ta_regexp_step(state, &subject, &matched)) return false;
        scan.engine = subject.engine;
    }
    if (!matched) {
        ta_drop(state, 1);
        return true; /* S, unchanged. */
    }
    ta_text_builder builder;
    if (!ta_begin_text(state, &builder)) return false;
    do {
        /* Each pass writes the whole text: under g the scan runs again from lastIndex 0. */
        if (global) {
            scan.last = 0;
            if (!ta_regexp_scan_next(state, &scan, &matched)) return false;
        } else matched = true; /* The one match stays in the slots. */
        ta_string_view input, template_view;
        if (!ta_string_view_at(state, scan.input, &input) || !ta_string_view_at(state, replacement, &template_view))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        size_t previous = 0;
        /* Counted on once the text outgrows its room, until it passes a string's limit (ta_text_within_limit). */
        uint64_t written = 0;
        ta_regexp_template template = {input.units, template_view.units, &scan.engine.program, scan.engine.slots};
        while (matched && !(builder.writer.failed && written > TA_TEXT_LIMIT_BYTES)) {
            if (scan.engine.slots[0] >= previous) {
                ta_write(&builder.writer, ta_regexp_slice(input.units, previous, scan.engine.slots[0]));
                written += 2u * (uint64_t)(scan.engine.slots[0] - previous) + ta_regexp_substitute(&template, &builder.writer);
                previous = scan.engine.slots[1];
            }
            matched = false;
            if (global && !ta_regexp_scan_next(state, &scan, &matched)) return false;
        }
        ta_write(&builder.writer, ta_regexp_slice(input.units, previous, input.units.length / 2));
        written += 2u * (uint64_t)(input.units.length / 2 - previous);
        if (!ta_text_within_limit(state, written)) return false;
    } while (ta_text_again(state, &builder));
    if (!ta_end_text(state, &builder)) return false;
    ta_binary64 result = ta_pack_value(TA_STRING, ta_pop(state));
    ta_drop(state, 2);
    return ta_push_slot(state, result);
}

/* Whether R is a RegExp whose exec and flags are the built-in ones, so its @@replace runs no guest
 * code but a replacement function. */
static bool ta_regexp_plain(ta_tinyscript_executor *state, ta_binary64 regexp)
{
    ta_key exec = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC), flags = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
    uint64_t method = ta_tag_prefix(TA_VOID), getter = ta_tag_prefix(TA_VOID);
    ta_accessor_descriptor pair;
    return ta_regexp_descriptor(state, regexp) && ta_chain_lookup(state, (ta_key_query){regexp, &exec}, &method) &&
        method == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits &&
        ta_chain_lookup(state, (ta_key_query){regexp, &flags}, &getter) && ta_accessor_pair(state, getter, &pair) &&
        pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_REGEXP_FLAGS).bits;
}

/* Appends value to an internal array. */
static bool ta_regexp_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length)) || !ta_push_slot(state, value) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* One match's arguments for the replacement function: the matched text, the captures, the position,
 * S and, when the pattern names groups, the groups object; appended to calls. */
static bool ta_regexp_call_arguments(ta_tinyscript_executor *state, const ta_regexp_found *found, ta_binary64 calls)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 arguments = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, arguments)) return false;
    for (uint32_t group = 0; group < found->program.captures; ++group) {
        if (!ta_regexp_capture(state, found, group) || !ta_regexp_append(state, arguments, ta_pop_slot(state))) return false;
    }
    if (!ta_regexp_append(state, arguments, ta_pack_value(TA_NUMBER, found->slots[0])) ||
        !ta_regexp_append(state, arguments, ta_pack_value(TA_STRING, found->input))) return false;
    if (found->program.names && (!ta_regexp_group_object(state, found, ta_regexp_capture) ||
        !ta_regexp_append(state, arguments, ta_pop_slot(state)))) return false;
    if (!ta_regexp_append(state, calls, arguments)) return false;
    ta_drop(state, 1);
    return true;
}

bool ta_regexp_replace_matches(ta_tinyscript_executor *state, ta_binary64 regexp, ta_replace_matches *matches)
{
    matches->started = false;
    if (ta_tag_kind(matches->text.bits) != TA_STRING || !ta_regexp_plain(state, regexp)) return true;
    /* Without g, RegExpBuiltinExec's ToLength(lastIndex) calls an object's valueOf or an accessor's
     * getter: guest code, so the matches are found in bytecode. Asked before the flags are read, so
     * that path reads them once. */
    ta_key last_key = ta_fixed_key(TA_FIELD_LAST_INDEX);
    uint64_t last_index = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){regexp, &last_key}, &last_index);
    if (ta_object_type(ta_tag_kind(last_index)) || ta_tag_kind(last_index) == TA_ACCESSOR) return true;
    uint32_t flags;
    if (!ta_regexp_flags(state, regexp, &flags)) return false;
    if (matches->all && (flags & TA_REGEX_FLAGS_NULLISH))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.replaceAll requires the RegExp's flags");
    if (matches->all && !(flags & TA_REGEXP_GLOBAL))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.replaceAll requires a global RegExp");
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    matches->calls = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, matches->text) || !ta_push_slot(state, matches->calls)) return false;
    ta_regexp_scan scan = {.input = ta_unpack_scalar(matches->text),
                           .full_unicode = (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0};
    bool global = (flags & TA_REGEXP_GLOBAL) != 0, matched;
    if (global) {
        if (!ta_regexp_scan_begin(state, regexp, &scan) || !ta_regexp_scan_next(state, &scan, &matched)) return false;
    } else {
        ta_regexp_subject subject = {.regexp = regexp, .input = scan.input};
        if (!ta_regexp_step(state, &subject, &matched)) return false;
        scan.engine = subject.engine;
    }
    matches->position_at = scan.engine.program.captures;
    while (matched) {
        ta_regexp_found found = {scan.engine.program, scan.engine.slots, scan.input};
        if (!ta_regexp_call_arguments(state, &found, matches->calls)) return false;
        matched = false;
        if (global && !ta_regexp_scan_next(state, &scan, &matched)) return false;
    }
    matches->started = true;
    return true;
}

/* A property of an object or function for SpeciesConstructor, undefined when absent. A guest getter
 * is UNSUPPORTED; RegExp's get [Symbol.species] answers its receiver. */
static bool ta_regexp_species_field(ta_tinyscript_executor *state, ta_binary64 *object, const ta_key *key)
{
    ta_binary64 holder = *object;
    if (!ta_function_properties(state, &holder)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){holder, key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR || ta_tag_kind(raw) == 0) {
        ta_accessor_descriptor accessor;
        if (!ta_accessor_pair(state, raw, &accessor) ||
            accessor.get.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_REGEXP_SPECIES).bits)
            return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        return true;
    }
    object->bits = raw;
    return true;
}

/* SpeciesConstructor(R, %RegExp%) (7.3.22) when it answers %RegExp%: no constructor, or one whose
 * @@species is undefined, null or %RegExp%. Another species is a TypeError when it cannot construct, else a
 * guest constructor: UNSUPPORTED. */
static bool ta_regexp_species(ta_tinyscript_executor *state, ta_binary64 regexp)
{
    ta_binary64 constructor = regexp;
    ta_key name = ta_fixed_key(TA_FIELD_CONSTRUCTOR), species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    if (!ta_regexp_species_field(state, &constructor, &name)) return false;
    uint8_t kind = ta_tag_kind(constructor.bits);
    if (kind == TA_VOID) return true;
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "RegExp species constructor is not an object");
    if (!ta_regexp_species_field(state, &constructor, &species)) return false;
    kind = ta_tag_kind(constructor.bits);
    if (kind == TA_VOID || kind == TA_NULL || constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP).bits) return true;
    /* Another species: a TypeError when it is no constructor, else a guest construct. */
    return ta_require_constructor(state, constructor) && ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
}

/* The splitter of @@split: R's program run sticky at each position, the pieces counted, or put into
 * the array on top of the stack once it exists. */
typedef struct {
    ta_regexp_engine engine;
    double input;
    uint32_t limit, count;
    bool full_unicode, fill;
} ta_regexp_splitter;

/* The value on top when filling, else nothing: counted, or put into the array below it. */
static void ta_regexp_split_put(ta_tinyscript_executor *state, ta_regexp_splitter *splitter)
{
    if (splitter->fill) {
        uint64_t value = ta_pop_slot(state).bits;
        ta_regexp_array_at(state, 0)->elements.values[splitter->count] = value;
    }
    ++splitter->count;
}

/* One piece, the range's text. */
static bool ta_regexp_split_piece(ta_tinyscript_executor *state, ta_regexp_splitter *splitter, const ta_regexp_range *range)
{
    if (splitter->fill && !ta_regexp_substring(state, range)) return false;
    ta_regexp_split_put(state, splitter);
    return true;
}

/* 22.2.6.14 steps 13 to 25 over the engine, which needs no lastIndex: the splitter is this
 * operation's own object, so its Set and Get are not observable. */
static bool ta_regexp_split_pass(ta_tinyscript_executor *state, ta_regexp_splitter *splitter)
{
    ta_string_view view;
    if (!ta_string_view_at(state, splitter->input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t size = (uint32_t)(view.units.length / 2), previous = 0, position = 0;
    bool matched;
    splitter->count = 0;
    if (!size) {
        if (!ta_regexp_try(state, &(ta_regexp_attempt){&splitter->engine, splitter->input, 0, true, 0}, &matched)) return false;
        return matched || ta_regexp_split_piece(state, splitter, &(ta_regexp_range){splitter->input, 0, 0});
    }
    /* The steps try the splitter, sticky, at each position until it matches: one search from the
     * position finds that first match, as the engine tries the same starts in the same order. */
    while (position < size) {
        if (!ta_regexp_try(state, &(ta_regexp_attempt){&splitter->engine, splitter->input, position, false, size}, &matched))
            return false;
        if (!matched) break;
        position = splitter->engine.slots[0];
        uint32_t end = splitter->engine.slots[1];
        if (end > size) end = size;
        if (end == previous) {
            if (!ta_string_view_at(state, splitter->input, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            position = ta_regexp_advance(view.units, position, splitter->full_unicode);
            continue;
        }
        if (!ta_regexp_split_piece(state, splitter, &(ta_regexp_range){splitter->input, previous, position})) return false;
        if (splitter->count == splitter->limit) return true;
        previous = end;
        ta_regexp_found found = {splitter->engine.program, splitter->engine.slots, splitter->input};
        for (uint32_t group = 1; group < found.program.captures; ++group) {
            if (splitter->fill && !ta_regexp_capture(state, &found, group)) return false;
            ta_regexp_split_put(state, splitter);
            if (splitter->count == splitter->limit) return true;
        }
        position = previous;
    }
    return ta_regexp_split_piece(state, splitter, &(ta_regexp_range){splitter->input, previous, size});
}

/* RegExp.prototype[@@split] (22.2.6.14). The splitter it constructs is %RegExp% over R's source with
 * R's flags and y; its program is R's when those flags compile alike (g, d and y do not change it),
 * else one made for them. */
static bool ta_regexp_split(ta_tinyscript_executor *state, const ta_method_call *call)
{
    ta_binary64 regexp = call->receiver;
    uint32_t flags;
    if (!ta_regexp_receiver(state, regexp) || !ta_regexp_input(state, call->argument) ||
        !ta_regexp_species(state, regexp) || !ta_regexp_flags(state, regexp, &flags)) return false;
    /* Construct(%RegExp%, [R, flags + y]): IsRegExp(R) reads @@match, then the flags are parsed. */
    ta_binary64 match = regexp;
    ta_key match_key = ta_protocol_key(TA_WELL_KNOWN_MATCH);
    uint32_t descriptor = ta_regexp_descriptor(state, regexp);
    if (!ta_regexp_species_field(state, &match, &match_key)) return false;
    if (!descriptor) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if ((flags & (TA_REGEX_FLAGS_IRREGULAR | TA_REGEX_FLAGS_NULLISH)) ||
        (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) == (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS))
        return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid regular expression flags");
    /* The splitter's RegExpExec calls the exec it inherits: one that is not the built-in is guest code. */
    ta_key exec = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_binary64 prototype = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE));
    if (!ta_chain_lookup(state, (ta_key_query){prototype, &exec}, &method) ||
        method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits)
        return ta_unsupported(state, "RegExp.prototype[Symbol.split] when RegExp.prototype.exec is not the built-in one (a native calls no guest code)");
    ta_regexp_splitter splitter = {.input = ta_unpack_scalar(*ta_peek(state, 0)), .limit = UINT32_MAX,
                                   .full_unicode = (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0};
    uint32_t compiled = TA_REGEXP_IGNORE_CASE | TA_REGEXP_MULTILINE | TA_REGEXP_DOT_ALL | TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS;
    if ((flags & compiled) != (ta_regexp_set(state, descriptor) & compiled) && !ta_regexp_reflagged(state, flags, &descriptor)) return false;
    if (!ta_regexp_load(state, descriptor, &splitter.engine)) return false;
    if (ta_tag_kind(call->second.bits) != TA_VOID) {
        double number;
        if (!ta_require_number(state, call->second, &number)) return false;
        splitter.limit = ta_number_word(number);
    }
    if (splitter.limit && !ta_regexp_split_pass(state, &splitter)) return false;
    uint32_t count = splitter.limit ? splitter.count : 0;
    if (!ta_regexp_array(state, count)) return false;
    splitter.fill = true;
    if (count && !ta_regexp_split_pass(state, &splitter)) return false;
    ta_binary64 result = ta_pop_slot(state);
    ta_drop(state, 1);
    return ta_push_slot(state, result);
}

/* ToLength (7.1.20) of the number on top, popped. */
static double ta_regexp_length(ta_tinyscript_executor *state)
{
    double number = ta_pop(state);
    return !(number > 0) ? 0 : number > 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)number;
}

/* RegExp.prototype[@@matchAll] (22.2.6.9). The matcher it constructs is %RegExp% over R's source and
 * flags: a RegExp of R's program when the flags, read through Get, are R's own, else of one made for
 * them. */
static bool ta_regexp_match_all(ta_tinyscript_executor *state, const ta_method_call *call)
{
    ta_binary64 regexp = call->receiver;
    uint32_t flags;
    if (!ta_regexp_receiver(state, regexp) || !ta_regexp_input(state, call->argument) ||
        !ta_regexp_species(state, regexp) || !ta_regexp_flags(state, regexp, &flags)) return false;
    ta_binary64 match = regexp;
    ta_key match_key = ta_protocol_key(TA_WELL_KNOWN_MATCH);
    uint32_t descriptor = ta_regexp_descriptor(state, regexp);
    if (!ta_regexp_species_field(state, &match, &match_key)) return false;
    if (!descriptor) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if ((flags & (TA_REGEX_FLAGS_IRREGULAR | TA_REGEX_FLAGS_NULLISH)) ||
        (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) == (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS))
        return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid regular expression flags");
    if (!ta_regexp_reflagged(state, flags, &descriptor) || !ta_push(state, (double)descriptor) || !ta_regexp_object(state)) return false;
    ta_binary64 matcher = ta_pack_value(TA_RECORD, ta_pop(state));
    if (!ta_push_slot(state, matcher) || !ta_regexp_get(state, regexp, TA_FIELD_LAST_INDEX) ||
        !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS) ||
        !ta_regexp_set_last_index(state, matcher, ta_pack_value(TA_NUMBER, ta_regexp_length(state))) ||
        !ta_regexp_string_iterator(state, &(ta_regexp_iteration){matcher, ta_unpack_scalar(*ta_peek(state, 1)),
            (flags & TA_REGEXP_GLOBAL) != 0, (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0})) return false;
    ta_binary64 result = ta_pop_slot(state);
    ta_drop(state, 2);
    return ta_push_slot(state, result);
}

bool ta_regexp_string_iterator(ta_tinyscript_executor *state, const ta_regexp_iteration *iteration)
{
    /* The family's prototype is made on first use, so a realm without matchAll pays nothing for it. */
    ta_iterator probe = {.source = TA_REGEXPSTRING};
    if (!ta_ensure_iterator_species(state, ta_iterator_family(&probe))) return false;
    ta_iterator *iterator = ta_allocate(ta_heap_arena(state), sizeof *iterator, _Alignof(ta_iterator));
    if (!iterator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t bits = (iteration->global ? TA_REGEXP_STRING_GLOBAL : 0) | (iteration->full_unicode ? TA_REGEXP_STRING_UNICODE : 0);
    *iterator = (ta_iterator){.receiver = iteration->input, .source = TA_REGEXPSTRING, .array_like = true, .mode = TA_ITER_VALUES,
                              .current = ta_tag_prefix(TA_VOID), .index = iteration->matcher.bits, .table = {.hint = bits}};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = iterator}) || !ta_realm_iterator(state)) return false;
    return ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)));
}

/* A flag getter's name as a key to look up, its units in units (every name is longer than the two
 * units a key holds in place): no string is made. */
typedef struct {
    uint8_t units[2 * 12];
    ta_key key;
} ta_regexp_flag_name;

static void ta_regexp_flag_key(uint32_t bit, ta_regexp_flag_name *name)
{
    const char *text = ta_regexp_flag_names[bit];
    size_t length = 0;
    for (; text[length]; ++length) {
        name->units[2 * length] = (uint8_t)text[length];
        name->units[2 * length + 1] = 0;
    }
    name->key = (ta_key){.type = TA_STRING, .tail = {name->units, 2 * length}};
    name->key.hash = ta_key_hash_compute(&name->key);
}

/* %RegExp.prototype%, when receiver is a record of it with no own accessor, and the prototype is
 * marked as one, so that a write to it, as to any prototype, moves the field epoch; else 0. */
static uint32_t ta_regexp_plain_prototype(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    uint32_t prototype = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE);
    const ta_record *record = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    const ta_record *held = prototype ? ta_record_at(state, prototype) : NULL;
    if (!record || !held || !held->is_prototype || record->prototype.bits != ta_pack_value(TA_RECORD, prototype).bits ||
        record->indices != TA_INDICES_NONE || record->field_count >= TA_RECORD_TABLE) return 0;
    for (uint32_t i = 0; i < record->field_count; ++i)
        if (ta_tag_kind(ta_record_pairs(record)[i].value) == TA_ACCESSOR) return 0;
    return prototype;
}

/* A fact about prototype noted in the cache's two slots from slot, its id then the field epoch. */
typedef struct {
    uint32_t prototype, slot;
} ta_regexp_fact_note;

/* Whether the fact was noted while no prototype has been written since. */
static bool ta_regexp_noted(ta_tinyscript_executor *state, ta_regexp_fact_note note)
{
    uint32_t cache = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_CACHE);
    const ta_array *slots = cache ? ta_array_at(state, cache) : NULL;
    return note.prototype && slots && slots->length >= TA_REGEXP_CACHE_LENGTH &&
           slots->elements.values[note.slot] == ta_pack_value(TA_NUMBER, note.prototype).bits &&
           slots->elements.values[note.slot + 1] == ta_pack_value(TA_NUMBER, ta_hot_view(state)->field_epoch).bits;
}

static void ta_regexp_note(ta_tinyscript_executor *state, ta_regexp_fact_note note)
{
    uint32_t cache = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_CACHE);
    const ta_array *slots = cache ? ta_array_at(state, cache) : NULL;
    if (!note.prototype || !slots || slots->length < TA_REGEXP_CACHE_LENGTH) return;
    ta_array *writable = ta_writable_array(state, slots, cache);
    if (!writable) return;
    writable->elements.values[note.slot] = ta_pack_value(TA_NUMBER, note.prototype).bits;
    writable->elements.values[note.slot + 1] = ta_pack_value(TA_NUMBER, ta_hot_view(state)->field_epoch).bits;
}

/* An entry's program checked as an image's are, or with no scratch, the scratch its check needs
 * counted into reload->room. */
static ta_tinyscript_status ta_regexp_entry_check(ta_tinyscript_executor *state, uint32_t entry, ta_regexp_reload *reload)
{
    const ta_array *array = ta_array_at(state, entry);
    ta_string_view program;
    if (!array || !array->elements.dense || array->elements.size < TA_REGEXP_ENTRY_FIELDS ||
        !ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = array->elements.values[TA_REGEXP_ENTRY_PROGRAM]}), &program))
        return TA_TINYSCRIPT_INVALID;
    size_t room = program.units.length / 8 + 1;
    if (!reload->scratch.capacity) {
        if (room > reload->room) reload->room = room;
        return TA_TINYSCRIPT_OK;
    }
    if (reload->scratch.capacity < room) return TA_TINYSCRIPT_LIMIT;
    ta_buffer scratch = reload->scratch;
    return ta_regexp_program_check(program.units, &scratch) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
}

static const ta_array *ta_regexp_reload_cache(const ta_tinyscript_executor *state, uint32_t cache)
{
    const ta_array *slots = ta_array_at(state, cache);
    return slots && slots->elements.dense && slots->elements.size >= TA_REGEXP_CACHE_LENGTH ? slots : NULL;
}

ta_tinyscript_status ta_regexp_reload_programs(ta_tinyscript_executor *state, ta_regexp_reload *reload)
{
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    if (reload->cache) {
        const ta_array *slots = ta_regexp_reload_cache(state, reload->cache);
        if (!slots) return TA_TINYSCRIPT_INVALID;
        for (uint32_t slot = 0; slot < TA_REGEXP_CACHE_SLOTS && status == TA_TINYSCRIPT_OK; ++slot)
            if (ta_tag_kind(slots->elements.values[slot]) == TA_ARRAY)
                status = ta_regexp_entry_check(state, (uint32_t)ta_unpack_scalar((ta_binary64){.bits = slots->elements.values[slot]}), reload);
        return status;
    }
    const ta_hot_state *hot = ta_hot_view(state);
    for (uint32_t id = 1; id <= hot->object_count && status == TA_TINYSCRIPT_OK; ++id) {
        const ta_object *object = &hot->objects[-(ptrdiff_t)id];
        if (object->kind == TA_OBJECT_RECORD && object->value.ordinary.regexp & TA_REGEXP_RUNTIME)
            status = ta_regexp_entry_check(state, object->value.ordinary.regexp & ~TA_REGEXP_RUNTIME, reload);
    }
    return status;
}

ta_tinyscript_status ta_regexp_reload_notes(ta_tinyscript_executor *state, uint32_t cache)
{
    const ta_array *slots = ta_regexp_reload_cache(state, cache);
    ta_array *writable = slots ? ta_writable_array(state, slots, cache) : NULL;
    if (!writable) return slots ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID;
    for (uint32_t slot = TA_REGEXP_PLAIN_PROTOTYPE; slot <= TA_REGEXP_BUILTIN_EPOCH; ++slot)
        writable->elements.values[slot] = ta_pack_value(TA_VOID, 0).bits;
    return TA_TINYSCRIPT_OK;
}

/* Whether a check found no guest accessor among the flags, @@match and the flag getters on the
 * chain of a RegExp of receiver's prototype, while no prototype has been written since. */
static bool ta_regexp_chain_known(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    return ta_regexp_noted(state, (ta_regexp_fact_note){ta_regexp_plain_prototype(state, receiver), TA_REGEXP_PLAIN_PROTOTYPE});
}

/* Notes that the check found none for receiver, when its own properties had no part in it. */
static void ta_regexp_chain_note(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    ta_regexp_note(state, (ta_regexp_fact_note){ta_regexp_plain_prototype(state, receiver), TA_REGEXP_PLAIN_PROTOTYPE});
}

/* Whether prototype's flags getter and flag getters, found on its chain, are the built-in ones. */
static bool ta_regexp_getters_builtin(ta_tinyscript_executor *state, uint32_t prototype)
{
    ta_binary64 holder = ta_pack_value(TA_RECORD, prototype);
    ta_key key = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    if (!ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw) || raw != (ta_tag_prefix(0) | TA_REGEX_FLAGS_GETTER))
        return false;
    for (uint32_t bit = 0; bit < TA_REGEX_FLAG_GETTERS; ++bit) {
        ta_regexp_flag_name name;
        ta_regexp_flag_key(bit, &name);
        raw = ta_tag_prefix(TA_VOID);
        if (!ta_chain_lookup(state, (ta_key_query){holder, &name.key}, &raw) ||
            raw != (ta_tag_prefix(0) | (TA_REGEX_FLAG_GETTER + bit))) return false;
    }
    return true;
}

/* The flags of a RegExp whose only own property is lastIndex, read from its program, when its
 * prototype's flags getter and flag getters are the built-in ones (then Get(R, "flags") runs no
 * guest code and gives its flag set's letters); false when they may not be. */
static bool ta_regexp_builtin_flags(ta_tinyscript_executor *state, ta_binary64 regexp, uint32_t *flags)
{
    uint32_t descriptor = ta_regexp_descriptor(state, regexp), prototype = ta_regexp_plain_prototype(state, regexp);
    if (!descriptor || !prototype) return false;
    const ta_record *record = ta_record_at(state, ta_unpack_scalar(regexp));
    if (record->field_count != 1 || ta_record_pairs(record)[0].key.type != TA_STRING ||
        ta_record_pairs(record)[0].key.value != (double)TA_FIELD_LAST_INDEX) return false;
    ta_regexp_fact_note note = {prototype, TA_REGEXP_BUILTIN_PROTOTYPE};
    if (!ta_regexp_noted(state, note)) {
        if (!ta_regexp_getters_builtin(state, prototype)) return false;
        ta_regexp_note(state, note);
    }
    *flags = ta_regexp_set(state, descriptor) & ((1u << TA_REGEX_FLAG_GETTERS) - 1);
    return true;
}

bool ta_regexp_string_match(ta_tinyscript_executor *state, ta_bc_binary_op *op)
{
    /* R's only own property is lastIndex, a data property (ta_regexp_plain_prototype), and its
     * prototype's @@match, exec, flags getter and flag getters are the built-in ones: Get(R, @@match),
     * ToString(Get(R, "flags")) and Get(R, "exec") run no guest code (22.1.3.13, 22.2.6.8 steps 4 and
     * 6, 22.2.7.1), and without g or y the steps left are RegExpBuiltinExec's alone. */
    uint32_t prototype = ta_regexp_plain_prototype(state, op->left), descriptor = ta_regexp_descriptor(state, op->left);
    if (!prototype || !descriptor || ta_record_at(state, ta_unpack_scalar(op->left))->field_count != 1 ||
        (ta_regexp_set(state, descriptor) & (TA_REGEXP_GLOBAL | TA_REGEXP_STICKY))) return false;
    ta_hot_state *hot = ta_hot(state);
    if (hot->regexp_match_epoch != hot->field_epoch) {
        ta_binary64 holder = ta_pack_value(TA_RECORD, prototype);
        ta_key match = ta_protocol_key(TA_WELL_KNOWN_MATCH), exec = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC);
        uint64_t found = ta_tag_prefix(TA_VOID), method = ta_tag_prefix(TA_VOID);
        if (!ta_chain_lookup(state, (ta_key_query){holder, &match}, &found) ||
            found != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_MATCH).bits ||
            !ta_chain_lookup(state, (ta_key_query){holder, &exec}, &method) ||
            method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits ||
            !ta_regexp_getters_builtin(state, prototype)) return false;
        hot->regexp_match_epoch = hot->field_epoch;
    }
    return ta_bc_regexp_exec(state, op, TA_REGEXP_EXEC_ARRAY);
}

/* Whether a property of an object is a guest accessor on its chain (a built-in getter is none). */
static bool ta_regexp_guest_field(ta_tinyscript_executor *state, ta_binary64 object, const ta_key *key)
{
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){object, key}, &raw);
    return ta_tag_kind(raw) == TA_ACCESSOR;
}

bool ta_regexp_protocol_plain(ta_tinyscript_executor *state, const ta_method_call *call, bool *plain)
{
    ta_binary64 receiver = call->receiver;
    bool guest = ta_has_guest_accessors(state);
    *plain = true;
    if (call->id == TA_NATIVE_PROTO_STRING_MATCH || call->id == TA_NATIVE_PROTO_STRING_MATCHALL || call->id == TA_NATIVE_PROTO_STRING_SEARCH) {
        /* String.prototype's match, matchAll and search with a pattern that is no object: Invoke of
         * RegExpCreate's result, whose method is RegExp.prototype's, a guest call unless built in. */
        uint32_t prototype = ta_well_known_id(state, TA_WELL_KNOWN_REGEXP_PROTOTYPE);
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_VOID || kind == TA_NULL || ta_object_type(ta_tag_kind(call->argument.bits)) || !prototype) return true;
        unsigned native = call->id == TA_NATIVE_PROTO_STRING_MATCH ? TA_NATIVE_PROTO_REGEXP_MATCH :
            call->id == TA_NATIVE_PROTO_STRING_MATCHALL ? TA_NATIVE_PROTO_REGEXP_MATCHALL : TA_NATIVE_PROTO_REGEXP_SEARCH;
        ta_key key = ta_protocol_key(call->id == TA_NATIVE_PROTO_STRING_MATCH ? TA_WELL_KNOWN_MATCH :
            call->id == TA_NATIVE_PROTO_STRING_MATCHALL ? TA_WELL_KNOWN_MATCHALL : TA_WELL_KNOWN_SEARCH);
        uint64_t method = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){ta_pack_value(TA_RECORD, prototype), &key}, &method);
        *plain = method == ta_pack_value(TA_NATIVE, native).bits;
        return true;
    }
    if (!ta_object_type(ta_tag_kind(receiver.bits))) return true; /* The C path's TypeError. */
    if (call->id == TA_NATIVE_PROTO_REGEXP_TOSTRING) {
        /* source and flags are Gets, ToString'd: a guest getter's, a Proxy's or an object's runs in bytecode. */
        *plain = !ta_proxy_object(state, receiver);
        for (uint32_t field = 0; *plain && field < 2; ++field) {
            ta_key key = ta_fixed_key(field ? TA_FIELD_REGEX_FLAGS : TA_FIELD_REGEX_SOURCE);
            uint64_t raw = ta_tag_prefix(TA_VOID);
            ta_chain_lookup(state, (ta_key_query){receiver, &key}, &raw);
            *plain = ta_tag_kind(raw) != TA_ACCESSOR && !ta_object_type(ta_tag_kind(raw));
        }
        if (!*plain) return true;
    }
    if (call->id == TA_NATIVE_GET_REGEXP_FLAGS || call->id == TA_NATIVE_PROTO_REGEXP_TOSTRING) {
        /* Each flag is a Get: a guest getter's or a Proxy's, on the receiver or its chain, runs in bytecode. */
        *plain = !ta_proxy_object(state, receiver);
        for (uint32_t bit = 0; *plain && bit < TA_REGEX_FLAG_GETTERS; ++bit) {
            ta_regexp_flag_name name;
            ta_regexp_flag_key(bit, &name);
            *plain = !ta_regexp_guest_field(state, receiver, &name.key);
        }
        return true;
    }
    if (call->id == TA_NATIVE_GLOBAL_REGEXP) {
        /* RegExp(pattern, flags), receiver the pattern: C reads a RegExp pattern while no guest
         * accessor exists, and converts flags that are no object. */
        *plain = ta_regexp_descriptor(state, receiver) && !guest && !ta_object_type(ta_tag_kind(call->argument.bits));
        return true;
    }
    if (call->id == TA_NATIVE_REGEXPSTRING_ITERATOR_NEXT) {
        /* A RegExp String Iterator's step: its matcher must be a RegExp with the built-in exec, whose
         * lastIndex converts without guest code. */
        const ta_object *object = ta_tag_kind(receiver.bits) == TA_ITERATOR ? ta_iterator_object(state, ta_unpack_scalar(receiver)) : NULL;
        const ta_iterator *iterator = object ? object->value.iterator : NULL;
        if (!iterator || iterator->source != TA_REGEXPSTRING || iterator->done || (iterator->table.hint & TA_REGEXP_STRING_LAST)) return true;
        receiver = (ta_binary64){.bits = iterator->index};
        ta_key key = ta_fixed_key(TA_FIELD_LAST_INDEX);
        uint64_t last_index = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){receiver, &key}, &last_index);
        if (ta_object_type(ta_tag_kind(last_index)) || ta_tag_kind(last_index) == TA_ACCESSOR) {
            *plain = false;
            return true;
        }
    }
    *plain = false;
    ta_key key;
    if (!ta_regexp_descriptor(state, receiver)) return true;
    /* A RegExp whose exec is known to be the built-in (ta_plain_regexp) needs no lookup. */
    if (!(ta_tag_kind(receiver.bits) == TA_RECORD && ta_plain_regexp(state, receiver))) {
        key = ta_native_key(TA_NATIVE_PROTO_REGEXP_EXEC);
        uint64_t method = ta_tag_prefix(TA_VOID);
        if (!ta_chain_lookup(state, (ta_key_query){receiver, &key}, &method) || method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_EXEC).bits)
            return true;
    }
    if (guest && !ta_regexp_chain_known(state, receiver)) {
        /* Guest accessors exist: flags and the flag getters it reads, and @@match, must be built in. */
        key = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
        if (ta_regexp_guest_field(state, receiver, &key)) return true;
        key = ta_protocol_key(TA_WELL_KNOWN_MATCH);
        if (ta_regexp_guest_field(state, receiver, &key)) return true;
        for (uint32_t bit = 0; bit < TA_REGEX_FLAG_GETTERS; ++bit) {
            ta_regexp_flag_name name;
            ta_regexp_flag_key(bit, &name);
            if (ta_regexp_guest_field(state, receiver, &name.key)) return true;
        }
        ta_regexp_chain_note(state, receiver);
    }
    /* split's limit converts after its splitter is constructed: one that runs guest code may recompile R. */
    if (call->id == TA_NATIVE_PROTO_REGEXP_SPLIT && ta_object_type(ta_tag_kind(call->second.bits))) return true;
    if (call->id == TA_NATIVE_PROTO_REGEXP_SPLIT || call->id == TA_NATIVE_PROTO_REGEXP_MATCHALL) {
        /* SpeciesConstructor answers %RegExp% by plain reads: no constructor, or %RegExp% with its own @@species. */
        key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
        uint64_t constructor = ta_tag_prefix(TA_VOID);
        ta_chain_lookup(state, (ta_key_query){receiver, &key}, &constructor);
        if (ta_tag_kind(constructor) != TA_VOID) {
            if (constructor != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_REGEXP).bits) return true;
            ta_binary64 holder = {.bits = constructor};
            ta_accessor_descriptor accessor;
            uint64_t raw = ta_tag_prefix(TA_VOID);
            key = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
            if (!ta_function_properties(state, &holder)) return false;
            ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw);
            if ((ta_tag_kind(raw) != TA_ACCESSOR && ta_tag_kind(raw) != 0) || !ta_accessor_pair(state, raw, &accessor) ||
                accessor.get.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_REGEXP_SPECIES).bits) return true;
        }
    }
    *plain = true;
    return true;
}

/* %RegExpStringIteratorPrototype%.next (22.2.9.2.1) short of its result object: the match array in
 * *value, or the iterator done. */
bool ta_regexp_string_next(ta_tinyscript_executor *state, ta_iterator *iterator)
{
    if (iterator->table.hint & TA_REGEXP_STRING_LAST) {
        iterator->done = true;
        iterator->current = ta_tag_prefix(TA_VOID);
        return true;
    }
    ta_binary64 matcher = {.bits = iterator->index};
    double input = iterator->receiver;
    uint32_t bits = iterator->table.hint;
    /* A program's exec: false with no error and nothing done; the caller's step runs it in bytecode
     * (ta_regexp_string_guest). */
    if (ta_regexp_exec_guest(state, matcher)) return false;
    if (!ta_regexp_builtin(state, matcher) || !ta_push_slot(state, ta_pack_value(TA_STRING, input)) ||
        !ta_regexp_builtin_exec(state, matcher)) return false;
    ta_binary64 match = *ta_peek(state, 0);
    if (ta_tag_kind(match.bits) == TA_NULL) {
        ta_drop(state, 1);
        iterator->done = true;
        iterator->current = ta_tag_prefix(TA_VOID);
        return true;
    }
    ta_string_view text;
    if (!(bits & TA_REGEXP_STRING_GLOBAL)) iterator->table.hint |= TA_REGEXP_STRING_LAST;
    else if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = ta_regexp_array_at(state, 0)->elements.values[0]}), &text))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    else if (!text.units.length) {
        /* An empty match: lastIndex advances past it, by a code point under u or v. */
        if (!ta_regexp_get(state, matcher, TA_FIELD_LAST_INDEX) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        double index = ta_regexp_length(state);
        if (!ta_string_view_at(state, input, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double next = index >= (double)UINT32_MAX ? index + 1 :
            (double)ta_regexp_advance(text.units, (uint32_t)index, (bits & TA_REGEXP_STRING_UNICODE) != 0);
        if (!ta_regexp_set_last_index(state, matcher, ta_pack_value(TA_NUMBER, next))) return false;
    }
    iterator->current = ta_pop_slot(state).bits;
    return true;
}

bool ta_regexp_string_guest(ta_tinyscript_executor *state, const ta_iterator *iterator)
{
    return iterator->source == TA_REGEXPSTRING && !iterator->done && !(iterator->table.hint & TA_REGEXP_STRING_LAST) &&
        ta_regexp_exec_guest(state, (ta_binary64){.bits = iterator->index});
}

/* String.prototype.search (22.1.3.22): an object's @@search, when it is RegExp's; else
 * RegExpCreate(pattern, undefined)'s @@search, when it is RegExp's. Another is a guest call. */
static bool ta_regexp_string_search(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 pattern)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.prototype.search requires a receiver");
    if (ta_object_type(ta_tag_kind(pattern.bits))) {
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_SEARCH);
        uint64_t method;
        if (ta_chain_lookup(state, (ta_key_query){pattern, &key}, &method)) {
            if (method == ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SEARCH).bits) return ta_regexp_search(state, pattern, receiver);
            if (ta_tag_kind(method) != TA_VOID && ta_tag_kind(method) != TA_NULL) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        }
    }
    if (!ta_push_slot(state, receiver) || !ta_regexp_text(state) || !ta_regexp_create(state, pattern, ta_pack_value(TA_VOID, 0)))
        return false;
    ta_binary64 created = ta_pop_slot(state), text = ta_pack_value(TA_STRING, ta_pop(state));
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_SEARCH);
    uint64_t method;
    if (!ta_chain_lookup(state, (ta_key_query){created, &key}, &method) ||
        method != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SEARCH).bits)
        return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_regexp_search(state, created, text);
}

bool ta_regexp_method(ta_tinyscript_executor *state, const ta_method_call *call)
{
    switch (call->id) {
        case TA_NATIVE_PROTO_REGEXP_EXEC: return ta_regexp_exec(state, call->receiver, call->argument);
        case TA_NATIVE_PROTO_REGEXP_TEST: return ta_regexp_test(state, call->receiver, call->argument);
        case TA_NATIVE_PROTO_REGEXP_SEARCH: return ta_regexp_search(state, call->receiver, call->argument);
        case TA_NATIVE_PROTO_REGEXP_MATCH: return ta_regexp_match_method(state, call->receiver, call->argument);
        case TA_NATIVE_PROTO_REGEXP_REPLACE: return ta_regexp_replace(state, call);
        case TA_NATIVE_PROTO_REGEXP_SPLIT: return ta_regexp_split(state, call);
        case TA_NATIVE_PROTO_REGEXP_MATCHALL: return ta_regexp_match_all(state, call);
        case TA_NATIVE_PROTO_STRING_SEARCH: return ta_regexp_string_search(state, call->receiver, call->argument);
        case TA_NATIVE_PROTO_REGEXP_TOSTRING: return ta_regexp_to_string(state, call->receiver);
        case TA_NATIVE_PROTO_REGEXP_COMPILE: return ta_regexp_compile_method(state, call);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    }
}

/* The text with each match replaced (RegExp.prototype[@@replace]'s steps 15 and 16): parts holds a
 * position, a matched length and a replacement per match; a match that starts before the end of the
 * previous one is skipped. */
static bool ta_regexp_compose(ta_tinyscript_executor *state, ta_binary64 text, ta_binary64 parts)
{
    const ta_array *list = ta_tag_kind(parts.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(parts)) : NULL;
    ta_string_view input, replacement;
    if (!list || ta_tag_kind(text.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(text), &input))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t length = input.units.length / 2, next = 0;
    ta_json_output out = {.arena = ta_heap_arena(state)};
    for (uint32_t i = 0; i + 2 < list->length; i += 3) {
        ta_binary64 position = {.bits = ta_array_element(state, list, i)}, matched = {.bits = ta_array_element(state, list, i + 1)};
        ta_binary64 piece = {.bits = ta_array_element(state, list, i + 2)};
        if (ta_tag_kind(piece.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(piece), &replacement) ||
            !ta_string_view_at(state, ta_unpack_scalar(text), &input)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double at = position.number;
        size_t first = !(at > 0) ? 0 : at > (double)length ? length : (size_t)at;
        if (first < next) continue;
        if (!ta_json_units(&out, (ta_bytes){input.units.data + 2 * next, 2 * (first - next)}) || !ta_json_units(&out, replacement.units))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        double width = matched.number;
        next = width > (double)(length - first) ? length : first + (size_t)width;
    }
    if (!ta_string_view_at(state, ta_unpack_scalar(text), &input)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (next < length && !ta_json_units(&out, (ta_bytes){input.units.data + 2 * next, 2 * (length - next)}))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (out.text.length <= 2 || !out.text.data) {
        uint8_t units[2] = {0};
        if (out.text.length) ta_copy(units, out.text.data, out.text.length);
        return ta_push_slot(state, ta_pack_value(TA_STRING, out.text.length ? (double)INT32_MIN + 1 + units[0] + ((uint32_t)units[1] << 8) : INT32_MIN));
    }
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = out.text;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

bool ta_regexp_leaf(ta_tinyscript_executor *state, uint32_t intrinsic)
{
    switch (intrinsic) {
        case TA_INTRINSIC_REGEXP_COMPOSE: {
            ta_binary64 parts = ta_pop_slot(state), text = *ta_peek(state, 0);
            if (!ta_push_slot(state, parts) || !ta_regexp_compose(state, text, parts)) return false;
            ta_binary64 result = ta_pop_slot(state);
            ta_drop(state, 2);
            return ta_push_slot(state, result);
        }
        case TA_INTRINSIC_REGEXP_SUBSTRING: case TA_INTRINSIC_REGEXP_CODE_UNIT: {
            /* A string's code units from start to end (clamped), or its unit at index (-1 past its
             * ends): String.prototype's slice and charCodeAt, which a program cannot replace here. */
            bool substring = intrinsic == TA_INTRINSIC_REGEXP_SUBSTRING;
            ta_binary64 end = substring ? ta_pop_slot(state) : ta_pack_value(TA_VOID, 0), start = ta_pop_slot(state);
            ta_binary64 text = *ta_peek(state, 0);
            ta_string_view view;
            if (ta_tag_kind(text.bits) != TA_STRING || ta_tag_kind(start.bits) != TA_NUMBER ||
                !ta_string_view_at(state, ta_unpack_scalar(text), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            double length = (double)(view.units.length / 2), first = start.number;
            if (!substring) {
                ta_drop(state, 1);
                if (!(first >= 0 && first < length)) return ta_push_slot(state, ta_pack_value(TA_NUMBER, -1));
                size_t at = 2 * (size_t)first;
                return ta_push_slot(state, ta_pack_value(TA_NUMBER, view.units.data[at] | view.units.data[at + 1] << 8));
            }
            double last = ta_tag_kind(end.bits) == TA_NUMBER ? end.number : length;
            first = !(first > 0) ? 0 : first > length ? length : first;
            last = !(last > 0) ? 0 : last > length ? length : last;
            if (!ta_regexp_substring(state, &(ta_regexp_range){ta_unpack_scalar(text), (uint32_t)first, (uint32_t)last})) return false;
            ta_binary64 result = ta_pop_slot(state);
            ta_drop(state, 1);
            return ta_push_slot(state, result);
        }
        case TA_INTRINSIC_REGEXP_ORIGINAL: {
            /* A RegExp's [[OriginalSource]] (which 0) or [[OriginalFlags]] (1); undefined for any other value. */
            ta_binary64 which = ta_pop_slot(state), value = ta_pop_slot(state);
            uint32_t descriptor = ta_regexp_descriptor(state, value);
            if (!descriptor) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            return ta_push_slot(state, (ta_binary64){.bits = ta_regexp_fact(state, descriptor,
                which.number == 0 ? TA_REGEXP_FACT_SOURCE : TA_REGEXP_FACT_FLAGS)});
        }
        case TA_INTRINSIC_REGEXP_STRING_ITERATOR: {
            /* CreateRegExpStringIterator(matcher, S, global, fullUnicode) (22.2.9.1), the last two as bits. */
            ta_binary64 bits = ta_pop_slot(state), text = ta_pop_slot(state), matcher = *ta_peek(state, 0);
            uint32_t word = ta_tag_kind(bits.bits) == TA_NUMBER ? (uint32_t)bits.number : 0;
            if (ta_tag_kind(text.bits) != TA_STRING || !ta_regexp_string_iterator(state, &(ta_regexp_iteration){matcher,
                    ta_unpack_scalar(text), (word & TA_REGEXP_STRING_GLOBAL) != 0, (word & TA_REGEXP_STRING_UNICODE) != 0})) return false;
            ta_binary64 result = ta_pop_slot(state);
            ta_drop(state, 1);
            return ta_push_slot(state, result);
        }
        case TA_INTRINSIC_REGEXP_ITERATOR: {
            /* A RegExp String Iterator's state: op 0 answers [matcher, S, bits], or undefined once it
             * is done; op 1 marks it done; op 2 marks its next step its last. */
            ta_drop(state, 1); /* The third argument, unused. */
            ta_binary64 op = ta_pop_slot(state), it = *ta_peek(state, 0);
            const ta_object *object = ta_tag_kind(it.bits) == TA_ITERATOR ? ta_iterator_object(state, ta_unpack_scalar(it)) : NULL;
            ta_iterator *iterator = object ? object->value.iterator : NULL;
            if (!iterator || iterator->source != TA_REGEXPSTRING || ta_tag_kind(op.bits) != TA_NUMBER)
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_drop(state, 1);
            if (op.number == 1) {
                iterator->done = true;
                iterator->current = ta_tag_prefix(TA_VOID);
                return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            }
            if (op.number == 2) {
                iterator->table.hint |= TA_REGEXP_STRING_LAST;
                return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            }
            if (iterator->done) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            ta_binary64 array = ta_pack_value(TA_ARRAY, ta_pop(state));
            const ta_binary64 values[3] = {{.bits = iterator->index}, ta_pack_value(TA_STRING, iterator->receiver),
                ta_pack_value(TA_NUMBER, iterator->table.hint)};
            if (!ta_push_slot(state, array)) return false;
            for (uint32_t index = 0; index < 3; ++index) {
                if (!ta_push_slot(state, array) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) ||
                    !ta_push_slot(state, values[index]) || !ta_define_array_result(state)) return false;
                ta_drop(state, 1);
            }
            return true;
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}
