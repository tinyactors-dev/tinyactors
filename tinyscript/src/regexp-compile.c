/* The regular expression compiler (ECMA-262, 22.2.1 and Annex B.1.2): a pattern to bytecode for the VM
 * in regexp-vm.c. A first pass counts the capturing groups and collects their names; the second emits
 * code in one loop over the pattern, with the open groups on an explicit stack in scratch memory. */
#include "regexp.h"

enum { TA_REGEXP_LIMIT_GROUPS = 65535, TA_REGEXP_LIMIT_REGISTERS = 60000 };

static const char ta_flag_letters[TA_REGEXP_FLAG_COUNT] = {'d', 'g', 'i', 'm', 's', 'u', 'v', 'y'};

bool ta_regexp_parse_flags(ta_bytes units, uint32_t *flags)
{
    uint32_t set = 0;
    for (size_t index = 0; index + 1 < units.length; index += 2) {
        uint32_t unit = ta_regexp_u16(units.data + index), bit = 0;
        for (uint32_t letter = 0; letter < TA_REGEXP_FLAG_COUNT; ++letter)
            if (unit == (uint32_t)ta_flag_letters[letter]) bit = 1u << letter;
        if (!bit || (set & bit)) return false;
        set |= bit;
    }
    if ((set & TA_REGEXP_UNICODE) && (set & TA_REGEXP_UNICODE_SETS)) return false;
    *flags = set;
    return true;
}

size_t ta_regexp_flags_text(uint32_t flags, char text[TA_REGEXP_FLAG_COUNT])
{
    size_t length = 0;
    for (uint32_t letter = 0; letter < TA_REGEXP_FLAG_COUNT; ++letter)
        if (flags & (1u << letter)) text[length++] = ta_flag_letters[letter];
    return length;
}

bool ta_regexp_line_terminator(uint32_t point)
{
    return point == '\n' || point == '\r' || point == 0x2028 || point == 0x2029;
}

bool ta_regexp_word_character(uint32_t point, bool unicode_fold)
{
    if ((point >= 'a' && point <= 'z') || (point >= 'A' && point <= 'Z') || (point >= '0' && point <= '9') ||
        point == '_') return true;
    return unicode_fold && (point == 0x017F || point == 0x212A);
}

uint32_t ta_regexp_canonicalize(uint32_t point, bool unicode)
{
    if (point < 128) return unicode ? (point >= 'A' && point <= 'Z' ? point + 32 : point) :
        (point >= 'a' && point <= 'z' ? point - 32 : point);
    if (unicode) {
        /* The simple foldings (CaseFolding.txt status S) that no simple case mapping joins. */
        if (point == 0x1FD3) return 0x0390;
        if (point == 0x1FE3) return 0x03B0;
        if (point == 0xFB05) return 0xFB06;
        return ta_unicode_simple_case(ta_unicode_simple_case(point, true), false);
    }
    if (point > 0xFFFF || ta_unicode_special_case(point, true)) return point;
    uint32_t upper = ta_unicode_simple_case(point, true);
    return upper < 128 || upper > 0xFFFF ? point : upper;
}

/* ---- Range sets: sorted, disjoint, inclusive pairs of u32 in scratch memory. ---- */

typedef struct { uint32_t first, last; } ta_range;

typedef struct {
    ta_buffer *scratch;
    size_t start;   /* Byte offset of the first range. */
    size_t count;
} ta_range_set;

static ta_range *ta_pattern_ranges(const ta_range_set *set)
{
    return (ta_range *)(void *)(set->scratch->data + set->start);
}

/* Ranges are appended only to the set on top of the scratch stack. */
static bool ta_pattern_range_add(ta_range_set *set, uint32_t first, uint32_t last)
{
    ta_buffer *scratch = set->scratch;
    if (scratch->length != set->start + set->count * sizeof(ta_range) ||
        scratch->capacity - scratch->length < sizeof(ta_range)) return false;
    ta_range range = {first, last};
    ta_copy(scratch->data + scratch->length, &range, sizeof range);
    scratch->length += sizeof range;
    ++set->count;
    return true;
}

static bool ta_pattern_range_less(ta_range left, ta_range right)
{
    return left.first < right.first || (left.first == right.first && left.last < right.last);
}

static void ta_pattern_range_sift(ta_range *ranges, size_t root, size_t end)
{
    for (;;) {
        size_t child = 2 * root + 1;
        if (child >= end) return;
        if (child + 1 < end && ta_pattern_range_less(ranges[child], ranges[child + 1])) ++child;
        if (!ta_pattern_range_less(ranges[root], ranges[child])) return;
        ta_range swap = ranges[root];
        ranges[root] = ranges[child];
        ranges[child] = swap;
        root = child;
    }
}

/* Heap sort, then merge overlapping and adjacent ranges. */
static void ta_pattern_range_normalize(ta_range_set *set)
{
    ta_range *ranges = ta_pattern_ranges(set);
    size_t count = set->count;
    for (size_t root = count / 2; root > 0; --root) ta_pattern_range_sift(ranges, root - 1, count);
    for (size_t end = count; end > 1; --end) {
        ta_range swap = ranges[0];
        ranges[0] = ranges[end - 1];
        ranges[end - 1] = swap;
        ta_pattern_range_sift(ranges, 0, end - 1);
    }
    size_t kept = 0;
    for (size_t index = 0; index < count; ++index) {
        if (kept && (ranges[kept - 1].last == UINT32_MAX || ranges[index].first <= ranges[kept - 1].last + 1)) {
            if (ranges[index].last > ranges[kept - 1].last) ranges[kept - 1].last = ranges[index].last;
        } else ranges[kept++] = ranges[index];
    }
    set->count = kept;
    set->scratch->length = set->start + kept * sizeof(ta_range);
}

/* Replace the normalized set by its complement within [0, top], in place: the gap before range i is
 * written at an index no greater than i, after range i is read. */
static bool ta_pattern_range_complement(ta_range_set *set, uint32_t top)
{
    if (set->scratch->capacity - set->scratch->length < sizeof(ta_range)) return false;
    ta_range *ranges = ta_pattern_ranges(set);
    size_t written = 0;
    uint64_t next = 0;
    for (size_t index = 0; index < set->count; ++index) {
        ta_range current = ranges[index];
        if (current.first > top) break;
        if (current.first > next) ranges[written++] = (ta_range){(uint32_t)next, current.first - 1};
        next = (uint64_t)current.last + 1;
    }
    if (next <= top) ranges[written++] = (ta_range){(uint32_t)next, top};
    set->count = written;
    set->scratch->length = set->start + written * sizeof(ta_range);
    return true;
}

/* Fold a set under i. ADD: add the canonical value of every cased member, so a point matches when its
 * own canonical value is in the set (u and legacy mode, d-regexp-engine). MAP (v mode): replace each
 * member by its canonical value, as MaybeSimpleCaseFolding does. DROP: keep only the members that are
 * their own canonical value, for a complement taken among canonical values. */
typedef enum { TA_FOLD_ADD, TA_FOLD_MAP, TA_FOLD_DROP } ta_fold_mode;

static bool ta_pattern_range_fold(ta_range_set *set, bool unicode, ta_fold_mode mode)
{
    size_t bounds_count;
    const uint32_t *bounds = ta_unicode_cased_bounds(&bounds_count);
    size_t original = set->count;
    bool strict = mode != TA_FOLD_ADD;
    ta_range_set result = {set->scratch, set->scratch->length, 0};
    for (size_t index = 0; index < original; ++index) {
        ta_range range = ta_pattern_ranges(set)[index];
        uint32_t cursor = range.first; /* Points before cursor are done. */
        for (size_t bound = 0; bound + 1 < bounds_count; bound += 2) {
            uint32_t first = bounds[bound], last = bounds[bound + 1] - 1;
            if (last < range.first) continue;
            if (first > range.last) break;
            if (first < range.first) first = range.first;
            if (last > range.last) last = range.last;
            if (strict && first > cursor && !ta_pattern_range_add(&result, cursor, first - 1)) return false;
            for (uint32_t point = first; point <= last; ++point) {
                uint32_t canonical = ta_regexp_canonicalize(point, unicode);
                if (mode == TA_FOLD_DROP ? canonical != point : mode == TA_FOLD_ADD && canonical == point) continue;
                if (!ta_pattern_range_add(&result, mode == TA_FOLD_DROP ? point : canonical, mode == TA_FOLD_DROP ? point : canonical)) return false;
            }
            cursor = last + 1;
            if (last == range.last) break;
        }
        if (strict && cursor <= range.last && cursor >= range.first && !ta_pattern_range_add(&result, cursor, range.last))
            return false;
    }
    if (strict) {
        ta_copy(set->scratch->data + set->start, ta_pattern_ranges(&result), result.count * sizeof(ta_range));
        set->count = result.count;
    } else set->count += result.count;
    set->scratch->length = set->start + set->count * sizeof(ta_range);
    ta_pattern_range_normalize(set);
    return true;
}

/* ---- The parser. ---- */

typedef enum { TA_GROUP_ROOT, TA_GROUP_CAPTURE, TA_GROUP_PLAIN, TA_GROUP_LOOK, TA_GROUP_MODIFIER } ta_group_kind;

typedef struct {
    uint32_t kind;
    uint32_t term_start;        /* Code offset of the group's first instruction. */
    uint32_t alternative_start; /* Code offset of the current alternative. */
    uint32_t pending;           /* Offset + 1 of the last GOTO to the group's end, chained. */
    uint32_t capture;
    uint32_t captures_before;
    uint32_t outer_flags;
    uint32_t look;
    bool outer_backward;
    uint32_t disjunction;       /* For duplicate names: the id of this group's disjunction. */
    uint32_t alternative;       /* And the index of the current alternative in it. */
} ta_group;

typedef struct {
    ta_bytes pattern;
    size_t position, length; /* In units. */
    uint32_t flags;          /* The flags in effect (modifiers change i, m and s). */
    bool unicode, sets, named, backward, failed;
    bool operand_strings;    /* Whether the last class operand may contain strings (MayContainStrings). */
    uint32_t captures;       /* Groups, group 0 included, from the first pass. */
    uint32_t next_capture;
    uint32_t registers;
    ta_buffer *code;
    ta_buffer *scratch;
    size_t names_start;      /* Offset of the name table in the program. */
    uint32_t name_count;
    const char *error;
    ta_regexp_status status;
} ta_parser;

static bool ta_pattern_fail(ta_parser *parser, const char *error)
{
    if (!parser->failed) {
        parser->failed = true;
        parser->error = error;
        parser->status = TA_REGEXP_SYNTAX;
    }
    return false;
}

static bool ta_pattern_short(ta_parser *parser)
{
    if (!parser->failed) {
        parser->failed = true;
        parser->error = "regular expression exceeds its workspace";
        parser->status = TA_REGEXP_SHORT;
    }
    return false;
}

static uint32_t ta_pattern_unit(const ta_parser *parser, size_t position)
{
    return position < parser->length ? ta_regexp_u16(parser->pattern.data + 2 * position) : UINT32_MAX;
}

/* The pattern's next character: a code point with u or v, else a unit. UINT32_MAX at the end. */
static uint32_t ta_pattern_peek(const ta_parser *parser, size_t *width)
{
    uint32_t unit = ta_pattern_unit(parser, parser->position);
    *width = 1;
    if (unit >= 0xD800 && unit <= 0xDBFF && parser->unicode) {
        uint32_t next = ta_pattern_unit(parser, parser->position + 1);
        if (next >= 0xDC00 && next <= 0xDFFF) {
            *width = 2;
            return 0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00);
        }
    }
    return unit;
}

static uint32_t ta_pattern_next(ta_parser *parser)
{
    size_t width;
    uint32_t point = ta_pattern_peek(parser, &width);
    if (point != UINT32_MAX) parser->position += width;
    return point;
}

static bool ta_pattern_take(ta_parser *parser, uint32_t expected)
{
    if (ta_pattern_unit(parser, parser->position) != expected) return false;
    ++parser->position;
    return true;
}

static uint32_t ta_pattern_hex_digit(uint32_t unit)
{
    if (unit >= '0' && unit <= '9') return unit - '0';
    if (unit >= 'a' && unit <= 'f') return unit - 'a' + 10;
    if (unit >= 'A' && unit <= 'F') return unit - 'A' + 10;
    return 16;
}

/* count hex digits at the position, or false (the position is left unchanged). */
static bool ta_pattern_hex(ta_parser *parser, uint32_t count, uint32_t *value)
{
    uint32_t result = 0;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t digit = ta_pattern_hex_digit(ta_pattern_unit(parser, parser->position + index));
        if (digit == 16) return false;
        result = result * 16 + digit;
    }
    parser->position += count;
    *value = result;
    return true;
}

/* \u after the u: RegExpUnicodeEscapeSequence. In unicode mode a lead and trail escape pair is one
 * code point and \u{...} is allowed. */
static bool ta_pattern_unicode_escape(ta_parser *parser, bool unicode, uint32_t *value)
{
    size_t saved = parser->position;
    if (unicode && ta_pattern_take(parser, '{')) {
        uint32_t result = 0, digits = 0, digit;
        while ((digit = ta_pattern_hex_digit(ta_pattern_unit(parser, parser->position))) != 16) {
            result = result * 16 + digit;
            if (result > 0x10FFFF) return ta_pattern_fail(parser, "code point out of range");
            ++parser->position;
            ++digits;
        }
        if (!digits || !ta_pattern_take(parser, '}')) return ta_pattern_fail(parser, "invalid Unicode escape");
        *value = result;
        return true;
    }
    if (!ta_pattern_hex(parser, 4, value)) {
        parser->position = saved;
        return unicode ? ta_pattern_fail(parser, "invalid Unicode escape") : false;
    }
    if (unicode && *value >= 0xD800 && *value <= 0xDBFF && ta_pattern_unit(parser, parser->position) == '\\' &&
        ta_pattern_unit(parser, parser->position + 1) == 'u') {
        size_t lead_end = parser->position;
        parser->position += 2;
        uint32_t trail;
        if (ta_pattern_hex(parser, 4, &trail) && trail >= 0xDC00 && trail <= 0xDFFF)
            *value = 0x10000 + ((*value - 0xD800) << 10) + (trail - 0xDC00);
        else parser->position = lead_end;
    }
    return true;
}

/* GroupName (22.2.1): '<' RegExpIdentifierName '>'. The name is written as UTF-16 units to out when
 * out is given. */
static bool ta_pattern_group_name(ta_parser *parser, ta_writer *out)
{
    if (!ta_pattern_take(parser, '<')) return ta_pattern_fail(parser, "invalid group name");
    bool first = true;
    for (;;) {
        uint32_t unit = ta_pattern_unit(parser, parser->position);
        if (unit == '>') { ++parser->position; break; }
        uint32_t point;
        if (unit == '\\') {
            ++parser->position;
            if (!ta_pattern_take(parser, 'u') || !ta_pattern_unicode_escape(parser, true, &point))
                return ta_pattern_fail(parser, "invalid group name");
        } else {
            if (unit == UINT32_MAX) return ta_pattern_fail(parser, "invalid group name");
            ++parser->position;
            point = unit;
            if (unit >= 0xD800 && unit <= 0xDBFF) {
                uint32_t next = ta_pattern_unit(parser, parser->position);
                if (next >= 0xDC00 && next <= 0xDFFF) {
                    ++parser->position;
                    point = 0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00);
                }
            }
        }
        bool valid = point == '$' || point == '_' || ta_unicode_identifier(point, true) ||
            (!first && (point == 0x200C || point == 0x200D || ta_unicode_identifier(point, false)));
        if (!valid) return ta_pattern_fail(parser, "invalid group name");
        first = false;
        if (out) {
            if (point > 0xFFFF) {
                uint32_t lead = 0xD800 + ((point - 0x10000) >> 10), trail = 0xDC00 + ((point - 0x10000) & 0x3FF);
                uint8_t units[4] = {(uint8_t)lead, (uint8_t)(lead >> 8), (uint8_t)trail, (uint8_t)(trail >> 8)};
                ta_write(out, (ta_bytes){units, 4});
            } else {
                uint8_t units[2] = {(uint8_t)point, (uint8_t)(point >> 8)};
                ta_write(out, (ta_bytes){units, 2});
            }
        }
    }
    if (first) return ta_pattern_fail(parser, "invalid group name");
    return true;
}

/* A name's entry in the program: u16 group, u16 units, the units. Returns the group of index's entry. */
uint32_t ta_regexp_name_at(const ta_regexp_program *program, uint32_t index, ta_bytes *units)
{
    const uint8_t *entry = program->name_table.data;
    for (uint32_t skip = 0; skip < index; ++skip) entry += 4 + 2 * ta_regexp_u16(entry + 2);
    *units = (ta_bytes){entry + 4, 2 * ta_regexp_u16(entry + 2)};
    return ta_regexp_u16(entry);
}

typedef struct { uint32_t disjunction, alternative; } ta_name_path_step;

/* Two groups of one name may both participate unless some disjunction holds them in different
 * alternatives. A group's path is the (disjunction, alternative) of each open group around it. */
typedef struct {
    size_t path_start; /* Byte offset in scratch of the steps, and their count. */
    uint32_t path_count;
    uint32_t name_offset; /* In the program. */
    uint32_t name_bytes;
} ta_name_record;

/* The first pass: count the capturing groups, write the name table and check duplicate names. The
 * open groups' (disjunction, alternative) steps are a stack in scratch, bounded by the pattern's length;
 * each name's record and a copy of its path follow it. */
static bool ta_pattern_scan(ta_parser *parser)
{
    ta_buffer *scratch = parser->scratch;
    size_t stack_start = scratch->length, stack_bytes = (parser->length + 1) * sizeof(ta_name_path_step);
    if (scratch->capacity - stack_start < stack_bytes) return ta_pattern_short(parser);
    scratch->length = stack_start + stack_bytes;
    size_t records_start = scratch->length;
    uint32_t depth = 0, disjunctions = 1, record_count = 0, class_depth = 0;
    ta_name_path_step *stack = (ta_name_path_step *)(void *)(scratch->data + stack_start);
    stack[0] = (ta_name_path_step){0, 0};
    ta_writer names = {parser->code, false, false};
    parser->captures = 1;
    parser->position = 0;
    while (parser->position < parser->length) {
        uint32_t unit = ta_pattern_unit(parser, parser->position++);
        if (unit == '\\') { ++parser->position; continue; }
        if (class_depth) {
            if (unit == ']') --class_depth;
            else if (unit == '[' && parser->sets) ++class_depth;
            continue;
        }
        if (unit == '[') { ++class_depth; continue; }
        if (unit == '|') { ++stack[depth].alternative; continue; }
        if (unit == ')') { if (depth) --depth; continue; }
        if (unit != '(') continue;
        stack[++depth] = (ta_name_path_step){disjunctions++, 0};
        if (ta_pattern_unit(parser, parser->position) != '?') {
            ++parser->captures;
            continue;
        }
        uint32_t after = ta_pattern_unit(parser, parser->position + 2);
        if (ta_pattern_unit(parser, parser->position + 1) != '<' || after == '=' || after == '!') continue;
        ++parser->position;
        uint32_t group = parser->captures++;
        size_t entry = parser->code->length;
        ta_write(&names, (ta_bytes){(const uint8_t[]){(uint8_t)group, (uint8_t)(group >> 8), 0, 0}, 4});
        if (!ta_pattern_group_name(parser, &names)) return false;
        if (names.failed) return ta_pattern_short(parser);
        uint32_t name_bytes = (uint32_t)(parser->code->length - entry - 4);
        parser->code->data[entry + 2] = (uint8_t)(name_bytes / 2);
        parser->code->data[entry + 3] = (uint8_t)((name_bytes / 2) >> 8);
        ta_bytes name = {parser->code->data + entry + 4, name_bytes};
        /* The path of the group is the stack below it: the group opened a disjunction of its own. */
        size_t cursor = records_start;
        for (uint32_t index = 0; index < record_count; ++index) {
            ta_name_record record;
            ta_copy(&record, scratch->data + cursor, sizeof record);
            cursor = record.path_start + record.path_count * sizeof(ta_name_path_step);
            if (!ta_equal(name, (ta_bytes){parser->code->data + record.name_offset + 4, record.name_bytes})) continue;
            const ta_name_path_step *path = (const ta_name_path_step *)(void *)(scratch->data + record.path_start);
            bool exclusive = false;
            for (uint32_t step = 0; step < record.path_count && step < depth; ++step) {
                if (path[step].disjunction != stack[step].disjunction) break;
                if (path[step].alternative != stack[step].alternative) { exclusive = true; break; }
            }
            if (!exclusive) return ta_pattern_fail(parser, "duplicate group name");
        }
        ta_name_record record = {cursor + sizeof(ta_name_record), depth, (uint32_t)entry, name_bytes};
        if (scratch->capacity - cursor < sizeof record + depth * sizeof(ta_name_path_step)) return ta_pattern_short(parser);
        ta_copy(scratch->data + cursor, &record, sizeof record);
        ta_copy(scratch->data + record.path_start, stack, depth * sizeof(ta_name_path_step));
        scratch->length = record.path_start + depth * sizeof(ta_name_path_step);
        ++record_count;
        parser->named = true;
        ++parser->name_count;
        if (parser->captures > TA_REGEXP_LIMIT_GROUPS) return ta_pattern_fail(parser, "too many groups");
    }
    if (parser->captures > TA_REGEXP_LIMIT_GROUPS) return ta_pattern_fail(parser, "too many groups");
    return true;
}

/* ---- Code emission. ---- */

static void ta_pattern_emit(ta_parser *parser, const uint8_t *bytes, size_t length)
{
    ta_writer writer = {parser->code, false, false};
    ta_write(&writer, (ta_bytes){bytes, length});
    if (writer.failed) ta_pattern_short(parser);
}

static void ta_pattern_emit_u8(ta_parser *parser, uint32_t value)
{
    uint8_t byte = (uint8_t)value;
    ta_pattern_emit(parser, &byte, 1);
}

static void ta_pattern_emit_u16(ta_parser *parser, uint32_t value)
{
    uint8_t bytes[2] = {(uint8_t)value, (uint8_t)(value >> 8)};
    ta_pattern_emit(parser, bytes, 2);
}

static void ta_pattern_emit_u32(ta_parser *parser, uint32_t value)
{
    uint8_t bytes[4] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
    ta_pattern_emit(parser, bytes, 4);
}

static void ta_pattern_put_u32(ta_parser *parser, size_t offset, uint32_t value)
{
    uint8_t *at = parser->code->data + offset;
    at[0] = (uint8_t)value; at[1] = (uint8_t)(value >> 8); at[2] = (uint8_t)(value >> 16); at[3] = (uint8_t)(value >> 24);
}

static size_t ta_pattern_here(const ta_parser *parser)
{
    return parser->code->length;
}

/* Open a gap of length bytes at offset. */
static bool ta_pattern_insert(ta_parser *parser, size_t offset, size_t length)
{
    ta_buffer *code = parser->code;
    if (parser->failed) return false;
    if (code->capacity - code->length < length) return ta_pattern_short(parser);
    for (size_t index = code->length; index > offset; --index) code->data[index - 1 + length] = code->data[index - 1];
    code->length += length;
    return true;
}

static void ta_pattern_reverse(uint8_t *bytes, size_t length)
{
    for (size_t left = 0, right = length; left + 1 < right; ++left, --right) {
        uint8_t swap = bytes[left]; bytes[left] = bytes[right - 1]; bytes[right - 1] = swap;
    }
}

/* Move [middle, end) in front of [first, middle). */
static void ta_pattern_rotate(ta_parser *parser, size_t first, size_t middle)
{
    uint8_t *data = parser->code->data;
    size_t end = parser->code->length;
    if (first == middle || middle == end) return;
    ta_pattern_reverse(data + first, middle - first);
    ta_pattern_reverse(data + middle, end - middle);
    ta_pattern_reverse(data + first, end - first);
}

static uint8_t ta_pattern_direction(const ta_parser *parser, uint32_t opcode)
{
    return (uint8_t)(opcode | (parser->backward ? TA_REGEXP_BACKWARD : 0));
}

static void ta_pattern_emit_char(ta_parser *parser, uint32_t point)
{
    bool letter = (point >= 'a' && point <= 'z') || (point >= 'A' && point <= 'Z');
    if ((parser->flags & TA_REGEXP_IGNORE_CASE) && (letter || point >= 128)) {
        ta_pattern_emit_u8(parser, ta_pattern_direction(parser, TA_REGEXP_OP_CHAR_FOLD));
        ta_pattern_emit_u32(parser, ta_regexp_canonicalize(point, parser->unicode));
        return;
    }
    ta_pattern_emit_u8(parser, ta_pattern_direction(parser, TA_REGEXP_OP_CHAR));
    ta_pattern_emit_u32(parser, point);
}

/* Emit a set as a class instruction, folding it under i. The set is on top of scratch and is
 * released. */
static void ta_pattern_emit_set(ta_parser *parser, ta_range_set *set, bool invert)
{
    bool fold = (parser->flags & TA_REGEXP_IGNORE_CASE) != 0;
    if (fold && !ta_pattern_range_fold(set, parser->unicode, TA_FOLD_ADD)) ta_pattern_short(parser);
    ta_pattern_emit_u8(parser, ta_pattern_direction(parser, fold ? TA_REGEXP_OP_CLASS_FOLD : TA_REGEXP_OP_CLASS));
    ta_pattern_emit_u8(parser, invert);
    ta_pattern_emit_u32(parser, (uint32_t)set->count);
    for (size_t index = 0; index < set->count && !parser->failed; ++index) {
        ta_range range = ta_pattern_ranges(set)[index];
        ta_pattern_emit_u32(parser, range.first);
        ta_pattern_emit_u32(parser, range.last);
    }
    parser->scratch->length = set->start;
}

static bool ta_pattern_set_begin(ta_parser *parser, ta_range_set *set)
{
    *set = (ta_range_set){parser->scratch, parser->scratch->length, 0};
    return true;
}

static bool ta_pattern_add(ta_parser *parser, ta_range_set *set, ta_range range)
{
    return ta_pattern_range_add(set, range.first, range.last) || ta_pattern_short(parser);
}

static const ta_range ta_space_ranges[] = {
    {9, 13}, {32, 32}, {160, 160}, {0x1680, 0x1680}, {0x2000, 0x200A}, {0x2028, 0x2029},
    {0x202F, 0x202F}, {0x205F, 0x205F}, {0x3000, 0x3000}, {0xFEFF, 0xFEFF},
};

/* CharacterClassEscape d, D, s, S, w, W into the set (22.2.2.9). */
static bool ta_pattern_class_escape(ta_parser *parser, ta_range_set *set, uint32_t letter)
{
    uint32_t top = parser->unicode ? 0x10FFFF : 0xFFFF;
    ta_range_set part;
    ta_pattern_set_begin(parser, &part);
    uint32_t lower = letter | 0x20;
    if (lower == 'd') ta_pattern_add(parser, &part, (ta_range){'0', '9'});
    else if (lower == 's') {
        for (size_t index = 0; index < sizeof ta_space_ranges / sizeof *ta_space_ranges; ++index)
            ta_pattern_add(parser, &part, ta_space_ranges[index]);
    } else {
        ta_pattern_add(parser, &part, (ta_range){'0', '9'});
        ta_pattern_add(parser, &part, (ta_range){'A', 'Z'});
        ta_pattern_add(parser, &part, (ta_range){'_', '_'});
        ta_pattern_add(parser, &part, (ta_range){'a', 'z'});
        if (parser->unicode && (parser->flags & TA_REGEXP_IGNORE_CASE)) {
            ta_pattern_add(parser, &part, (ta_range){0x017F, 0x017F});
            ta_pattern_add(parser, &part, (ta_range){0x212A, 0x212A});
        }
    }
    if (parser->failed) return false;
    ta_pattern_range_normalize(&part);
    if (letter != lower && !ta_pattern_range_complement(&part, top)) return ta_pattern_short(parser);
    /* The part sits just above the set: merge it in. */
    set->count += part.count;
    return true;
}

/* ---- Unicode property escapes (22.2.2.9, UnicodeMatchProperty and UnicodeMatchPropertyValue). ---- */

/* A property, a General_Category value or a Script value, from the Unicode character database
 * (grammar/unicode.xml): its names, each ended by a NUL, an empty one last; its code points as
 * count bounds (inclusive starts and exclusive ends) from start in ta_ucd_property_bounds; and a
 * script's Script_Extensions the same way. */
typedef struct {
    const char *names;
    uint8_t kind;
    uint32_t start, count, extensions, extension_count;
} ta_ucd_property;
enum { TA_UCD_BINARY, TA_UCD_CATEGORY, TA_UCD_SCRIPT };
/* A property of strings but RGI_Emoji (table "Binary Unicode properties of strings", v only), from
 * emoji-sequences.txt and emoji-zwj-sequences.txt: its name; its single code points as bound_count
 * bounds from bounds in ta_ucd_string_bytes; and its sequence_count sequences from sequences there. */
typedef struct {
    const char *name;
    uint32_t bounds, bound_count, sequences, sequence_count;
} ta_ucd_string_property;
#define TA_UNICODE_PROPERTIES
#include "unicode.inc"
/* And the identifier classes (ta_ucd_id_start, ta_ucd_id_continue), searchable as the properties
 * above are not. */
#undef TA_UNICODE_PROPERTIES
#include "unicode.inc"

enum { TA_ID_START = 1, TA_ID_CONTINUE, TA_OTHER };

static bool ta_in_unicode_property(const uint32_t *bounds, size_t count, uint32_t point)
{
    size_t low = 0;
    while (low < count) {
        size_t mid = low + (count - low) / 2;
        if (bounds[mid] <= point) low = mid + 1;
        else count = mid;
    }
    return low % 2 != 0;
}

static uint8_t ta_identifier_class(uint32_t point)
{
    if (point < 0x80) {
        if ((point >= 'a' && point <= 'z') || (point >= 'A' && point <= 'Z') ||
            point == '_' || point == '$') return TA_ID_START;
        return point >= '0' && point <= '9' ? TA_ID_CONTINUE : TA_OTHER;
    }
    if (ta_in_unicode_property(ta_ucd_id_start, sizeof ta_ucd_id_start / sizeof(uint32_t), point))
        return TA_ID_START;
    if (ta_in_unicode_property(ta_ucd_id_continue, sizeof ta_ucd_id_continue / sizeof(uint32_t), point))
        return TA_ID_CONTINUE;
    return TA_OTHER;
}

/* ID_Start, or with start false ID_Start or ID_Continue: for the group names of regular expressions
 * and for the identifiers the compiler checks (source.c). */
bool ta_unicode_identifier(uint32_t point, bool start)
{
    uint8_t kind = ta_identifier_class(point);
    return kind == TA_ID_START || (!start && kind == TA_ID_CONTINUE);
}

enum { TA_STRING_PROPERTIES = sizeof ta_ucd_string_properties / sizeof *ta_ucd_string_properties };

/* The entries of ta_ucd_string_properties a property of strings unites: RGI_Emoji is all of them. */
typedef struct { uint32_t first, end; } ta_string_group;

/* The sequences of a property of strings, one at a time. */
typedef struct {
    ta_string_group group;
    uint32_t property, left, length;
    ta_input at;
    uint32_t points[TA_UCD_SEQUENCE_MAX];
} ta_sequence_cursor;

/* The string properties' bytes, read from offset. */
static ta_input ta_ucd_strings_at(uint32_t offset)
{
    return (ta_input){{ta_ucd_string_bytes, sizeof ta_ucd_string_bytes}, offset, false};
}

static void ta_sequence_begin(ta_sequence_cursor *cursor, ta_string_group group)
{
    const ta_ucd_string_property *first = &ta_ucd_string_properties[group.first];
    *cursor = (ta_sequence_cursor){.group = group, .property = group.first, .left = first->sequence_count,
                                   .at = ta_ucd_strings_at(first->sequences)};
}

/* The next sequence into points and length; false after the last. */
static bool ta_sequence_next(ta_sequence_cursor *cursor)
{
    while (!cursor->left) {
        if (++cursor->property >= cursor->group.end) return false;
        const ta_ucd_string_property *next = &ta_ucd_string_properties[cursor->property];
        cursor->left = next->sequence_count;
        cursor->at = ta_ucd_strings_at(next->sequences);
    }
    uint32_t shared = ta_byte(&cursor->at), rest = ta_byte(&cursor->at);
    for (uint32_t index = 0; index < rest; ++index) cursor->points[shared + index] = ta_unsigned(&cursor->at);
    cursor->length = shared + rest;
    --cursor->left;
    return true;
}

/* A name or a value in the pattern: its first unit and its length. */
typedef struct { size_t start, length; } ta_pattern_word;

static bool ta_pattern_word_is(const ta_parser *parser, ta_pattern_word word, const char *name)
{
    size_t index = 0;
    for (; name[index]; ++index)
        if (index >= word.length || ta_pattern_unit(parser, word.start + index) != (uint8_t)name[index]) return false;
    return index == word.length;
}

/* A property of strings by its name: the entries it unites. */
static bool ta_pattern_string_group(const ta_parser *parser, ta_pattern_word word, ta_string_group *group)
{
    if (ta_pattern_word_is(parser, word, "RGI_Emoji")) {
        *group = (ta_string_group){0, TA_STRING_PROPERTIES};
        return true;
    }
    for (uint32_t index = 0; index < TA_STRING_PROPERTIES; ++index)
        if (ta_pattern_word_is(parser, word, ta_ucd_string_properties[index].name)) {
            *group = (ta_string_group){index, index + 1};
            return true;
        }
    return false;
}

static const ta_ucd_property *ta_pattern_property_find(const ta_parser *parser, ta_pattern_word word, uint8_t kind)
{
    for (size_t entry = 0; entry < sizeof ta_ucd_properties / sizeof *ta_ucd_properties; ++entry) {
        if (ta_ucd_properties[entry].kind != kind) continue;
        for (const char *name = ta_ucd_properties[entry].names; *name;) {
            if (ta_pattern_word_is(parser, word, name)) return &ta_ucd_properties[entry];
            while (*name) ++name;
            ++name;
        }
    }
    return NULL;
}

/* UnicodePropertyValueCharacters: letters, digits and _. */
static ta_pattern_word ta_pattern_word_read(ta_parser *parser)
{
    ta_pattern_word word = {parser->position, 0};
    for (;;) {
        uint32_t unit = ta_pattern_unit(parser, parser->position);
        if (!((unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z') || (unit >= '0' && unit <= '9') || unit == '_'))
            return word;
        ++parser->position;
        ++word.length;
    }
}

/* A set's count bounds as LEB128 differences, from first in bytes. */
typedef struct { ta_bytes bytes; uint32_t first, count; } ta_encoded_bounds;

/* The set's bounds, decoded from their LEB128 differences, as ranges added to part. */
static void ta_pattern_property_ranges(ta_parser *parser, ta_range_set *part, ta_encoded_bounds encoded)
{
    ta_input at = {encoded.bytes, encoded.first, false};
    uint32_t bound = 0, first = 0;
    for (uint32_t index = 0; index < encoded.count; ++index) {
        bound += ta_unsigned(&at);
        if (index % 2 == 0) first = bound;
        else ta_pattern_add(parser, part, (ta_range){first, bound - 1});
    }
}

/* \p{...} or \P{...} after its letter (CharacterClassEscape :: p{ UnicodePropertyValueExpression }):
 * the property's code points, or for \P their complement, added to set. */
static bool ta_pattern_property(ta_parser *parser, ta_range_set *set, bool negated)
{
    if (!ta_pattern_take(parser, '{')) return ta_pattern_fail(parser, "invalid property name");
    ta_pattern_word name = ta_pattern_word_read(parser), value = {0, 0};
    bool valued = ta_pattern_take(parser, '=');
    if (valued) value = ta_pattern_word_read(parser);
    if (!ta_pattern_take(parser, '}') || !name.length || (valued && !value.length))
        return ta_pattern_fail(parser, "invalid property name");
    const ta_ucd_property *property = NULL;
    bool extensions = false;
    if (valued) {
        if (ta_pattern_word_is(parser, name, "General_Category") || ta_pattern_word_is(parser, name, "gc"))
            property = ta_pattern_property_find(parser, value, TA_UCD_CATEGORY);
        else if (ta_pattern_word_is(parser, name, "Script") || ta_pattern_word_is(parser, name, "sc"))
            property = ta_pattern_property_find(parser, value, TA_UCD_SCRIPT);
        else if (ta_pattern_word_is(parser, name, "Script_Extensions") || ta_pattern_word_is(parser, name, "scx")) {
            property = ta_pattern_property_find(parser, value, TA_UCD_SCRIPT);
            extensions = true;
        }
    } else {
        property = ta_pattern_property_find(parser, name, TA_UCD_CATEGORY);
        if (!property) property = ta_pattern_property_find(parser, name, TA_UCD_BINARY);
        ta_string_group group;
        if (!property && parser->sets && ta_pattern_string_group(parser, name, &group)) {
            if (negated) return ta_pattern_fail(parser, "a property of strings cannot be negated");
            /* Its single code points join the set; its sequences are the class's strings
             * (ta_pattern_emit_strings). */
            ta_range_set part;
            ta_pattern_set_begin(parser, &part);
            for (uint32_t index = group.first; index < group.end; ++index)
                ta_pattern_property_ranges(parser, &part, (ta_encoded_bounds){{ta_ucd_string_bytes, sizeof ta_ucd_string_bytes},
                    ta_ucd_string_properties[index].bounds, ta_ucd_string_properties[index].bound_count});
            if (parser->failed) return false;
            ta_pattern_range_normalize(&part);
            set->count += part.count;
            parser->operand_strings = true;
            return true;
        }
    }
    if (!property) return ta_pattern_fail(parser, "invalid property name");
    ta_range_set part;
    ta_pattern_set_begin(parser, &part);
    ta_encoded_bounds encoded = extensions ? (ta_encoded_bounds){{ta_ucd_property_bounds, sizeof ta_ucd_property_bounds}, property->extensions, property->extension_count} :
                                             (ta_encoded_bounds){{ta_ucd_property_bounds, sizeof ta_ucd_property_bounds}, property->start, property->count};
    ta_pattern_property_ranges(parser, &part, encoded);
    if (parser->failed) return false;
    ta_pattern_range_normalize(&part);
    if (negated && !ta_pattern_range_complement(&part, 0x10FFFF)) return ta_pattern_short(parser);
    /* The part sits just above the set: merge it in. */
    set->count += part.count;
    return true;
}

typedef enum { TA_ESCAPE_CHAR, TA_ESCAPE_CLASS, TA_ESCAPE_DONE } ta_escape_kind;

/* CharacterEscape (and Annex B's), after the backslash, shared by atoms and classes. Sets *point. */
static bool ta_pattern_character_escape(ta_parser *parser, bool in_class, uint32_t *point)
{
    size_t width;
    uint32_t letter = ta_pattern_peek(parser, &width);
    if (letter == UINT32_MAX) return ta_pattern_fail(parser, "\\ at end of pattern");
    parser->position += width;
    switch (letter) {
        case 'f': *point = '\f'; return true;
        case 'n': *point = '\n'; return true;
        case 'r': *point = '\r'; return true;
        case 't': *point = '\t'; return true;
        case 'v': *point = '\v'; return true;
        case 'c': {
            uint32_t control = ta_pattern_unit(parser, parser->position);
            bool letter_control = (control >= 'a' && control <= 'z') || (control >= 'A' && control <= 'Z');
            if (letter_control || (in_class && !parser->unicode && ((control >= '0' && control <= '9') || control == '_'))) {
                ++parser->position;
                *point = control % 32;
                return true;
            }
            if (parser->unicode) return ta_pattern_fail(parser, "invalid control escape");
            /* Annex B: the backslash is itself, and c follows. */
            parser->position -= 1;
            *point = '\\';
            return true;
        }
        case '0':
            if (!(ta_pattern_unit(parser, parser->position) >= '0' && ta_pattern_unit(parser, parser->position) <= '9')) { *point = 0; return true; }
            if (parser->unicode) return ta_pattern_fail(parser, "invalid decimal escape");
            break;
        case 'x': {
            uint32_t value;
            if (ta_pattern_hex(parser, 2, &value)) { *point = value; return true; }
            if (parser->unicode) return ta_pattern_fail(parser, "invalid hexadecimal escape");
            *point = 'x';
            return true;
        }
        case 'u': {
            uint32_t value;
            if (ta_pattern_unicode_escape(parser, parser->unicode, &value)) { *point = value; return true; }
            if (parser->failed) return false;
            *point = 'u';
            return true;
        }
        default: break;
    }
    if (letter >= '0' && letter <= '7' && !parser->unicode) {
        /* Annex B LegacyOctalEscapeSequence. */
        uint32_t value = letter - '0';
        uint32_t next = ta_pattern_unit(parser, parser->position);
        if (next >= '0' && next <= '7') {
            value = value * 8 + (next - '0');
            ++parser->position;
            next = ta_pattern_unit(parser, parser->position);
            if (letter <= '3' && next >= '0' && next <= '7') {
                value = value * 8 + (next - '0');
                ++parser->position;
            }
        }
        *point = value;
        return true;
    }
    if (parser->unicode) {
        bool syntax = letter == '^' || letter == '$' || letter == '\\' || letter == '.' || letter == '*' ||
            letter == '+' || letter == '?' || letter == '(' || letter == ')' || letter == '[' || letter == ']' ||
            letter == '{' || letter == '}' || letter == '|' || letter == '/';
        if (syntax || (in_class && letter == '-')) { *point = letter; return true; }
        if (parser->sets && in_class) {
            bool punctuator = letter == '&' || letter == '-' || letter == '!' || letter == '#' || letter == '%' ||
                letter == ',' || letter == ':' || letter == ';' || letter == '<' || letter == '=' || letter == '>' ||
                letter == '@' || letter == '`' || letter == '~';
            if (punctuator) { *point = letter; return true; }
        }
        return ta_pattern_fail(parser, "invalid escape");
    }
    if (letter == 'k' && parser->named && !in_class) return ta_pattern_fail(parser, "invalid named reference");
    *point = letter;
    return true;
}

/* ---- Classes. ---- */

/* A ClassAtom: a character, or a class escape added to the set (*point is then UINT32_MAX). */
static bool ta_pattern_class_atom(ta_parser *parser, ta_range_set *set, uint32_t *point)
{
    uint32_t unit = ta_pattern_next(parser);
    if (unit != '\\') { *point = unit; return true; }
    uint32_t letter = ta_pattern_unit(parser, parser->position);
    if (letter == 'd' || letter == 'D' || letter == 's' || letter == 'S' || letter == 'w' || letter == 'W') {
        ++parser->position;
        *point = UINT32_MAX;
        return ta_pattern_class_escape(parser, set, letter);
    }
    if ((letter == 'p' || letter == 'P') && parser->unicode) {
        ++parser->position;
        *point = UINT32_MAX;
        return ta_pattern_property(parser, set, letter == 'P');
    }
    if (letter == 'b') { ++parser->position; *point = '\b'; return true; }
    if (letter == '-' && parser->unicode) { ++parser->position; *point = '-'; return true; }
    if (!parser->unicode && letter >= '1' && letter <= '9') {
        /* Annex B: a decimal escape in a class is an octal escape or the digit itself. */
        if (letter >= '8') { ++parser->position; *point = letter; return true; }
    }
    return ta_pattern_character_escape(parser, true, point);
}

/* A NonemptyClassRanges body after '[' (and '^'), up to and including ']'. */
static bool ta_pattern_class_ranges(ta_parser *parser, ta_range_set *set)
{
    for (;;) {
        uint32_t unit = ta_pattern_unit(parser, parser->position);
        if (unit == UINT32_MAX) return ta_pattern_fail(parser, "unterminated character class");
        if (unit == ']') { ++parser->position; break; }
        uint32_t first;
        if (!ta_pattern_class_atom(parser, set, &first)) return false;
        if (ta_pattern_unit(parser, parser->position) != '-' || ta_pattern_unit(parser, parser->position + 1) == ']' ||
            ta_pattern_unit(parser, parser->position + 1) == UINT32_MAX) {
            if (first != UINT32_MAX && !ta_pattern_add(parser, set, (ta_range){first, first})) return false;
            continue;
        }
        ++parser->position;
        uint32_t last;
        if (!ta_pattern_class_atom(parser, set, &last)) return false;
        if (first == UINT32_MAX || last == UINT32_MAX) {
            if (parser->unicode) return ta_pattern_fail(parser, "invalid character class range");
            /* Annex B: a range with a class escape is the escape, '-' and the other atom. */
            if (first != UINT32_MAX && !ta_pattern_add(parser, set, (ta_range){first, first})) return false;
            if (last != UINT32_MAX && !ta_pattern_add(parser, set, (ta_range){last, last})) return false;
            if (!ta_pattern_add(parser, set, (ta_range){'-', '-'})) return false;
            continue;
        }
        if (first > last) return ta_pattern_fail(parser, "range out of order in character class");
        if (!ta_pattern_add(parser, set, (ta_range){first, last})) return false;
    }
    ta_pattern_range_normalize(set);
    return true;
}

/* ---- v-mode classes (22.2.1, ClassSetExpression): unions, intersections and subtractions of nested
 * classes, with the open levels on a stack at the top of scratch growing down and their sets at the
 * bottom growing up. Strings (\q{...} of other than one character, properties of strings) leave
 * only MayContainStrings here: ta_pattern_emit_strings emits them. Under i every operand is mapped
 * to canonical values (MaybeSimpleCaseFolding) and a complement is taken among canonical values. ---- */

typedef enum { TA_SET_NONE, TA_SET_UNION, TA_SET_INTERSECTION, TA_SET_SUBTRACTION } ta_set_operator;

typedef struct {
    size_t start, count;  /* The accumulated set in scratch. */
    uint32_t operator, operands;
    bool invert, expecting, ranged;
    bool strings; /* MayContainStrings of what is accumulated. */
} ta_set_level;

/* Combine the operand (on top of scratch, just above the accumulated set) into it. */
static bool ta_pattern_set_combine(ta_parser *parser, ta_set_level *level, ta_range_set *operand)
{
    ta_range_set accumulated = {parser->scratch, level->start, level->count};
    if (!level->operands || level->operator == TA_SET_NONE || level->operator == TA_SET_UNION) {
        accumulated.count += operand->count;
        ta_pattern_range_normalize(&accumulated);
        level->count = accumulated.count;
        return true;
    }
    ta_range_set result = {parser->scratch, parser->scratch->length, 0};
    for (size_t left_index = 0; left_index < accumulated.count; ++left_index) {
        ta_range piece = ta_pattern_ranges(&accumulated)[left_index];
        if (level->operator == TA_SET_INTERSECTION) {
            for (size_t index = 0; index < operand->count; ++index) {
                ta_range other = ta_pattern_ranges(operand)[index];
                uint32_t first = piece.first > other.first ? piece.first : other.first;
                uint32_t last = piece.last < other.last ? piece.last : other.last;
                if (first <= last && !ta_pattern_add(parser, &result, (ta_range){first, last})) return false;
            }
            continue;
        }
        uint64_t cursor = piece.first;
        for (size_t index = 0; index < operand->count && cursor <= piece.last; ++index) {
            ta_range other = ta_pattern_ranges(operand)[index];
            if (other.last < cursor) continue;
            if (other.first > piece.last) break;
            if (other.first > cursor && !ta_pattern_add(parser, &result, (ta_range){(uint32_t)cursor, other.first - 1})) return false;
            cursor = (uint64_t)other.last + 1;
        }
        if (cursor <= piece.last && !ta_pattern_add(parser, &result, (ta_range){(uint32_t)cursor, piece.last})) return false;
    }
    for (size_t index = 0; index < result.count; ++index) ta_pattern_ranges(&accumulated)[index] = ta_pattern_ranges(&result)[index];
    level->count = result.count;
    parser->scratch->length = level->start + result.count * sizeof(ta_range);
    return true;
}

static bool ta_pattern_set_character(ta_parser *parser, uint32_t *point)
{
    size_t width;
    uint32_t unit = ta_pattern_peek(parser, &width);
    if (unit == '\\') {
        ++parser->position;
        if (ta_pattern_take(parser, 'b')) { *point = '\b'; return true; }
        return ta_pattern_character_escape(parser, true, point);
    }
    /* ClassSetSyntaxCharacter and the reserved double punctuators are not characters. */
    if (unit == '(' || unit == ')' || unit == '[' || unit == ']' || unit == '{' || unit == '}' || unit == '/' ||
        unit == '-' || unit == '|' || unit == UINT32_MAX) return ta_pattern_fail(parser, "invalid set character");
    uint32_t next = ta_pattern_unit(parser, parser->position + 1);
    if (next == unit && (unit == '&' || unit == '!' || unit == '#' || unit == '$' || unit == '%' || unit == '*' ||
        unit == '+' || unit == ',' || unit == '.' || unit == ':' || unit == ';' || unit == '<' || unit == '=' ||
        unit == '>' || unit == '?' || unit == '@' || unit == '^' || unit == '`' || unit == '~'))
        return ta_pattern_fail(parser, "reserved double punctuator");
    parser->position += width;
    *point = unit;
    return true;
}

static bool ta_pattern_is_class_escape_letter(uint32_t letter)
{
    return letter == 'd' || letter == 'D' || letter == 's' || letter == 'S' || letter == 'w' || letter == 'W';
}

/* One operand that is not a nested class: a class escape, \q{...}, a character or a range. */
static bool ta_pattern_set_operand(ta_parser *parser, ta_set_level *level, ta_range_set *operand)
{
    uint32_t unit = ta_pattern_unit(parser, parser->position), letter = ta_pattern_unit(parser, parser->position + 1);
    if (unit == '\\' && ta_pattern_is_class_escape_letter(letter)) {
        parser->position += 2;
        return ta_pattern_class_escape(parser, operand, letter);
    }
    if (unit == '\\' && (letter == 'p' || letter == 'P')) {
        parser->position += 2;
        return ta_pattern_property(parser, operand, letter == 'P');
    }
    if (unit == '\\' && letter == 'q') {
        parser->position += 2;
        if (!ta_pattern_take(parser, '{')) return ta_pattern_fail(parser, "invalid \\q escape");
        for (;;) {
            /* A ClassString of one character is a range; any other, the empty one too, is a string
             * (ta_pattern_emit_strings). */
            uint32_t point = 0, count = 0;
            for (uint32_t character = ta_pattern_unit(parser, parser->position); character != '|' && character != '}';
                 character = ta_pattern_unit(parser, parser->position)) {
                if (character == UINT32_MAX) return ta_pattern_fail(parser, "unterminated \\q escape");
                if (!ta_pattern_set_character(parser, &point)) return false;
                ++count;
            }
            if (count == 1 && !ta_pattern_add(parser, operand, (ta_range){point, point})) return false;
            if (count != 1) parser->operand_strings = true;
            if (ta_pattern_take(parser, '}')) break;
            ++parser->position;
        }
        ta_pattern_range_normalize(operand);
        return true;
    }
    uint32_t first;
    if (!ta_pattern_set_character(parser, &first)) return false;
    uint32_t last = first;
    if (ta_pattern_unit(parser, parser->position) == '-' && ta_pattern_unit(parser, parser->position + 1) != '-') {
        ++parser->position;
        if (!ta_pattern_set_character(parser, &last)) return false;
        if (first > last) return ta_pattern_fail(parser, "range out of order in character class");
        level->ranged = true;
    }
    return ta_pattern_add(parser, operand, (ta_range){first, last});
}

static bool ta_pattern_set_add_operand(ta_parser *parser, ta_set_level *level, ta_range_set *operand)
{
    if (parser->flags & TA_REGEXP_IGNORE_CASE) {
        if (!ta_pattern_range_fold(operand, true, TA_FOLD_MAP)) return ta_pattern_short(parser);
    }
    if (level->operator == TA_SET_INTERSECTION || level->operator == TA_SET_SUBTRACTION) {
        if (!level->expecting) return ta_pattern_fail(parser, "missing operator in character class");
        if (level->ranged) return ta_pattern_fail(parser, "range in a set operation");
    }
    /* MayContainStrings: a union's when any operand's, an intersection's when every operand's, a
     * subtraction's when its first operand's. */
    if (!level->operands) level->strings = parser->operand_strings;
    else if (level->operator == TA_SET_INTERSECTION) level->strings = level->strings && parser->operand_strings;
    else if (level->operator != TA_SET_SUBTRACTION) level->strings = level->strings || parser->operand_strings;
    if (!ta_pattern_set_combine(parser, level, operand)) return false;
    ++level->operands;
    level->expecting = false;
    return true;
}

static bool ta_pattern_class_sets_body(ta_parser *parser, ta_range_set *outer, bool *invert)
{
    ta_buffer *scratch = parser->scratch;
    size_t records_top = scratch->capacity;
    uint32_t depth = 0;
    bool fold = (parser->flags & TA_REGEXP_IGNORE_CASE) != 0;
    ta_set_level level = {scratch->length, 0, TA_SET_NONE, 0, false, false, false, false};
    level.invert = ta_pattern_take(parser, '^');
    for (;;) {
        uint32_t unit = ta_pattern_unit(parser, parser->position);
        if (unit == UINT32_MAX) return ta_pattern_fail(parser, "unterminated character class");
        if (unit == ']') {
            ++parser->position;
            if (level.expecting) return ta_pattern_fail(parser, "missing operand in character class");
            ta_range_set accumulated = {scratch, level.start, level.count};
            if (level.invert && level.strings) return ta_pattern_fail(parser, "a negated character class may contain strings");
            if (!depth) {
                *outer = accumulated;
                *invert = level.invert;
                parser->operand_strings = level.strings;
                return true;
            }
            if (level.invert) {
                if (!ta_pattern_range_complement(&accumulated, 0x10FFFF)) return ta_pattern_short(parser);
                if (fold && !ta_pattern_range_fold(&accumulated, true, TA_FOLD_DROP)) return ta_pattern_short(parser);
            }
            ta_set_level nested = level;
            ta_copy(&level, scratch->data + records_top, sizeof level);
            records_top += sizeof level;
            scratch->capacity = records_top;
            --depth;
            ta_range_set operand = {scratch, nested.start, accumulated.count};
            parser->operand_strings = nested.strings;
            bool saved_fold = fold;
            parser->flags &= ~(uint32_t)TA_REGEXP_IGNORE_CASE; /* Already folded. */
            bool good = ta_pattern_set_add_operand(parser, &level, &operand);
            if (saved_fold) parser->flags |= TA_REGEXP_IGNORE_CASE;
            if (!good) return false;
            continue;
        }
        bool and = unit == '&' && ta_pattern_unit(parser, parser->position + 1) == '&';
        bool minus = unit == '-' && ta_pattern_unit(parser, parser->position + 1) == '-';
        if (and || minus) {
            uint32_t operator = and ? TA_SET_INTERSECTION : TA_SET_SUBTRACTION;
            if (level.expecting || !level.operands) return ta_pattern_fail(parser, "missing operand in character class");
            if (level.operator == TA_SET_NONE) {
                if (level.operands != 1 || level.ranged) return ta_pattern_fail(parser, "mixed operators in character class");
                level.operator = operator;
            } else if (level.operator != operator) return ta_pattern_fail(parser, "mixed operators in character class");
            parser->position += 2;
            if (and && ta_pattern_unit(parser, parser->position) == '&') return ta_pattern_fail(parser, "invalid && in character class");
            level.expecting = true;
            continue;
        }
        if (level.operator == TA_SET_INTERSECTION || level.operator == TA_SET_SUBTRACTION) {
            if (!level.expecting) return ta_pattern_fail(parser, "missing operator in character class");
        } else if (level.operands) level.operator = TA_SET_UNION;
        if (unit == '[') {
            ++parser->position;
            if (records_top - sizeof level < scratch->length + 4 * sizeof(ta_range)) return ta_pattern_short(parser);
            records_top -= sizeof level;
            ta_copy(scratch->data + records_top, &level, sizeof level);
            scratch->capacity = records_top;
            ++depth;
            level = (ta_set_level){scratch->length, 0, TA_SET_NONE, 0, false, false, false, false};
            level.invert = ta_pattern_take(parser, '^');
            continue;
        }
        ta_range_set operand = {scratch, scratch->length, 0};
        bool was_ranged = level.ranged;
        level.ranged = false;
        parser->operand_strings = false;
        if (!ta_pattern_set_operand(parser, &level, &operand)) return false;
        bool ranged = level.ranged;
        if (ranged && (level.operator == TA_SET_INTERSECTION || level.operator == TA_SET_SUBTRACTION))
            return ta_pattern_fail(parser, "range in a set operation");
        level.ranged = false;
        if (!ta_pattern_set_add_operand(parser, &level, &operand)) return false;
        level.ranged = was_ranged || ranged;
    }
}

/* The nested levels' records take the top of scratch: hide them from the sets below. */
static bool ta_pattern_class_sets(ta_parser *parser, ta_range_set *outer, bool *invert)
{
    size_t capacity = parser->scratch->capacity;
    bool good = ta_pattern_class_sets_body(parser, outer, invert);
    parser->scratch->capacity = capacity;
    return good;
}

/* ---- Strings of a v-mode class (22.2.2.9, CompileToCharSet with strings; 22.2.2.7.3): a class
 * whose syntax may contain strings matches its strings longest first, then its single characters,
 * then the empty string when it holds it. The set operations left only the single characters in the
 * range set; a string's membership is decided by walking the class's text again with the string as
 * the question, so no set of strings is ever stored. The candidates are the \q{...} alternatives of
 * other than one character and the sequences of the properties of strings the class names. ---- */

/* The class's text: its body inside the brackets, or one \p{...} escape. */
typedef struct { size_t begin, end; } ta_class_span;

typedef struct { const uint32_t *points; uint32_t length; } ta_class_text;

/* A \q{...} or a \p{...} of strings in the class's text: where it starts (its backslash) and ends,
 * and a property's entries. */
typedef enum { TA_SOURCE_NONE, TA_SOURCE_QUOTE, TA_SOURCE_PROPERTY } ta_source_kind;
typedef struct { ta_source_kind kind; size_t at, end; ta_string_group group; } ta_class_source;

typedef struct {
    ta_class_span span;
    ta_class_text candidate;
    size_t source;          /* Where the candidate's source starts: that source holds it. */
    uint32_t *room;         /* The candidate's code points. */
    uint32_t *alternative;  /* Room for one \q alternative. */
    uint8_t *stack;         /* The open levels of a membership walk, four bytes each. */
    size_t stack_room;
    bool plain;             /* Only unions: every candidate is a member. */
} ta_class_strings;

/* The escape at *position (its backslash): a source of strings, or NONE for any other escape;
 * *position moves past it. */
static ta_class_source ta_class_source_at(ta_parser *parser, size_t *position)
{
    size_t at = *position, saved = parser->position;
    uint32_t letter = ta_pattern_unit(parser, at + 1);
    ta_class_source source = {TA_SOURCE_NONE, at, at, {0, 0}};
    if (letter == 'q') {
        size_t end = at + 3;
        for (uint32_t unit = ta_pattern_unit(parser, end); unit != '}' && unit != UINT32_MAX; unit = ta_pattern_unit(parser, end))
            end += unit == '\\' ? 2 : 1;
        source = (ta_class_source){TA_SOURCE_QUOTE, at, end + 1, {0, 0}};
    } else if (letter == 'p' || letter == 'P') {
        parser->position = at + 3;
        ta_pattern_word word = ta_pattern_word_read(parser);
        while (ta_pattern_unit(parser, parser->position) != '}') ++parser->position;
        source.end = parser->position + 1;
        if (letter == 'p' && ta_pattern_string_group(parser, word, &source.group)) source.kind = TA_SOURCE_PROPERTY;
    } else if (ta_pattern_is_class_escape_letter(letter)) {
        source.end = at + 2;
    } else {
        parser->position = at;
        uint32_t point;
        ta_pattern_set_character(parser, &point);
        source.end = parser->position;
    }
    parser->position = saved;
    *position = source.end;
    return source;
}

/* The next source of strings from *cursor, or NONE at the span's end. */
static ta_class_source ta_class_source_next(ta_parser *parser, ta_class_span span, size_t *cursor)
{
    while (*cursor < span.end) {
        if (ta_pattern_unit(parser, *cursor) != '\\') { ++*cursor; continue; }
        ta_class_source source = ta_class_source_at(parser, cursor);
        if (source.kind != TA_SOURCE_NONE) return source;
    }
    return (ta_class_source){TA_SOURCE_NONE, span.end, span.end, {0, 0}};
}

/* The \q alternative at *position into points; *position moves past it and its | or }. */
static uint32_t ta_class_alternative(ta_parser *parser, size_t *position, uint32_t *points)
{
    size_t saved = parser->position;
    uint32_t count = 0;
    parser->position = *position;
    for (uint32_t unit = ta_pattern_unit(parser, parser->position); unit != '|' && unit != '}';
         unit = ta_pattern_unit(parser, parser->position))
        ta_pattern_set_character(parser, &points[count++]);
    *position = parser->position + 1;
    parser->position = saved;
    return count;
}

static bool ta_class_same(const ta_parser *parser, ta_class_text left, ta_class_text right)
{
    if (left.length != right.length) return false;
    bool fold = (parser->flags & TA_REGEXP_IGNORE_CASE) != 0;
    for (uint32_t index = 0; index < left.length; ++index) {
        uint32_t a = left.points[index], b = right.points[index];
        if (a != b && (!fold || ta_regexp_canonicalize(a, true) != ta_regexp_canonicalize(b, true))) return false;
    }
    return true;
}

/* Whether the source holds the candidate, its alternatives from first up to before. */
typedef struct { const ta_class_source *source; size_t before; } ta_source_query;

static bool ta_class_source_has(ta_parser *parser, const ta_class_strings *strings, ta_source_query query)
{
    const ta_class_source *source = query.source;
    if (source->kind == TA_SOURCE_QUOTE) {
        for (size_t position = source->at + 3; position < query.before && position < source->end;) {
            uint32_t count = ta_class_alternative(parser, &position, strings->alternative);
            if (ta_class_same(parser, strings->candidate, (ta_class_text){strings->alternative, count})) return true;
        }
        return false;
    }
    if (strings->candidate.length < 2) return false;
    ta_sequence_cursor cursor;
    ta_sequence_begin(&cursor, source->group);
    while (ta_sequence_next(&cursor))
        if (ta_class_same(parser, strings->candidate, (ta_class_text){cursor.points, cursor.length})) return true;
    return false;
}

/* A level of a membership walk: its operator, its value so far, whether an operand came, whether
 * it is negated. */
enum { TA_WALK_OPERATOR, TA_WALK_VALUE, TA_WALK_OPERANDS, TA_WALK_INVERT, TA_WALK_SIZE };

static void ta_class_walk_operand(uint8_t *level, bool value)
{
    if (!level[TA_WALK_OPERANDS]) level[TA_WALK_VALUE] = value;
    else if (level[TA_WALK_OPERATOR] == TA_SET_INTERSECTION) level[TA_WALK_VALUE] = level[TA_WALK_VALUE] && value;
    else if (level[TA_WALK_OPERATOR] == TA_SET_SUBTRACTION) level[TA_WALK_VALUE] = level[TA_WALK_VALUE] && !value;
    else level[TA_WALK_VALUE] = level[TA_WALK_VALUE] || value;
    level[TA_WALK_OPERANDS] = 1;
}

/* Whether the class holds the candidate: its text walked again, each operand answering for it. A
 * character or a range never holds a string of other than one character, and a negated class holds
 * none (its syntax may not contain strings). */
static bool ta_class_member(ta_parser *parser, ta_class_strings *strings, bool *member)
{
    if (strings->plain) return *member = true;
    size_t depth = 0, position = strings->span.begin;
    uint8_t *level = strings->stack;
    for (size_t index = 0; index < TA_WALK_SIZE; ++index) level[index] = 0;
    while (position < strings->span.end) {
        uint32_t unit = ta_pattern_unit(parser, position), next = ta_pattern_unit(parser, position + 1);
        if (unit == '[') {
            if ((depth + 2) * TA_WALK_SIZE > strings->stack_room) return ta_pattern_short(parser);
            level += TA_WALK_SIZE;
            ++depth;
            for (size_t index = 0; index < TA_WALK_SIZE; ++index) level[index] = 0;
            ++position;
            if (ta_pattern_unit(parser, position) == '^') { level[TA_WALK_INVERT] = 1; ++position; }
        } else if (unit == ']') {
            bool value = level[TA_WALK_VALUE] && !level[TA_WALK_INVERT];
            level -= TA_WALK_SIZE;
            --depth;
            ta_class_walk_operand(level, value);
            ++position;
        } else if ((unit == '&' && next == '&') || (unit == '-' && next == '-')) {
            level[TA_WALK_OPERATOR] = unit == '&' ? TA_SET_INTERSECTION : TA_SET_SUBTRACTION;
            position += 2;
        } else if (unit == '-') {
            ++position; /* A range's dash: its two ends are characters. */
        } else if (unit == '\\') {
            ta_class_source source = ta_class_source_at(parser, &position);
            bool value = source.kind != TA_SOURCE_NONE &&
                (source.at == strings->source || ta_class_source_has(parser, strings, (ta_source_query){&source, source.end}));
            ta_class_walk_operand(level, value);
        } else {
            ta_class_walk_operand(level, false);
            ++position;
        }
    }
    *member = level[TA_WALK_VALUE];
    return true;
}

/* Whether no source before the candidate's own (nor an alternative before it in its own \q) holds
 * it: the candidate is then emitted once. */
static bool ta_class_first(ta_parser *parser, const ta_class_strings *strings, size_t alternative)
{
    size_t cursor = strings->span.begin;
    for (;;) {
        ta_class_source source = ta_class_source_next(parser, strings->span, &cursor);
        if (source.kind == TA_SOURCE_NONE || source.at > strings->source) return true;
        size_t before = source.at == strings->source ? alternative : source.end;
        if (source.at == strings->source && source.kind == TA_SOURCE_PROPERTY) return true;
        if (ta_class_source_has(parser, strings, (ta_source_query){&source, before})) return false;
    }
}

/* One alternative of the strings: SPLIT_NEXT past it, its characters, and a GOTO to the end, chained
 * through *pending as a group's are. */
static void ta_class_emit_string(ta_parser *parser, ta_class_text text, uint32_t *pending)
{
    size_t split = ta_pattern_here(parser);
    ta_pattern_emit_u8(parser, TA_REGEXP_OP_SPLIT_NEXT);
    ta_pattern_emit_u32(parser, 0);
    for (uint32_t index = 0; index < text.length; ++index)
        ta_pattern_emit_char(parser, text.points[parser->backward ? text.length - 1 - index : index]);
    size_t jump = ta_pattern_here(parser);
    ta_pattern_emit_u8(parser, TA_REGEXP_OP_GOTO);
    ta_pattern_emit_u32(parser, *pending);
    if (parser->failed) return;
    *pending = (uint32_t)jump + 1;
    ta_pattern_put_u32(parser, split + 1, (uint32_t)(ta_pattern_here(parser) - (split + 5)));
}

/* Emit the members of length (0 is the empty string's question only: *empty answers it), each once;
 * with length UINT32_MAX, only find the longest candidate into *longest. */
typedef struct { uint32_t length, longest, pending; bool empty; } ta_class_pass;

static bool ta_class_strings_pass(ta_parser *parser, ta_class_strings *strings, ta_class_pass *pass)
{
    size_t cursor = strings->span.begin;
    uint32_t *candidate = strings->room;
    for (;;) {
        ta_class_source source = ta_class_source_next(parser, strings->span, &cursor);
        if (source.kind == TA_SOURCE_NONE) return !parser->failed;
        strings->source = source.at;
        ta_sequence_cursor sequences;
        if (source.kind == TA_SOURCE_PROPERTY) ta_sequence_begin(&sequences, source.group);
        for (size_t position = source.at + 3;;) {
            size_t alternative = position;
            if (source.kind == TA_SOURCE_QUOTE) {
                if (position >= source.end) break;
                strings->candidate.length = ta_class_alternative(parser, &position, candidate);
            } else {
                if (!ta_sequence_next(&sequences)) break;
                for (uint32_t index = 0; index < sequences.length; ++index) candidate[index] = sequences.points[index];
                strings->candidate.length = sequences.length;
            }
            uint32_t length = strings->candidate.length;
            if (pass->length == UINT32_MAX) {
                if (length != 1 && length > pass->longest) pass->longest = length;
                continue;
            }
            if (length != pass->length || length == 1) continue;
            bool member;
            if (!ta_class_member(parser, strings, &member)) return false;
            if (!member || !ta_class_first(parser, strings, alternative)) continue;
            if (!length) pass->empty = true;
            else ta_class_emit_string(parser, strings->candidate, &pass->pending);
            if (parser->failed) return false;
        }
    }
}

/* The class's code from class_start is its single characters: put its strings in front of it, and
 * the empty string after it when it holds it. */
static bool ta_pattern_emit_strings(ta_parser *parser, ta_class_span span, size_t class_start)
{
    ta_buffer *scratch = parser->scratch;
    size_t base = (scratch->length + 3) & ~(size_t)3, units = span.end - span.begin + TA_UCD_SEQUENCE_MAX;
    if (base > scratch->capacity || (scratch->capacity - base) / 8 < units + TA_WALK_SIZE) return ta_pattern_short(parser);
    uint32_t *room = (uint32_t *)(void *)(scratch->data + base);
    ta_class_strings strings = {span, {room, 0}, 0, room, room + units, (uint8_t *)(room + 2 * units),
                                scratch->capacity - base - 8 * units, true};
    for (size_t position = span.begin; position < span.end; ++position) {
        uint32_t unit = ta_pattern_unit(parser, position), next = ta_pattern_unit(parser, position + 1);
        if (unit == '\\') ++position;
        else if ((unit == '&' && next == '&') || (unit == '-' && next == '-') || (unit == '[' && next == '^')) strings.plain = false;
    }
    ta_class_pass pass = {UINT32_MAX, 0, 0, false};
    if (!ta_class_strings_pass(parser, &strings, &pass)) return false;
    pass.length = 0;
    if (!ta_class_strings_pass(parser, &strings, &pass)) return false;
    if (pass.empty) {
        /* SPLIT_NEXT past the characters: the empty string after them. */
        size_t length = ta_pattern_here(parser) - class_start;
        if (!ta_pattern_insert(parser, class_start, 5)) return false;
        parser->code->data[class_start] = TA_REGEXP_OP_SPLIT_NEXT;
        ta_pattern_put_u32(parser, class_start + 1, (uint32_t)length);
    }
    size_t strings_start = ta_pattern_here(parser);
    for (pass.length = pass.longest; pass.length >= 2; --pass.length)
        if (!ta_class_strings_pass(parser, &strings, &pass)) return false;
    size_t end = ta_pattern_here(parser), characters = strings_start - class_start;
    if (end == strings_start) return true;
    /* The jumps land after the characters once the strings are moved in front of them. */
    for (uint32_t link = pass.pending; link;) {
        size_t at = link - 1;
        link = ta_regexp_u32(parser->code->data + at + 1);
        ta_pattern_put_u32(parser, at + 1, (uint32_t)(end - (at - characters + 5)));
    }
    ta_pattern_rotate(parser, class_start, strings_start);
    return !parser->failed;
}

/* ---- Groups and quantifiers. ---- */

static ta_group *ta_pattern_top(ta_parser *parser, size_t groups_start, uint32_t depth)
{
    return (ta_group *)(void *)(parser->scratch->data + groups_start) + depth;
}

/* Parse {n}, {n,}, {n,m} at the position; false (position unchanged) when it is not one. */
static bool ta_pattern_braces(ta_parser *parser, uint32_t *min, uint32_t *max)
{
    size_t saved = parser->position;
    if (!ta_pattern_take(parser, '{')) return false;
    uint64_t first = 0, second;
    size_t digits = 0;
    while (ta_pattern_unit(parser, parser->position) >= '0' && ta_pattern_unit(parser, parser->position) <= '9') {
        first = first * 10 + (ta_pattern_unit(parser, parser->position++) - '0');
        if (first > UINT32_MAX) first = UINT32_MAX;
        ++digits;
    }
    if (!digits) { parser->position = saved; return false; }
    second = first;
    if (ta_pattern_take(parser, ',')) {
        digits = 0;
        second = 0;
        while (ta_pattern_unit(parser, parser->position) >= '0' && ta_pattern_unit(parser, parser->position) <= '9') {
            second = second * 10 + (ta_pattern_unit(parser, parser->position++) - '0');
            if (second > UINT32_MAX) second = UINT32_MAX;
            ++digits;
        }
        if (!digits) second = TA_REGEXP_INFINITY;
    }
    if (!ta_pattern_take(parser, '}')) { parser->position = saved; return false; }
    *min = (uint32_t)first;
    *max = (uint32_t)second;
    return true;
}

/* Whether the code at [start, end) is one instruction that consumes exactly one character. */
static bool ta_pattern_single_character(const ta_parser *parser, size_t start, size_t end)
{
    const uint8_t *code = parser->code->data;
    uint32_t opcode = code[start] & ~(uint32_t)TA_REGEXP_BACKWARD;
    size_t length;
    switch (opcode) {
        case TA_REGEXP_OP_CHAR: case TA_REGEXP_OP_CHAR_FOLD: length = 5; break;
        case TA_REGEXP_OP_ANY: case TA_REGEXP_OP_ANY_ALL: length = 1; break;
        case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD:
            length = 6 + 8 * (size_t)ta_regexp_u32(code + start + 2); break;
        default: return false;
    }
    return start + length == end;
}

static uint32_t ta_pattern_register(ta_parser *parser)
{
    if (parser->registers >= TA_REGEXP_LIMIT_REGISTERS) { ta_pattern_fail(parser, "pattern too complex"); return 0; }
    return parser->registers++;
}

/* Apply a quantifier (if one follows) to the term at [start, end of code). captures_before is the
 * capture count when the term started; assertion terms may not be quantified. */
/* A term: where it starts, the captures before it, and whether a quantifier may follow it. */
typedef struct { size_t start; uint32_t captures_before; bool quantifiable; } ta_pattern_term;

static bool ta_pattern_quantify(ta_parser *parser, ta_pattern_term term)
{
    size_t start = term.start;
    uint32_t captures_before = term.captures_before;
    bool quantifiable = term.quantifiable;
    uint32_t unit = ta_pattern_unit(parser, parser->position), min, max;
    if (unit == '*') { min = 0; max = TA_REGEXP_INFINITY; ++parser->position; }
    else if (unit == '+') { min = 1; max = TA_REGEXP_INFINITY; ++parser->position; }
    else if (unit == '?') { min = 0; max = 1; ++parser->position; }
    else if (unit == '{') {
        if (!ta_pattern_braces(parser, &min, &max)) {
            if (parser->unicode) return ta_pattern_fail(parser, "incomplete quantifier");
            return true; /* Annex B: '{' is a character, parsed as the next atom. */
        }
        if (min > max) return ta_pattern_fail(parser, "numbers out of order in quantifier");
    } else return true;
    if (!quantifiable) return ta_pattern_fail(parser, "nothing to repeat");
    bool greedy = !ta_pattern_take(parser, '?');
    size_t end = ta_pattern_here(parser);
    if (max == 0) {
        parser->code->length = start;
        return true;
    }
    if (min == 1 && max == 1) return true;
    size_t length = end - start;
    if (ta_pattern_single_character(parser, start, end)) {
        /* STAR u32 min, u32 max, u8 greedy, u32 atom length, atom. */
        if (!ta_pattern_insert(parser, start, 14)) return false;
        uint8_t *at = parser->code->data + start;
        at[0] = TA_REGEXP_OP_STAR;
        ta_pattern_put_u32(parser, start + 1, min);
        ta_pattern_put_u32(parser, start + 5, max);
        at[9] = greedy;
        ta_pattern_put_u32(parser, start + 10, (uint32_t)length);
        return true;
    }
    uint32_t first_slot = 2 * captures_before, last_slot = 2 * parser->next_capture;
    if (min == 0 && max == 1) {
        /* SPLIT over SAVE position, [RESET], body, CHECK: an iteration that matched empty fails
         * (RepeatMatcher). CHECK's count register is the position's, which is at least its min, 0. */
        uint32_t position_slot = 2 * parser->captures + ta_pattern_register(parser);
        if (parser->failed) return false;
        size_t reset = last_slot > first_slot ? 5 : 0;
        if (!ta_pattern_insert(parser, start, 5 + 3 + reset)) return false;
        uint8_t *at = parser->code->data + start;
        at[0] = greedy ? TA_REGEXP_OP_SPLIT_NEXT : TA_REGEXP_OP_SPLIT_JUMP;
        ta_pattern_put_u32(parser, start + 1, (uint32_t)(3 + reset + length + 9));
        at[5] = TA_REGEXP_OP_SAVE;
        at[6] = (uint8_t)position_slot; at[7] = (uint8_t)(position_slot >> 8);
        if (reset) {
            at[8] = TA_REGEXP_OP_RESET;
            at[9] = (uint8_t)first_slot; at[10] = (uint8_t)(first_slot >> 8);
            at[11] = (uint8_t)last_slot; at[12] = (uint8_t)(last_slot >> 8);
        }
        ta_pattern_emit_u8(parser, TA_REGEXP_OP_CHECK);
        ta_pattern_emit_u16(parser, position_slot);
        ta_pattern_emit_u32(parser, 0);
        ta_pattern_emit_u16(parser, position_slot);
        return !parser->failed;
    }
    /*   SET count 0
     * loop: LOOP count min max greedy -> exit
     *   SET position (the position register is written with SAVE)
     *   RESET captures
     *   body
     *   CHECK count min position
     *   INCREMENT count
     *   GOTO loop
     * exit: */
    uint32_t count_slot = 2 * parser->captures + ta_pattern_register(parser);
    uint32_t position_slot = 2 * parser->captures + ta_pattern_register(parser);
    if (parser->failed) return false;
    size_t reset = last_slot > first_slot ? 5 : 0;
    /* SET (7 bytes), LOOP (16), SAVE (3), RESET (5) */
    if (!ta_pattern_insert(parser, start, 7 + 16 + 3 + reset)) return false;
    uint8_t *at = parser->code->data + start;
    size_t loop = 7, save = loop + 16;
    at[0] = TA_REGEXP_OP_SET;
    at[1] = (uint8_t)count_slot; at[2] = (uint8_t)(count_slot >> 8);
    ta_pattern_put_u32(parser, start + 3, 0);
    at[loop] = TA_REGEXP_OP_LOOP;
    at[loop + 1] = (uint8_t)count_slot; at[loop + 2] = (uint8_t)(count_slot >> 8);
    ta_pattern_put_u32(parser, start + loop + 3, min);
    ta_pattern_put_u32(parser, start + loop + 7, max);
    at[loop + 11] = greedy;
    at[save] = TA_REGEXP_OP_SAVE;
    at[save + 1] = (uint8_t)position_slot; at[save + 2] = (uint8_t)(position_slot >> 8);
    if (reset) {
        at[save + 3] = TA_REGEXP_OP_RESET;
        at[save + 4] = (uint8_t)first_slot; at[save + 5] = (uint8_t)(first_slot >> 8);
        at[save + 6] = (uint8_t)last_slot; at[save + 7] = (uint8_t)(last_slot >> 8);
    }
    ta_pattern_emit_u8(parser, TA_REGEXP_OP_CHECK);
    ta_pattern_emit_u16(parser, count_slot);
    ta_pattern_emit_u32(parser, min);
    ta_pattern_emit_u16(parser, position_slot);
    ta_pattern_emit_u8(parser, TA_REGEXP_OP_INCREMENT);
    ta_pattern_emit_u16(parser, count_slot);
    ta_pattern_emit_u8(parser, TA_REGEXP_OP_GOTO);
    ta_pattern_emit_u32(parser, (uint32_t)-(int64_t)(ta_pattern_here(parser) + 4 - (start + loop)));
    if (parser->failed) return false;
    ta_pattern_put_u32(parser, start + loop + 12, (uint32_t)(ta_pattern_here(parser) - (start + loop + 16)));
    return true;
}

/* After a term: quantify, then in a backward alternative move it before the earlier terms. */
static bool ta_pattern_finish_term(ta_parser *parser, ta_group *group, ta_pattern_term term)
{
    if (!ta_pattern_quantify(parser, term)) return false;
    if (parser->backward) ta_pattern_rotate(parser, group->alternative_start, term.start);
    return !parser->failed;
}

/* Close the current alternative of a group at '|' or at its end. */
static bool ta_pattern_alternative(ta_parser *parser, ta_group *group, bool last)
{
    if (last && !group->pending) return true;
    if (!last) {
        /* SPLIT_NEXT to the next alternative before this one, and a GOTO to the end after it. */
        size_t start = group->alternative_start;
        if (!ta_pattern_insert(parser, start, 5)) return false;
        parser->code->data[start] = TA_REGEXP_OP_SPLIT_NEXT;
        size_t goto_at = ta_pattern_here(parser);
        ta_pattern_emit_u8(parser, TA_REGEXP_OP_GOTO);
        ta_pattern_emit_u32(parser, group->pending);
        if (parser->failed) return false;
        group->pending = (uint32_t)goto_at + 1;
        ta_pattern_put_u32(parser, start + 1, (uint32_t)(ta_pattern_here(parser) - (start + 5)));
        group->alternative_start = (uint32_t)ta_pattern_here(parser);
        ++group->alternative;
        return true;
    }
    size_t end = ta_pattern_here(parser);
    for (uint32_t link = group->pending; link;) {
        size_t at = link - 1;
        link = ta_regexp_u32(parser->code->data + at + 1);
        ta_pattern_put_u32(parser, at + 1, (uint32_t)(end - (at + 5)));
    }
    group->pending = 0;
    return true;
}

static void ta_pattern_emit_save(ta_parser *parser, uint32_t slot)
{
    ta_pattern_emit_u8(parser, TA_REGEXP_OP_SAVE);
    ta_pattern_emit_u16(parser, slot);
}

/* A backreference by number or by name. */
static bool ta_pattern_emit_backreference(ta_parser *parser, const uint32_t *groups, uint32_t count)
{
    bool fold = (parser->flags & TA_REGEXP_IGNORE_CASE) != 0;
    ta_pattern_emit_u8(parser, ta_pattern_direction(parser, fold ? TA_REGEXP_OP_BACKREF_FOLD : TA_REGEXP_OP_BACKREF));
    ta_pattern_emit_u16(parser, count);
    for (uint32_t index = 0; index < count; ++index) ta_pattern_emit_u16(parser, groups[index]);
    return !parser->failed;
}

static bool ta_pattern_named_backreference(ta_parser *parser)
{
    ta_buffer *scratch = parser->scratch;
    size_t mark = scratch->length;
    ta_writer out = {scratch, false, false};
    if (!ta_pattern_group_name(parser, &out)) return false;
    if (out.failed) return ta_pattern_short(parser);
    ta_bytes name = {scratch->data + mark, scratch->length - mark};
    ta_regexp_program program = {.name_table = {parser->code->data + parser->names_start, 0}};
    uint32_t count = 0;
    for (uint32_t index = 0; index < parser->name_count; ++index) {
        ta_bytes other;
        (void)ta_regexp_name_at(&program, index, &other);
        count += ta_equal(name, other);
    }
    if (!count) { scratch->length = mark; return ta_pattern_fail(parser, "undefined group name"); }
    bool fold = (parser->flags & TA_REGEXP_IGNORE_CASE) != 0;
    ta_pattern_emit_u8(parser, ta_pattern_direction(parser, fold ? TA_REGEXP_OP_BACKREF_FOLD : TA_REGEXP_OP_BACKREF));
    ta_pattern_emit_u16(parser, count);
    for (uint32_t index = 0; index < parser->name_count; ++index) {
        ta_bytes other;
        uint32_t group = ta_regexp_name_at(&program, index, &other);
        /* The name table is read from the code buffer, which emission may not move: it only appends. */
        if (ta_equal(name, other)) ta_pattern_emit_u16(parser, group);
    }
    scratch->length = mark;
    return !parser->failed;
}

/* Modifiers: (?ims-ims:. Returns false on a syntax error. */
static bool ta_pattern_modifiers(ta_parser *parser, uint32_t *flags)
{
    uint32_t add = 0, remove = 0, *target = &add;
    bool dash = false;
    for (;;) {
        uint32_t unit = ta_pattern_unit(parser, parser->position);
        uint32_t bit = unit == 'i' ? TA_REGEXP_IGNORE_CASE : unit == 'm' ? TA_REGEXP_MULTILINE :
            unit == 's' ? TA_REGEXP_DOT_ALL : 0;
        if (bit) {
            if ((add | remove) & bit) return ta_pattern_fail(parser, "repeated modifier");
            *target |= bit;
            ++parser->position;
            continue;
        }
        if (unit == '-' && !dash) { dash = true; target = &remove; ++parser->position; continue; }
        if (unit == ':') { ++parser->position; break; }
        return ta_pattern_fail(parser, "invalid group");
    }
    if (dash && !add && !remove) return ta_pattern_fail(parser, "invalid modifiers");
    *flags = (*flags | add) & ~remove;
    return true;
}

static bool ta_pattern_parse(ta_parser *parser)
{
    ta_buffer *scratch = parser->scratch;
    size_t groups_start = scratch->length;
    uint32_t depth = 0;
    if (scratch->capacity - scratch->length < sizeof(ta_group)) return ta_pattern_short(parser);
    scratch->length += sizeof(ta_group);
    *ta_pattern_top(parser, groups_start, 0) = (ta_group){.kind = TA_GROUP_ROOT, .term_start = (uint32_t)ta_pattern_here(parser),
        .alternative_start = (uint32_t)ta_pattern_here(parser), .outer_flags = parser->flags};
    parser->position = 0;
    parser->next_capture = 1;
    while (!parser->failed) {
        ta_group *group = ta_pattern_top(parser, groups_start, depth);
        size_t width;
        uint32_t point = ta_pattern_peek(parser, &width);
        size_t start = ta_pattern_here(parser);
        uint32_t captures_before = parser->next_capture;
        if (point == UINT32_MAX) {
            if (depth) return ta_pattern_fail(parser, "unterminated group");
            return ta_pattern_alternative(parser, group, true);
        }
        parser->position += width;
        switch (point) {
            case '|':
                if (!ta_pattern_alternative(parser, group, false)) return false;
                continue;
            case ')': {
                if (!depth) return ta_pattern_fail(parser, "unmatched ')'");
                if (!ta_pattern_alternative(parser, group, true)) return false;
                ta_group closed = *group;
                bool quantifiable = true;
                if (closed.kind == TA_GROUP_CAPTURE)
                    ta_pattern_emit_save(parser, 2 * closed.capture + (parser->backward ? 0u : 1u));
                else if (closed.kind == TA_GROUP_LOOK) {
                    ta_pattern_emit_u8(parser, TA_REGEXP_OP_LOOK_END);
                    ta_pattern_put_u32(parser, closed.term_start + 2, (uint32_t)(ta_pattern_here(parser) - (closed.term_start + 6)));
                    quantifiable = !parser->unicode && !(closed.look & TA_REGEXP_LOOK_BEHIND);
                }
                parser->flags = closed.outer_flags;
                parser->backward = closed.outer_backward;
                scratch->length -= sizeof(ta_group);
                --depth;
                if (!ta_pattern_finish_term(parser, ta_pattern_top(parser, groups_start, depth), (ta_pattern_term){closed.term_start, closed.captures_before, quantifiable}))
                    return false;
                continue;
            }
            case '(': {
                if (scratch->capacity - scratch->length < sizeof(ta_group)) return ta_pattern_short(parser);
                ta_group opened = {.kind = TA_GROUP_PLAIN, .term_start = (uint32_t)start,
                    .captures_before = captures_before, .outer_flags = parser->flags, .outer_backward = parser->backward};
                if (ta_pattern_take(parser, '?')) {
                    uint32_t next = ta_pattern_unit(parser, parser->position);
                    if (next == '=' || next == '!') {
                        ++parser->position;
                        opened.kind = TA_GROUP_LOOK;
                        opened.look = next == '!' ? TA_REGEXP_LOOK_NEGATIVE : 0;
                    } else if (next == '<' && (ta_pattern_unit(parser, parser->position + 1) == '=' || ta_pattern_unit(parser, parser->position + 1) == '!')) {
                        opened.kind = TA_GROUP_LOOK;
                        opened.look = TA_REGEXP_LOOK_BEHIND | (ta_pattern_unit(parser, parser->position + 1) == '!' ? TA_REGEXP_LOOK_NEGATIVE : 0);
                        parser->position += 2;
                    } else if (next == '<') {
                        opened.kind = TA_GROUP_CAPTURE;
                        if (!ta_pattern_group_name(parser, NULL)) return false;
                    } else if (next == ':') {
                        ++parser->position;
                    } else {
                        uint32_t flags = parser->flags;
                        if (!ta_pattern_modifiers(parser, &flags)) return false;
                        opened.kind = TA_GROUP_MODIFIER;
                        parser->flags = flags;
                    }
                } else opened.kind = TA_GROUP_CAPTURE;
                if (opened.kind == TA_GROUP_CAPTURE) {
                    opened.capture = parser->next_capture++;
                    ta_pattern_emit_save(parser, 2 * opened.capture + (parser->backward ? 1u : 0u));
                } else if (opened.kind == TA_GROUP_LOOK) {
                    ta_pattern_emit_u8(parser, TA_REGEXP_OP_LOOK);
                    ta_pattern_emit_u8(parser, opened.look);
                    ta_pattern_emit_u32(parser, 0);
                    parser->backward = (opened.look & TA_REGEXP_LOOK_BEHIND) != 0;
                }
                opened.alternative_start = (uint32_t)ta_pattern_here(parser);
                scratch->length += sizeof(ta_group);
                *ta_pattern_top(parser, groups_start, ++depth) = opened;
                continue;
            }
            case '^': case '$':
                ta_pattern_emit_u8(parser, point == '^' ? TA_REGEXP_OP_LINE_START : TA_REGEXP_OP_LINE_END);
                ta_pattern_emit_u8(parser, (parser->flags & TA_REGEXP_MULTILINE) != 0);
                if (!ta_pattern_finish_term(parser, group, (ta_pattern_term){start, captures_before, false})) return false;
                continue;
            case '.':
                ta_pattern_emit_u8(parser, ta_pattern_direction(parser, (parser->flags & TA_REGEXP_DOT_ALL) ? TA_REGEXP_OP_ANY_ALL : TA_REGEXP_OP_ANY));
                break;
            case '*': case '+': case '?':
                return ta_pattern_fail(parser, "nothing to repeat");
            case '{': {
                uint32_t min, max;
                parser->position -= 1;
                if (parser->unicode || ta_pattern_braces(parser, &min, &max)) return ta_pattern_fail(parser, "nothing to repeat");
                ++parser->position;
                ta_pattern_emit_char(parser, '{');
                break;
            }
            case '}': case ']':
                if (parser->unicode) return ta_pattern_fail(parser, "lone quantifier brackets");
                ta_pattern_emit_char(parser, point);
                break;
            case '[': {
                ta_range_set set;
                ta_pattern_set_begin(parser, &set);
                bool invert = false;
                ta_class_span span = {parser->position, 0};
                parser->operand_strings = false;
                if (parser->sets) {
                    if (!ta_pattern_class_sets(parser, &set, &invert)) return false;
                    span.end = parser->position - 1;
                } else {
                    invert = ta_pattern_take(parser, '^');
                    if (!ta_pattern_class_ranges(parser, &set)) return false;
                }
                /* Under i, a v-mode set is folded already: it holds canonical values. */
                if (parser->sets && (parser->flags & TA_REGEXP_IGNORE_CASE)) {
                    ta_pattern_emit_u8(parser, ta_pattern_direction(parser, TA_REGEXP_OP_CLASS_FOLD));
                    ta_pattern_emit_u8(parser, invert);
                    ta_pattern_emit_u32(parser, (uint32_t)set.count);
                    for (size_t index = 0; index < set.count && !parser->failed; ++index) {
                        ta_pattern_emit_u32(parser, ta_pattern_ranges(&set)[index].first);
                        ta_pattern_emit_u32(parser, ta_pattern_ranges(&set)[index].last);
                    }
                    scratch->length = set.start;
                } else ta_pattern_emit_set(parser, &set, invert);
                if (parser->operand_strings && !ta_pattern_emit_strings(parser, span, start)) return false;
                break;
            }
            case '\\': {
                uint32_t letter = ta_pattern_unit(parser, parser->position);
                if (letter == 'b' || letter == 'B') {
                    ++parser->position;
                    ta_pattern_emit_u8(parser, TA_REGEXP_OP_WORD_BOUNDARY);
                    ta_pattern_emit_u8(parser, letter == 'B');
                    ta_pattern_emit_u8(parser, parser->unicode && (parser->flags & TA_REGEXP_IGNORE_CASE));
                    if (!ta_pattern_finish_term(parser, group, (ta_pattern_term){start, captures_before, false})) return false;
                    continue;
                }
                if (letter == 'd' || letter == 'D' || letter == 's' || letter == 'S' || letter == 'w' || letter == 'W') {
                    ++parser->position;
                    ta_range_set set;
                    ta_pattern_set_begin(parser, &set);
                    if (!ta_pattern_class_escape(parser, &set, letter)) return false;
                    ta_pattern_emit_set(parser, &set, false);
                    break;
                }
                if ((letter == 'p' || letter == 'P') && parser->unicode) {
                    ta_class_span span = {parser->position - 1, 0};
                    ++parser->position;
                    ta_range_set set;
                    ta_pattern_set_begin(parser, &set);
                    parser->operand_strings = false;
                    if (!ta_pattern_property(parser, &set, letter == 'P')) return false;
                    span.end = parser->position;
                    ta_pattern_emit_set(parser, &set, false);
                    if (parser->operand_strings && !ta_pattern_emit_strings(parser, span, start)) return false;
                    break;
                }
                if (letter == 'k' && (parser->unicode || parser->named)) {
                    ++parser->position;
                    if (!ta_pattern_named_backreference(parser)) return false;
                    break;
                }
                if (letter >= '1' && letter <= '9') {
                    size_t saved = parser->position;
                    uint64_t value = 0;
                    while (ta_pattern_unit(parser, parser->position) >= '0' && ta_pattern_unit(parser, parser->position) <= '9') {
                        value = value * 10 + (ta_pattern_unit(parser, parser->position++) - '0');
                        if (value > 1000000) value = 1000000;
                    }
                    if (value < parser->captures) {
                        uint32_t group_index = (uint32_t)value;
                        if (!ta_pattern_emit_backreference(parser, &group_index, 1)) return false;
                        break;
                    }
                    if (parser->unicode) return ta_pattern_fail(parser, "invalid backreference");
                    parser->position = saved;
                    if (letter >= '8') {
                        ++parser->position;
                        ta_pattern_emit_char(parser, letter);
                        break;
                    }
                }
                uint32_t character;
                if (!ta_pattern_character_escape(parser, false, &character)) return false;
                ta_pattern_emit_char(parser, character);
                break;
            }
            default:
                ta_pattern_emit_char(parser, point);
                break;
        }
        if (!ta_pattern_finish_term(parser, ta_pattern_top(parser, groups_start, depth), (ta_pattern_term){start, captures_before, true})) return false;
    }
    return false;
}

/* Scratch holds groups, ranges and name paths read in place, and the lent buffer may start anywhere
 * (the executor lends a slice of its workspace): its base is aligned for them, and every record pushed
 * on it is a whole number of that alignment, so each offset above the base stays aligned. */
/* The units a match can begin with, a superset: bits for the units below 256, and high for any other
 * (a surrogate's lead for a code point past the BMP). They are written after the program's
 * code (ta_regexp_first_write); a program that can match empty, or begins with what the analysis
 * does not follow, has none. */
typedef struct {
    uint8_t bits[32];
    bool high;
} ta_first_units;

enum { TA_FIRST_PENDING = 16, TA_FIRST_BUDGET = 64 };

static void ta_first_add(ta_first_units *first, uint32_t low, uint32_t high)
{
    if (high >= 256) first->high = true;
    for (uint32_t unit = low; unit <= high && unit < 256; ++unit)
        first->bits[unit / 8] = (uint8_t)(first->bits[unit / 8] | (1u << (unit % 8)));
}

/* The units the single-character atom can begin with, added to first; false when it may begin with
 * nearly any (., a lookbehind's atom). */
static bool ta_first_atom(ta_first_units *first, const uint8_t *atom, bool unicode)
{
    uint32_t kind = atom[0];
    if (kind == TA_REGEXP_OP_CHAR) {
        uint32_t point = ta_regexp_u32(atom + 1);
        ta_first_add(first, point, point < 0x10000 ? point : 0x10000);
        return true;
    }
    if (kind == TA_REGEXP_OP_CHAR_FOLD) {
        /* Only an ASCII unit canonicalizes to an ASCII value (22.2.2.7.3): itself, or a letter's
         * other case; any unit past ASCII may fold to any other. */
        uint32_t value = ta_regexp_u32(atom + 1);
        if (value >= 128) ta_first_add(first, 128, 0x10000);
        else {
            ta_first_add(first, value, value);
            uint32_t other = value ^ 0x20u;
            if ((other | 0x20u) >= 'a' && (other | 0x20u) <= 'z') ta_first_add(first, other, other);
            first->high = true;
        }
        return true;
    }
    if (kind != TA_REGEXP_OP_CLASS && kind != TA_REGEXP_OP_CLASS_FOLD) return false;
    bool inverted = atom[1] != 0;
    uint32_t count = ta_regexp_u32(atom + 2);
    const uint8_t *pairs = atom + 6;
    if (kind == TA_REGEXP_OP_CLASS_FOLD) {
        for (uint32_t unit = 0; unit < 128; ++unit)
            if (ta_regexp_class_has(pairs, count, ta_regexp_canonicalize(unit, unicode)) != inverted) ta_first_add(first, unit, unit);
        ta_first_add(first, 128, 0x10000);
        return true;
    }
    if (!inverted) {
        for (uint32_t pair = 0; pair < count; ++pair)
            ta_first_add(first, ta_regexp_u32(pairs + 8 * (size_t)pair), ta_regexp_u32(pairs + 8 * (size_t)pair + 4));
        return true;
    }
    /* Every unit but the class's own below 256. */
    ta_first_units all = {.high = true};
    ta_first_add(&all, 0, 255);
    for (uint32_t pair = 0; pair < count; ++pair) {
        uint32_t low = ta_regexp_u32(pairs + 8 * (size_t)pair), high = ta_regexp_u32(pairs + 8 * (size_t)pair + 4);
        for (uint32_t unit = low; unit <= high && unit < 256; ++unit)
            all.bits[unit / 8] = (uint8_t)(all.bits[unit / 8] & ~(1u << (unit % 8)));
    }
    for (uint32_t byte = 0; byte < sizeof all.bits; ++byte) first->bits[byte] = (uint8_t)(first->bits[byte] | all.bits[byte]);
    first->high = true;
    return true;
}

/* The program's first units: every path from its start, through what reads no input (saves,
 * registers, jumps, assertions, a lookaround skipped whole), to the atom it reads first. Gives up
 * on a path that reaches the end of a match without reading, a back-reference, an atom that reads
 * backward or may read nearly anything, or past the analysis's budget: false. */
static bool ta_first_build(const uint8_t *code, bool unicode, ta_first_units *first)
{
    uint32_t pending[TA_FIRST_PENDING], count = 1, budget = TA_FIRST_BUDGET;
    pending[0] = 0;
    while (count) {
        uint32_t pc = pending[--count];
        for (bool walking = true; walking;) {
            if (!budget--) return false;
            const uint8_t *instruction = code + pc;
            switch (instruction[0]) {
                case TA_REGEXP_OP_SAVE: case TA_REGEXP_OP_INCREMENT: case TA_REGEXP_OP_WORD_BOUNDARY: pc += 3; break;
                case TA_REGEXP_OP_LINE_START: case TA_REGEXP_OP_LINE_END: pc += 2; break;
                case TA_REGEXP_OP_RESET: pc += 5; break;
                case TA_REGEXP_OP_SET: pc += 7; break;
                case TA_REGEXP_OP_CHECK: pc += 9; break;
                case TA_REGEXP_OP_GOTO: pc += 5 + ta_regexp_u32(instruction + 1); break;
                case TA_REGEXP_OP_LOOK: pc += 6 + ta_regexp_u32(instruction + 2); break;
                case TA_REGEXP_OP_SPLIT_NEXT: case TA_REGEXP_OP_SPLIT_JUMP:
                    if (count == TA_FIRST_PENDING) return false;
                    pending[count++] = pc + 5 + ta_regexp_u32(instruction + 1);
                    pc += 5;
                    break;
                case TA_REGEXP_OP_LOOP:
                    if (count == TA_FIRST_PENDING) return false;
                    pending[count++] = pc + 16 + ta_regexp_u32(instruction + 12);
                    pc += 16;
                    break;
                case TA_REGEXP_OP_STAR:
                    if (!ta_first_atom(first, instruction + 14, unicode)) return false;
                    if (ta_regexp_u32(instruction + 1) > 0) walking = false;
                    else pc += 14 + ta_regexp_u32(instruction + 10);
                    break;
                case TA_REGEXP_OP_CHAR: case TA_REGEXP_OP_CHAR_FOLD: case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD:
                    if (!ta_first_atom(first, instruction, unicode)) return false;
                    walking = false;
                    break;
                default: return false;
            }
        }
    }
    return true;
}

/* The trailer of code, a program's code compiled under flags. */
static void ta_regexp_first_write(ta_bytes code, uint32_t flags, uint8_t trailer[TA_REGEXP_FIRST_BYTES])
{
    ta_first_units first = {0};
    bool unicode = (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0;
    bool ready = code.length && ta_first_build(code.data, unicode, &first);
    trailer[0] = (uint8_t)(ready ? TA_REGEXP_FIRST_READY | (first.high ? TA_REGEXP_FIRST_HIGH : 0) : 0);
    for (uint32_t byte = 0; byte < sizeof first.bits; ++byte) trailer[1 + byte] = ready ? first.bits[byte] : 0;
}

enum { TA_SCRATCH_ALIGN = _Alignof(ta_group) };
_Static_assert(_Alignof(ta_range) <= TA_SCRATCH_ALIGN && _Alignof(ta_name_path_step) <= TA_SCRATCH_ALIGN,
               "scratch records align as groups do");
_Static_assert(sizeof(ta_group) % TA_SCRATCH_ALIGN == 0 && sizeof(ta_range) % TA_SCRATCH_ALIGN == 0 &&
               sizeof(ta_name_path_step) % TA_SCRATCH_ALIGN == 0 && sizeof(ta_name_record) % TA_SCRATCH_ALIGN == 0,
               "scratch records keep the offsets above them aligned");

ta_regexp_status ta_regexp_compile(const ta_regexp_source *source, ta_regexp_output *output)
{
    ta_buffer *code = output->program;
    size_t program_start = code->length, scratch_mark = output->scratch->length;
    size_t misalignment = (size_t)((uintptr_t)(output->scratch->data + scratch_mark) % TA_SCRATCH_ALIGN);
    size_t padding = misalignment ? TA_SCRATCH_ALIGN - misalignment : 0;
    if (output->scratch->capacity - scratch_mark < padding) return TA_REGEXP_SHORT;
    output->scratch->length += padding;
    ta_parser parser = {
        .pattern = source->pattern, .length = source->pattern.length / 2, .flags = source->flags,
        .unicode = (source->flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0,
        .sets = (source->flags & TA_REGEXP_UNICODE_SETS) != 0,
        .code = code, .scratch = output->scratch, .status = TA_REGEXP_OK,
    };
    if (code->capacity - code->length < TA_REGEXP_HEADER_BYTES) {
        output->scratch->length = scratch_mark;
        return TA_REGEXP_SHORT;
    }
    code->length += TA_REGEXP_HEADER_BYTES;
    parser.names_start = code->length;
    bool good = ta_pattern_scan(&parser);
    output->scratch->length = scratch_mark + padding;
    size_t code_start = code->length;
    if (good) good = ta_pattern_parse(&parser);
    output->scratch->length = scratch_mark;
    if (good) ta_pattern_emit_u8(&parser, TA_REGEXP_OP_MATCH);
    if (!good || parser.failed) {
        code->length = program_start;
        output->error = parser.error;
        return parser.status == TA_REGEXP_OK ? TA_REGEXP_SYNTAX : parser.status;
    }
    if (parser.registers + 2 * parser.captures > 0xFFFF) {
        code->length = program_start;
        output->error = "pattern too complex";
        return TA_REGEXP_SYNTAX;
    }
    size_t code_end = code->length;
    if (code->capacity - code_end < TA_REGEXP_FIRST_BYTES) {
        code->length = program_start;
        return TA_REGEXP_SHORT;
    }
    ta_regexp_first_write((ta_bytes){code->data + code_start, code_end - code_start}, source->flags, code->data + code_end);
    code->length += TA_REGEXP_FIRST_BYTES;
    uint8_t *header = code->data + program_start;
    uint32_t fields[] = {source->flags, parser.captures | (parser.registers << 16), parser.name_count,
                         (uint32_t)(code_start - parser.names_start), (uint32_t)(code_end - code_start)};
    for (size_t index = 0; index < sizeof fields / sizeof *fields; ++index)
        for (unsigned byte = 0; byte < 4; ++byte) header[4 * index + byte] = (uint8_t)(fields[index] >> (8 * byte));
    return TA_REGEXP_OK;
}

bool ta_regexp_program_read(ta_bytes bytes, ta_regexp_program *program)
{
    if (bytes.length < TA_REGEXP_HEADER_BYTES) return false;
    uint32_t counts = ta_regexp_u32(bytes.data + 4), names = ta_regexp_u32(bytes.data + 12),
             code = ta_regexp_u32(bytes.data + 16);
    if (names > bytes.length - TA_REGEXP_HEADER_BYTES || code > bytes.length - TA_REGEXP_HEADER_BYTES - names) return false;
    *program = (ta_regexp_program){
        .flags = ta_regexp_u32(bytes.data), .captures = counts & 0xFFFF, .registers = counts >> 16,
        .names = ta_regexp_u32(bytes.data + 8),
        .name_table = {bytes.data + TA_REGEXP_HEADER_BYTES, names},
        .code = {bytes.data + TA_REGEXP_HEADER_BYTES + names, code},
    };
    size_t end = TA_REGEXP_HEADER_BYTES + (size_t)names + code;
    if (bytes.length - end >= TA_REGEXP_FIRST_BYTES) program->first = (ta_bytes){bytes.data + end, TA_REGEXP_FIRST_BYTES};
    return true;
}
