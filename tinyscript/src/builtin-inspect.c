/* Console text (d-console-inspect): a value formatted as Node's util.inspect formats it with its
 * defaults (depth 2, breakLength 80, compact 3, maxArrayLength 100), in UTF-16 units. A native
 * calls no guest code (d-native-reentry): an accessor prints as [Getter], [Setter] or
 * [Getter/Setter], a Symbol.toStringTag or a custom inspect hook is not consulted, and a
 * conversion never runs. A Map, a Set, a Date, a RegExp, a boxed primitive, a promise and the
 * other exotic kinds keep their String() text until the formatter knows them.
 *
 * The text is written into one buffer in the heap (ta_json_output). A container's entries are
 * written first, each one's start kept; its layout (one line, one entry a line, or numbers in
 * columns) is decided from their lengths, as reduceToSingleString does, and the container's text
 * composed behind them, then moved over them. */
#include "builtin.h"

enum {
    TA_INSPECT_DEPTH = 2,
    TA_INSPECT_BREAK = 80,
    TA_INSPECT_COMPACT = 3,
    TA_INSPECT_ARRAY_MAX = 100,
    TA_INSPECT_MIN_LINE = 16, /* A string longer than this, and than the line, splits at its newlines. */
    TA_INSPECT_ANCESTORS = TA_INSPECT_DEPTH + 2,
    TA_INSPECT_CIRCULAR = 64, /* Objects marked <ref *n>; more is a LIMIT, never a wrong index. */
    TA_INSPECT_COLUMNS = 15,
};

typedef struct {
    ta_tinyscript_executor *state;
    ta_json_output out;
    uint32_t indentation; /* util.inspect's indentationLvl. */
    uint32_t current_depth; /* currentDepth: the depth of the last container entered. */
    uint64_t ancestors[TA_INSPECT_ANCESTORS];
    uint32_t ancestor_count;
    uint64_t circular[TA_INSPECT_CIRCULAR]; /* The objects referred to again, *1 first. */
    uint32_t circular_count;
} ta_inspect;

/* A container's entries in the buffer: entry i spans offsets[i] to offsets[i + 1], in bytes. */
typedef struct {
    size_t *offsets;
    uint32_t count, capacity;
} ta_inspect_entries;

static bool ta_inspect_ascii(ta_inspect *inspect, const char *text)
{
    return ta_json_ascii(&inspect->out, ta_text(text)) || ta_runtime_error(inspect->state, TA_TINYSCRIPT_LIMIT);
}

static bool ta_inspect_units(ta_inspect *inspect, ta_bytes units)
{
    return ta_json_units(&inspect->out, units) || ta_runtime_error(inspect->state, TA_TINYSCRIPT_LIMIT);
}

static bool ta_inspect_unit(ta_inspect *inspect, uint32_t unit)
{
    uint8_t bytes[2] = {(uint8_t)unit, (uint8_t)(unit >> 8)};
    return ta_inspect_units(inspect, (ta_bytes){bytes, 2});
}

static bool ta_inspect_spaces(ta_inspect *inspect, uint32_t count)
{
    for (uint32_t i = 0; i < count; ++i)
        if (!ta_inspect_unit(inspect, ' ')) return false;
    return true;
}

static uint32_t ta_unit(ta_bytes units, size_t at)
{
    return units.data[2 * at] | ((uint32_t)units.data[2 * at + 1] << 8);
}

static bool ta_units_contain(ta_bytes units, uint32_t unit)
{
    for (size_t i = 0; i < units.length / 2; ++i)
        if (ta_unit(units, i) == unit) return true;
    return false;
}

static bool ta_inspect_decimal(ta_inspect *inspect, uint32_t value)
{
    uint8_t digits[32];
    size_t n = ta_number_ascii((double)value, digits);
    return ta_json_ascii(&inspect->out, (ta_bytes){digits, n}) || ta_runtime_error(inspect->state, TA_TINYSCRIPT_LIMIT);
}

/* strEscape: the string quoted with ' unless it holds one (then ", or ` when it holds " too and
 * no ` or ${), the quote and \ escaped, control units as \b \t \n \f \r or \xHH, and a lone
 * surrogate as \uhhhh. */
static bool ta_inspect_quote(ta_inspect *inspect, ta_bytes units)
{
    static const char hex[] = "0123456789ABCDEF";
    uint32_t quote = '\'';
    size_t length = units.length / 2;
    if (ta_units_contain(units, '\'')) {
        bool template = ta_units_contain(units, '`');
        for (size_t i = 0; i + 1 < length && !template; ++i)
            template = ta_unit(units, i) == '$' && ta_unit(units, i + 1) == '{';
        if (!ta_units_contain(units, '"')) quote = '"';
        else if (!template) quote = '`';
    }
    if (!ta_inspect_unit(inspect, quote)) return false;
    for (size_t i = 0; i < length; ++i) {
        uint32_t unit = ta_unit(units, i);
        bool ok = true;
        if (unit == quote || unit == '\\') {
            ok = ta_inspect_unit(inspect, '\\') && ta_inspect_unit(inspect, unit);
        } else if (unit < 0x20 || (unit >= 0x7f && unit < 0xa0)) {
            const char *named = unit == 8 ? "\\b" : unit == 9 ? "\\t" : unit == 10 ? "\\n" : unit == 12 ? "\\f" : unit == 13 ? "\\r" : NULL;
            char escape[5] = {'\\', 'x', hex[unit >> 4], hex[unit & 15], 0};
            ok = ta_inspect_ascii(inspect, named ? named : escape);
        } else if (unit >= 0xd800 && unit <= 0xdfff) {
            uint32_t next = i + 1 < length ? ta_unit(units, i + 1) : 0;
            if (unit <= 0xdbff && next >= 0xdc00 && next <= 0xdfff) {
                ok = ta_inspect_unit(inspect, unit) && ta_inspect_unit(inspect, next);
                ++i;
            } else {
                static const char lower[] = "0123456789abcdef";
                char escape[7] = {'\\', 'u', lower[unit >> 12], lower[(unit >> 8) & 15], lower[(unit >> 4) & 15], lower[unit & 15], 0};
                ok = ta_inspect_ascii(inspect, escape);
            }
        } else ok = ta_inspect_unit(inspect, unit);
        if (!ok) return false;
    }
    return ta_inspect_unit(inspect, quote);
}

/* A string inside a container: quoted, and, longer than 16 units and than the line, split after
 * each newline into quoted pieces joined by ` +` and a line indented two more. */
static bool ta_inspect_string(ta_inspect *inspect, ta_bytes units)
{
    size_t length = units.length / 2;
    if (length <= TA_INSPECT_MIN_LINE || length + inspect->indentation + 4 <= TA_INSPECT_BREAK || !ta_units_contain(units, '\n'))
        return ta_inspect_quote(inspect, units);
    size_t start = 0;
    for (size_t i = 0; i < length; ++i) {
        if (ta_unit(units, i) != '\n' || i + 1 == length) continue;
        if (!ta_inspect_quote(inspect, (ta_bytes){units.data + 2 * start, 2 * (i + 1 - start)}) ||
            !ta_inspect_ascii(inspect, " +\n") || !ta_inspect_spaces(inspect, inspect->indentation + 2)) return false;
        start = i + 1;
    }
    return ta_inspect_quote(inspect, (ta_bytes){units.data + 2 * start, units.length - 2 * start});
}

/* A string value's units, read into the caller's view; false when the value is no string. A
 * one-unit string's units live in the view itself, so they last as long as it does. */
static bool ta_inspect_text(const ta_inspect *inspect, ta_binary64 value, ta_string_view *view)
{
    return ta_tag_kind(value.bits) == TA_STRING && ta_string_view_at(inspect->state, ta_unpack_scalar(value), view);
}

/* A primitive (quoted: a string inside a container), or String()'s text of a value the formatter
 * does not know yet. */
static bool ta_inspect_primitive(ta_inspect *inspect, ta_binary64 value)
{
    ta_tinyscript_executor *state = inspect->state;
    uint8_t kind = ta_tag_kind(value.bits);
    ta_string_view text;
    if (kind == TA_STRING && ta_inspect_text(inspect, value, &text)) return ta_inspect_string(inspect, text.units);
    if (kind == TA_NUMBER && value.number == 0 && 1 / value.number < 0) return ta_inspect_ascii(inspect, "-0");
    if (kind == TA_SYMBOL) {
        ta_symbol symbol;
        if (!ta_read_symbol(state, ta_unpack_scalar(value), &symbol)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_binary64 description = {.bits = symbol.description};
        return ta_inspect_ascii(inspect, "Symbol(") &&
            (!ta_inspect_text(inspect, description, &text) || ta_inspect_units(inspect, text.units)) && ta_inspect_ascii(inspect, ")");
    }
    if (!ta_value_string(state, value)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_pop(state), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_inspect_units(inspect, view.units) && (kind != TA_BIGINT || ta_inspect_ascii(inspect, "n"));
}

/* A property of an object, by its fixed name. */
typedef struct {
    ta_binary64 object;
    int32_t field;
} ta_inspect_field;

/* A property's value read without effects: a data value, else false for an accessor. */
static bool ta_inspect_lookup(const ta_inspect *inspect, ta_inspect_field property, ta_binary64 *value)
{
    ta_key key = ta_fixed_key(property.field);
    if (!ta_chain_lookup(inspect->state, (ta_key_query){property.object, &key}, &value->bits)) return false;
    ta_accessor_descriptor accessor;
    return !ta_accessor_pair(inspect->state, value->bits, &accessor);
}

/* A function's name, own or inherited, as its units in `storage`; empty when it has none. */
static ta_bytes ta_inspect_name(const ta_inspect *inspect, ta_binary64 function, ta_string_view *storage)
{
    ta_binary64 name;
    if (!ta_inspect_lookup(inspect, (ta_inspect_field){function, TA_FIELD_NAME}, &name) || !ta_inspect_text(inspect, name, storage))
        return (ta_bytes){0};
    return storage->units;
}

static bool ta_inspect_callable(uint8_t kind)
{
    return kind == TA_FUNCTION || kind == TA_NATIVE;
}

/* A function's text (getFunctionBase and getClassBase): [Function: f], [AsyncFunction: f],
 * [GeneratorFunction (anonymous)], [class A], [class B extends A]. */
static bool ta_inspect_function(ta_inspect *inspect, ta_binary64 function)
{
    ta_tinyscript_executor *state = inspect->state;
    uint8_t callable = ta_tag_kind(function.bits) == TA_FUNCTION ? ta_function_info(state, function).callable_kind : 0;
    ta_string_view name_text, super_text;
    ta_bytes name = ta_inspect_name(inspect, function, &name_text);
    if (callable == TA_JS_CLASS || callable == TA_JS_DERIVED) {
        if (!ta_inspect_ascii(inspect, "[class ") ||
            !(name.length ? ta_inspect_units(inspect, name) : ta_inspect_ascii(inspect, "(anonymous)"))) return false;
        ta_binary64 parent;
        if (!ta_parent_of(state, function, &parent)) return false;
        ta_bytes super_name = ta_inspect_callable(ta_tag_kind(parent.bits)) ? ta_inspect_name(inspect, parent, &super_text) : (ta_bytes){0};
        if (super_name.length && (!ta_inspect_ascii(inspect, " extends ") || !ta_inspect_units(inspect, super_name))) return false;
        return ta_inspect_ascii(inspect, "]");
    }
    const char *type = callable == TA_JS_GENERATOR ? "[GeneratorFunction" : callable == TA_JS_ASYNC ? "[AsyncFunction" :
        callable == TA_JS_ASYNC_GENERATOR ? "[AsyncGeneratorFunction" : "[Function";
    if (!ta_inspect_ascii(inspect, type)) return false;
    if (!name.length) return ta_inspect_ascii(inspect, " (anonymous)]");
    return ta_inspect_ascii(inspect, ": ") && ta_inspect_units(inspect, name) && ta_inspect_ascii(inspect, "]");
}

/* An error's text without a stack (formatError with Error.prototype.toString's text): [Name:
 * message], [Name] or [message]. */
static bool ta_inspect_error(ta_inspect *inspect, ta_binary64 error)
{
    ta_binary64 field;
    ta_string_view name_text, message_text;
    ta_bytes name = ta_text("E\0r\0r\0o\0r\0"), message = {0};
    name.length = 10;
    if (ta_inspect_lookup(inspect, (ta_inspect_field){error, TA_FIELD_NAME}, &field) && ta_tag_kind(field.bits) != TA_VOID)
        name = ta_inspect_text(inspect, field, &name_text) ? name_text.units : (ta_bytes){0};
    if (ta_inspect_lookup(inspect, (ta_inspect_field){error, TA_FIELD_MESSAGE}, &field) && ta_inspect_text(inspect, field, &message_text))
        message = message_text.units;
    return ta_inspect_ascii(inspect, "[") && ta_inspect_units(inspect, name) &&
        (!name.length || !message.length || ta_inspect_ascii(inspect, ": ")) && ta_inspect_units(inspect, message) &&
        ta_inspect_ascii(inspect, "]");
}

static bool ta_inspect_value(ta_inspect *inspect, ta_binary64 value, uint32_t recurse);

/* A property's name (formatProperty): a key that is an identifier as it is, [Symbol(s)],
 * ['__proto__'], any other quoted. */
static bool ta_inspect_key(ta_inspect *inspect, const ta_key *key)
{
    ta_tinyscript_executor *state = inspect->state;
    if (key->type == TA_SYMBOL)
        return ta_inspect_ascii(inspect, "[") && ta_inspect_primitive(inspect, ta_pack_value(TA_SYMBOL, key->value)) &&
            ta_inspect_ascii(inspect, "]");
    if (key->type == TA_NUMBER) {
        uint8_t digits[32];
        size_t n = ta_number_ascii(key->value, digits);
        return ta_inspect_ascii(inspect, "'") && (ta_json_ascii(&inspect->out, (ta_bytes){digits, n}) ||
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT)) && ta_inspect_ascii(inspect, "'");
    }
    ta_string_view view;
    if (!ta_string_view_at(state, key->value, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t length = view.units.length / 2;
    bool identifier = length > 0;
    for (size_t i = 0; i < length && identifier; ++i) {
        uint32_t unit = ta_unit(view.units, i);
        identifier = (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z') || unit == '_' || (i && unit >= '0' && unit <= '9');
    }
    if (identifier && length == 9 && ta_equals_ascii(view.units, ta_text("__proto__"))) return ta_inspect_ascii(inspect, "['__proto__']");
    return identifier ? ta_inspect_units(inspect, view.units) : ta_inspect_quote(inspect, view.units);
}

/* A property's value: [Getter], [Setter], [Getter/Setter] for an accessor, else the value, two
 * more spaces in. */
static bool ta_inspect_member(ta_inspect *inspect, uint64_t bits, uint32_t recurse)
{
    ta_accessor_descriptor accessor;
    if (ta_accessor_pair(inspect->state, bits, &accessor)) {
        bool get = ta_tag_kind(accessor.get.bits) != TA_VOID, set = ta_tag_kind(accessor.set.bits) != TA_VOID;
        return ta_inspect_ascii(inspect, get && set ? "[Getter/Setter]" : get ? "[Getter]" : set ? "[Setter]" : "undefined");
    }
    inspect->indentation += 2;
    bool ok = ta_inspect_value(inspect, (ta_binary64){.bits = bits}, recurse);
    inspect->indentation -= 2;
    return ok;
}

/* Starts an entry: its offset kept. */
static bool ta_inspect_entry(ta_inspect *inspect, ta_inspect_entries *entries)
{
    if (entries->count + 1 >= entries->capacity) return ta_runtime_error(inspect->state, TA_TINYSCRIPT_TRAP);
    entries->offsets[entries->count++] = inspect->out.text.length;
    return true;
}

static size_t ta_entry_units(const ta_inspect_entries *entries, uint32_t i)
{
    return (entries->offsets[i + 1] - entries->offsets[i]) / 2;
}

/* What a container composes around its entries (reduceToSingleString): the text before its
 * opening brace (a function's or an error's, the <ref *n> mark), the opening and closing brace,
 * and whether it is an array, whose short entries line up in columns. */
typedef struct {
    size_t base, opening, end; /* Byte offsets of the base and the opening brace, written after the entries. */
    const char *closing;
    bool array, numbers; /* numbers: every entry a number or a bigint, padded at its start in a column. */
    uint32_t recurse;
} ta_inspect_layout;

/* Copies the buffer's units [from, from + bytes) to its end. */
static bool ta_inspect_copy(ta_inspect *inspect, size_t from, size_t bytes)
{
    if (!bytes) return true;
    ta_json_output *out = &inspect->out;
    size_t at = out->text.length;
    for (size_t i = 0; i < bytes; i += 2) if (!ta_inspect_unit(inspect, 0)) return false;
    for (size_t i = 0; i < bytes; ++i) out->text.data[at + i] = out->text.data[from + i];
    return true;
}

/* groupArrayElements: more than six entries, none long, in as many columns as fit a square
 * (about 2.5 times as high as wide), at most 15, each column as wide as its widest entry, numbers
 * padded at their start; the rows replace the entries, fewer than they were (the entries stay
 * one a line otherwise). */
static bool ta_inspect_group(ta_inspect *inspect, ta_inspect_entries *entries, const ta_inspect_layout *layout)
{
    uint32_t count = entries->count, data = count;
    size_t total = 0, max = 0;
    /* A last "... more items" is not lined up. */
    if (count && ta_entry_units(entries, count - 1) >= 4 &&
        inspect->out.text.data[entries->offsets[count - 1]] == '.' && inspect->out.text.data[entries->offsets[count - 1] + 2] == '.') --data;
    for (uint32_t i = 0; i < data; ++i) {
        size_t length = ta_entry_units(entries, i);
        total += length + 2;
        if (length > max) max = length;
    }
    size_t actual = max + 2;
    if (!(actual * 3 + inspect->indentation < TA_INSPECT_BREAK && ((double)total / (double)actual > 5 || max <= 6))) return true;
    double bias = ta_square_root((double)actual - (double)total / (double)count);
    double biased = (double)actual - 3 - bias;
    if (biased < 1) biased = 1;
    double square = ta_square_root(2.5 * biased * (double)data) / biased;
    uint32_t columns = (uint32_t)ta_round_integral(TA_OP_F64_FLOOR, square + 0.5);
    uint32_t fit = (uint32_t)((TA_INSPECT_BREAK - inspect->indentation) / actual);
    if (fit < columns) columns = fit;
    if (TA_INSPECT_COMPACT * 4 < columns) columns = TA_INSPECT_COMPACT * 4;
    if (TA_INSPECT_COLUMNS < columns) columns = TA_INSPECT_COLUMNS;
    if (columns <= 1) return true;
    size_t widths[TA_INSPECT_COLUMNS]; /* maxLineLength: a column's widest entry and its ", ". */
    for (uint32_t column = 0; column < columns; ++column) {
        size_t width = 0;
        for (uint32_t j = column; j < data; j += columns)
            if (ta_entry_units(entries, j) > width) width = ta_entry_units(entries, j);
        widths[column] = width + 2;
    }
    /* The rows, written behind the entries, become the entries. */
    uint32_t rows = (data + columns - 1) / columns + (data < count);
    size_t *offsets = ta_allocate(ta_heap_arena(inspect->state), (size_t)(rows + 1) * sizeof *offsets, _Alignof(size_t));
    if (!offsets) return ta_runtime_error(inspect->state, TA_TINYSCRIPT_LIMIT);
    uint32_t row = 0;
    for (uint32_t i = 0; i < data; i += columns, ++row) {
        offsets[row] = inspect->out.text.length;
        uint32_t last = i + columns < data ? i + columns : data;
        /* Each entry but the row's last with its ", ", padded to its column's width, at its start
         * for numbers, else at its end; the last padded at its start for numbers only. */
        for (uint32_t j = i; j < last; ++j) {
            bool final = j + 1 == last;
            size_t length = ta_entry_units(entries, j) + (final ? 0 : 2), width = widths[j - i] - (final ? 2 : 0);
            uint32_t pad = width > length ? (uint32_t)(width - length) : 0;
            if (layout->numbers && !ta_inspect_spaces(inspect, pad)) return false;
            if (!ta_inspect_copy(inspect, entries->offsets[j], 2 * ta_entry_units(entries, j)) ||
                (!final && !ta_inspect_ascii(inspect, ", "))) return false;
            if (!layout->numbers && !final && !ta_inspect_spaces(inspect, pad)) return false;
        }
    }
    if (data < count) {
        offsets[row++] = inspect->out.text.length;
        if (!ta_inspect_copy(inspect, entries->offsets[data], 2 * ta_entry_units(entries, data))) return false;
    }
    offsets[row] = inspect->out.text.length;
    *entries = (ta_inspect_entries){offsets, row, row + 1};
    return true;
}

/* The container's text, composed behind its entries and moved to where they start: on one line
 * when it is one of the three innermost levels and fits, else one entry (or row) a line. */
static bool ta_inspect_compose(ta_inspect *inspect, ta_inspect_entries *entries, const ta_inspect_layout *layout)
{
    size_t region = entries->count ? entries->offsets[0] : layout->base;
    size_t base = (layout->opening - layout->base) / 2, opening = (layout->end - layout->opening) / 2;
    uint32_t count = entries->count;
    if (layout->array && count > 6 && !ta_inspect_group(inspect, entries, layout)) return false;
    bool grouped = entries->count != count;
    bool single = false;
    if (inspect->current_depth - layout->recurse < TA_INSPECT_COMPACT && !grouped) {
        size_t total = entries->count + (entries->count + inspect->indentation + opening + base + 10);
        single = total + entries->count <= TA_INSPECT_BREAK;
        for (uint32_t i = 0; single && i < entries->count; ++i) {
            total += ta_entry_units(entries, i);
            single = total <= TA_INSPECT_BREAK;
        }
        for (uint32_t i = 0; single && i < entries->count; ++i)
            single = !ta_units_contain((ta_bytes){inspect->out.text.data + entries->offsets[i], 2 * ta_entry_units(entries, i)}, '\n');
    }
    size_t composed = inspect->out.text.length;
    if (base && (!ta_inspect_copy(inspect, layout->base, 2 * base) || !ta_inspect_ascii(inspect, " "))) return false;
    if (!ta_inspect_copy(inspect, layout->opening, 2 * opening)) return false;
    for (uint32_t i = 0; i < entries->count; ++i) {
        if (single) {
            if (!ta_inspect_ascii(inspect, i ? ", " : " ")) return false;
        } else if (!ta_inspect_ascii(inspect, i ? ",\n" : "\n") || !ta_inspect_spaces(inspect, inspect->indentation + 2)) return false;
        if (!ta_inspect_copy(inspect, entries->offsets[i], 2 * ta_entry_units(entries, i))) return false;
    }
    if (single ? !ta_inspect_ascii(inspect, " ") : (!ta_inspect_ascii(inspect, "\n") || !ta_inspect_spaces(inspect, inspect->indentation)))
        return false;
    if (!ta_inspect_ascii(inspect, layout->closing)) return false;
    size_t bytes = inspect->out.text.length - composed;
    uint8_t *data = inspect->out.text.data;
    for (size_t i = 0; i < bytes; ++i) data[region + i] = data[composed + i];
    inspect->out.text.length = region + bytes;
    return true;
}

/* An array's elements (formatArray and formatSpecialArray): the first hundred entries, a run of
 * holes one entry, then "... n more items" or the holes left. */
typedef struct {
    const ta_own_source *own;
    const ta_property_order *order;
    double length;
    uint32_t recurse;
    bool numbers; /* Left true when every element is a number or a bigint, with no hole. */
    const ta_ordered_table *table; /* A Map's or a Set's entries. */
    ta_binary64 value; /* The container itself: a promise, an ArrayBuffer. */
    unsigned kind; /* Its kind (TA_INSPECT_*). */
} ta_inspect_array;

static bool ta_inspect_holes(ta_inspect *inspect, ta_inspect_entries *entries, double holes)
{
    return ta_inspect_entry(inspect, entries) && ta_inspect_ascii(inspect, "<") && ta_inspect_decimal(inspect, (uint32_t)holes) &&
        ta_inspect_ascii(inspect, holes > 1 ? " empty items>" : " empty item>");
}

static bool ta_inspect_elements(ta_inspect *inspect, ta_inspect_entries *entries, ta_inspect_array *array)
{
    double index = 0;
    uint32_t slot = 0;
    for (; slot < array->order->count && entries->count < TA_INSPECT_ARRAY_MAX; ++slot) {
        ta_map_pair pair;
        if (!ta_own_slot_value(inspect->state, (ta_own_position){array->own, ta_ordered_slot(array->own, array->order, slot)}, &pair)) return false;
        if (ta_own_group(&pair.key, TA_INTRINSIC_REFLECT_KEYS) != TA_INDEX_KEY) break;
        if (pair.key.value != index) {
            array->numbers = false;
            if (!ta_inspect_holes(inspect, entries, pair.key.value - index)) return false;
            index = pair.key.value;
            if (entries->count == TA_INSPECT_ARRAY_MAX) break;
        }
        uint8_t kind = ta_tag_kind(pair.value);
        if (kind != TA_NUMBER && kind != TA_BIGINT) array->numbers = false;
        if (!ta_inspect_entry(inspect, entries) || !ta_inspect_member(inspect, pair.value, array->recurse)) return false;
        ++index;
    }
    double left = array->length - index;
    if (left <= 0) return true;
    if (entries->count < TA_INSPECT_ARRAY_MAX) {
        array->numbers = false;
        return ta_inspect_holes(inspect, entries, left);
    }
    return ta_inspect_entry(inspect, entries) && ta_inspect_ascii(inspect, "... ") && ta_inspect_decimal(inspect, (uint32_t)left) &&
        ta_inspect_ascii(inspect, left > 1 ? " more items" : " more item");
}

/* The kinds of value the formatter knows (formatRaw's branches); any other keeps its String() text. */
enum {
    TA_INSPECT_OTHER, TA_INSPECT_ARRAY, TA_INSPECT_OBJECT, TA_INSPECT_ARGUMENTS, TA_INSPECT_FUNCTION, TA_INSPECT_ERROR,
    TA_INSPECT_REGEXP, TA_INSPECT_DATE, TA_INSPECT_BOXED, TA_INSPECT_MAP, TA_INSPECT_SET, TA_INSPECT_WEAK_MAP,
    TA_INSPECT_WEAK_SET, TA_INSPECT_PROMISE, TA_INSPECT_TYPED, TA_INSPECT_BUFFER, TA_INSPECT_KINDS
};

/* The name getPrefix falls back on (a null prototype's, the one a plain value's constructor has);
 * a typed array's is its element type's. */
static const char *const ta_inspect_fallbacks[TA_INSPECT_KINDS] = {
    [TA_INSPECT_OTHER] = "Object", [TA_INSPECT_ARRAY] = "Array", [TA_INSPECT_OBJECT] = "Object",
    [TA_INSPECT_ARGUMENTS] = "Object", [TA_INSPECT_FUNCTION] = "Function", [TA_INSPECT_ERROR] = "Error",
    [TA_INSPECT_REGEXP] = "RegExp", [TA_INSPECT_DATE] = "Date", [TA_INSPECT_BOXED] = "Object", [TA_INSPECT_MAP] = "Map",
    [TA_INSPECT_SET] = "Set", [TA_INSPECT_WEAK_MAP] = "WeakMap", [TA_INSPECT_WEAK_SET] = "WeakSet",
    [TA_INSPECT_PROMISE] = "Promise", [TA_INSPECT_TYPED] = "Uint8Array", [TA_INSPECT_BUFFER] = "ArrayBuffer",
};

static unsigned ta_inspect_table_kind(uint8_t kind)
{
    return kind == TA_MAP ? TA_INSPECT_MAP : kind == TA_SET ? TA_INSPECT_SET : kind == TA_WEAK_MAP ? TA_INSPECT_WEAK_MAP :
        kind == TA_WEAK_SET ? TA_INSPECT_WEAK_SET : kind == TA_ITERATOR || kind == TA_WEAK_REF ? TA_INSPECT_OBJECT : TA_INSPECT_OTHER;
}

static unsigned ta_inspect_kind(const ta_inspect *inspect, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_ARRAY) return TA_INSPECT_ARRAY;
    if (ta_inspect_callable(kind)) return TA_INSPECT_FUNCTION;
    if (kind != TA_RECORD) return ta_inspect_table_kind(kind);
    const ta_object *object = ta_object_at(inspect->state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object) return TA_INSPECT_OTHER;
    if (object->value.ordinary.error) return TA_INSPECT_ERROR;
    if (object->value.ordinary.regexp) return TA_INSPECT_REGEXP;
    switch (object->value.ordinary.brand) {
        case TA_BRAND_ARGUMENTS: return TA_INSPECT_ARGUMENTS;
        case TA_BRAND_DATE: return TA_INSPECT_DATE;
        case TA_BRAND_PROMISE: return TA_INSPECT_PROMISE;
        case TA_BRAND_UINT8ARRAY: return TA_INSPECT_TYPED;
        case TA_BRAND_ARRAYBUFFER: return TA_INSPECT_BUFFER;
        case TA_BRAND_COLLECTION: {
            unsigned table = ta_inspect_table_kind(ta_tag_kind(ta_collection_value(inspect->state, value).bits));
            return table == TA_INSPECT_OTHER ? TA_INSPECT_OBJECT : table;
        }
        case TA_BRAND_NONE: return object->value.ordinary.boxed ? TA_INSPECT_BOXED : TA_INSPECT_OBJECT;
        default: return TA_INSPECT_OBJECT;
    }
}

/* What a value's prototype chain says of it: its constructor's name ("Object" when none names
 * one) or a null prototype, and its Symbol.toStringTag: a string found as data, not an own
 * enumerable property (a getter's is not read, but a typed array's, which names its element type). */
typedef struct {
    ta_bytes name, tag;
    ta_string_view name_text, tag_text; /* What name and tag point into when the chain gave them. */
    const char *fallback;
    unsigned kind; /* The value's kind (TA_INSPECT_*). */
    bool null_prototype, typed;
} ta_inspect_class;

static bool ta_inspect_is(ta_bytes units, const char *ascii)
{
    return ta_equals_ascii(units, ta_text(ascii));
}

static bool ta_inspect_class_of(ta_inspect *inspect, ta_binary64 value, ta_inspect_class *class)
{
    ta_binary64 parent, constructor, tag;
    if (!ta_parent_of(inspect->state, value, &parent)) return false;
    class->null_prototype = ta_tag_kind(parent.bits) == TA_NULL;
    bool record = ta_tag_kind(value.bits) == TA_RECORD;
    if (!class->null_prototype && ta_inspect_lookup(inspect, (ta_inspect_field){parent, TA_FIELD_CONSTRUCTOR}, &constructor) &&
        ta_inspect_callable(ta_tag_kind(constructor.bits))) {
        ta_bytes found = ta_inspect_name(inspect, constructor, &class->name_text);
        if (found.length) class->name = found;
    }
    /* The chain is searched from the value when it is a record, else from its prototype. */
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    ta_accessor_descriptor accessor;
    if (!class->typed && (record || !class->null_prototype) &&
        ta_chain_lookup(inspect->state, (ta_key_query){record ? value : parent, &key}, &tag.bits) &&
        !ta_accessor_pair(inspect->state, tag.bits, &accessor) &&
        ta_inspect_text(inspect, tag, &class->tag_text))
        class->tag = class->tag_text.units;
    return true;
}

/* Whether getPrefix shows the tag: one that is not the constructor's name (or, for a null
 * prototype, the fallback's). */
static bool ta_inspect_tagged(const ta_inspect_class *class)
{
    if (class->typed) return !class->null_prototype && !ta_inspect_is(class->name, class->fallback);
    if (!class->tag.length) return false;
    if (class->null_prototype) return !ta_inspect_is(class->tag, class->fallback);
    if (class->tag.length != class->name.length) return true;
    for (size_t i = 0; i < class->tag.length; ++i)
        if (class->tag.data[i] != class->name.data[i]) return true;
    return false;
}

static bool ta_inspect_tag(ta_inspect *inspect, const ta_inspect_class *class)
{
    return class->typed ? ta_inspect_ascii(inspect, class->fallback) : ta_inspect_units(inspect, class->tag);
}

/* The size a prefix shows: "(3)", none for a negative one. */
static bool ta_inspect_size(ta_inspect *inspect, double size)
{
    return size < 0 || (ta_inspect_ascii(inspect, "(") && ta_inspect_decimal(inspect, (uint32_t)size) && ta_inspect_ascii(inspect, ")"));
}

/* getPrefix: "Order ", "Array(3) ", "Ledger(1) [Map] ", "[Object: null prototype] ". */
static bool ta_inspect_prefix(ta_inspect *inspect, const ta_inspect_class *class, double size)
{
    bool tagged = ta_inspect_tagged(class);
    if (class->null_prototype) {
        if (!ta_inspect_ascii(inspect, "[") || !ta_inspect_ascii(inspect, class->fallback) || !ta_inspect_size(inspect, size) ||
            !ta_inspect_ascii(inspect, ": null prototype] ")) return false;
    } else if (!ta_inspect_units(inspect, class->name) || !ta_inspect_size(inspect, size) || !ta_inspect_ascii(inspect, " "))
        return false;
    return !tagged || (ta_inspect_ascii(inspect, "[") && ta_inspect_tag(inspect, class) && ta_inspect_ascii(inspect, "] "));
}

/* Whether a value of the kind shows its prefix: always for a collection, a promise, a typed array
 * and an ArrayBuffer; for any other, when its constructor or its tag is not the plain one. */
static bool ta_inspect_prefixed(unsigned kind, const ta_inspect_class *class)
{
    if (kind >= TA_INSPECT_MAP) return true;
    return class->null_prototype || ta_inspect_tagged(class) || !ta_inspect_is(class->name, class->fallback);
}

/* A boxed primitive's text: [Number: 3], [String: 'ab'], [Number (Weight): 3] [Tag]. */
static bool ta_inspect_boxed(ta_inspect *inspect, ta_binary64 value, const ta_inspect_class *class)
{
    const ta_record *record = ta_record_at(inspect->state, ta_unpack_scalar(value));
    ta_binary64 primitive = ((const ta_boxed_record *)record)->primitive;
    uint8_t kind = ta_tag_kind(primitive.bits);
    const char *type = kind == TA_STRING ? "String" : kind == TA_BOOLEAN ? "Boolean" : kind == TA_BIGINT ? "BigInt" :
        kind == TA_SYMBOL ? "Symbol" : "Number";
    if (!ta_inspect_ascii(inspect, "[") || !ta_inspect_ascii(inspect, type)) return false;
    if (class->null_prototype ? !ta_inspect_ascii(inspect, " (null prototype)") :
        !ta_inspect_is(class->name, type) && (!ta_inspect_ascii(inspect, " (") || !ta_inspect_units(inspect, class->name) || !ta_inspect_ascii(inspect, ")")))
        return false;
    if (!ta_inspect_ascii(inspect, ": ") || !ta_inspect_primitive(inspect, primitive) || !ta_inspect_ascii(inspect, "]")) return false;
    return !ta_inspect_tagged(class) || (ta_inspect_ascii(inspect, " [") && ta_inspect_units(inspect, class->tag) && ta_inspect_ascii(inspect, "]"));
}

/* The text before a container's brace that is its whole text when it has no entries: a function's,
 * an error's, a boxed primitive's, a RegExp's /source/flags and a Date's ISO text, with the prefix
 * of a subclass. */
static bool ta_inspect_base(ta_inspect *inspect, ta_binary64 value, const ta_inspect_class *class)
{
    ta_tinyscript_executor *state = inspect->state;
    unsigned kind = class->kind;
    if (kind == TA_INSPECT_FUNCTION) return ta_inspect_function(inspect, value);
    if (kind == TA_INSPECT_ERROR) return ta_inspect_error(inspect, value);
    if (kind == TA_INSPECT_BOXED) return ta_inspect_boxed(inspect, value, class);
    if (ta_inspect_prefixed(kind, class) && !ta_inspect_prefix(inspect, class, -1)) return false;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (kind == TA_INSPECT_REGEXP) {
        ta_string_view text;
        uint32_t regexp = object->value.ordinary.regexp;
        ta_binary64 source = {.bits = ta_regexp_fact(state, regexp, TA_REGEXP_FACT_SOURCE)};
        ta_binary64 flags = {.bits = ta_regexp_fact(state, regexp, TA_REGEXP_FACT_FLAGS)};
        if (!ta_inspect_ascii(inspect, "/") || (ta_inspect_text(inspect, source, &text) && !ta_inspect_units(inspect, text.units)) ||
            !ta_inspect_ascii(inspect, "/")) return false;
        return !ta_inspect_text(inspect, flags, &text) || ta_inspect_units(inspect, text.units);
    }
    double time = ((const ta_boxed_record *)object->value.ordinary.record)->primitive.number;
    if (!ta_date_string(state, time, TA_DATE_PART_ISO)) return false;
    ta_string_view view;
    if (!ta_string_view_at(state, ta_unpack_scalar(ta_pop_slot(state)), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_inspect_units(inspect, view.units);
}

/* Whether a key is one the formatter lists: an enumerable own string or symbol key; an array's,
 * a typed array's and a boxed string's indices are its elements. */
static bool ta_inspect_listed(const ta_key *key, bool indexed)
{
    unsigned group = ta_own_group(key, TA_INTRINSIC_REFLECT_KEYS);
    return group != TA_SKIP_KEY && !key->hidden && !(indexed && group == TA_INDEX_KEY);
}

static uint32_t ta_inspect_mark(ta_inspect *inspect, uint64_t bits)
{
    for (uint32_t i = 0; i < inspect->circular_count; ++i)
        if (inspect->circular[i] == bits) return i + 1;
    return 0;
}

static bool ta_inspect_more(ta_inspect *inspect, ta_inspect_entries *entries, double left)
{
    return ta_inspect_entry(inspect, entries) && ta_inspect_ascii(inspect, "... ") && ta_inspect_decimal(inspect, (uint32_t)left) &&
        ta_inspect_ascii(inspect, left > 1 ? " more items" : " more item");
}
/* formatMap and formatSet: the first hundred entries, k => v or v, then "... n more items". The
 * slots are in insertion order; a deleted one has no key type. A dense table's keys are its
 * slots' indices, 0 to size - 1, with no entries. */
static bool ta_inspect_table(ta_inspect *inspect, ta_inspect_entries *entries, const ta_inspect_array *table_entries)
{
    const ta_ordered_table *table = table_entries->table;
    uint32_t shown = 0, slots = table->dense ? table->size : table->used;
    for (uint32_t slot = 0; slot < slots && shown < TA_INSPECT_ARRAY_MAX; ++slot) {
        ta_binary64 key = ta_pack_value(TA_NUMBER, slot);
        if (!table->dense) {
            if (!table->entries[slot].key.type) continue;
            key = ta_pack_value(table->entries[slot].key.type, table->entries[slot].key.value);
        }
        if (!ta_inspect_entry(inspect, entries) || !ta_inspect_member(inspect, key.bits, table_entries->recurse)) return false;
        if (table->mapped && (!ta_inspect_ascii(inspect, " => ") || !ta_inspect_member(inspect, table->values[slot], table_entries->recurse)))
            return false;
        ++shown;
    }
    return shown == table->size || ta_inspect_more(inspect, entries, table->size - shown);
}

/* formatPromise: <pending>, the value, or <rejected> and the reason. */
static bool ta_inspect_promise(ta_inspect *inspect, ta_inspect_entries *entries, const ta_inspect_array *promise)
{
    ta_promise_settlement settlement;
    if (!ta_promise_settled_state(inspect->state, promise->value, &settlement)) return ta_runtime_error(inspect->state, TA_TINYSCRIPT_TRAP);
    if (!ta_inspect_entry(inspect, entries)) return false;
    if (!settlement.state) return ta_inspect_ascii(inspect, "<pending>");
    return (settlement.state == 1 || ta_inspect_ascii(inspect, "<rejected> ")) && ta_inspect_member(inspect, settlement.result.bits, promise->recurse);
}

/* formatArrayBuffer: [Uint8Contents]: <00 ff ...> of its first hundred bytes, and [byteLength]. */
static bool ta_inspect_buffer(ta_inspect *inspect, ta_inspect_entries *entries, ta_binary64 value)
{
    static const char hex[] = "0123456789abcdef";
    const ta_object *object = ta_object_at(inspect->state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    const ta_buffer_box *box = (const ta_buffer_box *)object->value.ordinary.record;
    const uint8_t *bytes = box->store ? ta_handle_slot(inspect->state, box->store)->value.string.storage->data : NULL;
    uint32_t shown = box->length < TA_INSPECT_ARRAY_MAX ? box->length : TA_INSPECT_ARRAY_MAX;
    if (!ta_inspect_entry(inspect, entries) || !ta_inspect_ascii(inspect, "[Uint8Contents]: <")) return false;
    for (uint32_t i = 0; i < shown; ++i) {
        char digits[3] = {hex[bytes[i] >> 4], hex[bytes[i] & 15], 0};
        if ((i && !ta_inspect_ascii(inspect, " ")) || !ta_inspect_ascii(inspect, digits)) return false;
    }
    if (shown < box->length && (!ta_inspect_ascii(inspect, " ... ") || !ta_inspect_decimal(inspect, box->length - shown) ||
        !ta_inspect_ascii(inspect, box->length - shown > 1 ? " more bytes" : " more byte"))) return false;
    return ta_inspect_ascii(inspect, ">") && ta_inspect_entry(inspect, entries) && ta_inspect_ascii(inspect, "[byteLength]: ") &&
        ta_inspect_decimal(inspect, box->length);
}

/* The entries a kind lists before its properties. */
static bool ta_inspect_inner(ta_inspect *inspect, ta_inspect_entries *entries, ta_inspect_array *inner)
{
    switch (inner->kind) {
        case TA_INSPECT_ARRAY: case TA_INSPECT_TYPED: return ta_inspect_elements(inspect, entries, inner);
        case TA_INSPECT_MAP: case TA_INSPECT_SET: return ta_inspect_table(inspect, entries, inner);
        case TA_INSPECT_WEAK_MAP: case TA_INSPECT_WEAK_SET:
            return ta_inspect_entry(inspect, entries) && ta_inspect_ascii(inspect, "<items unknown>");
        case TA_INSPECT_PROMISE: return ta_inspect_promise(inspect, entries, inner);
        case TA_INSPECT_BUFFER: return ta_inspect_buffer(inspect, entries, inner->value);
        default: return true;
    }
}

/* Whether a kind's text is a base before any brace (formatRaw's base). */
static bool ta_inspect_has_base(unsigned kind)
{
    return kind == TA_INSPECT_FUNCTION || kind == TA_INSPECT_ERROR || kind == TA_INSPECT_REGEXP || kind == TA_INSPECT_DATE ||
        kind == TA_INSPECT_BOXED;
}

/* formatRaw: a container's entries, then the text around them; past depth 2 its name alone. */
static bool ta_inspect_container(ta_inspect *inspect, ta_binary64 value, uint32_t recurse)
{
    ta_tinyscript_executor *state = inspect->state;
    unsigned kind = ta_inspect_kind(inspect, value);
    if (kind == TA_INSPECT_OTHER) return ta_inspect_primitive(inspect, value);
    ta_own_source own = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, value, &own)) return ta_inspect_primitive(inspect, value);
    if (!ta_order_properties(state, (ta_own_listing){&own, TA_INTRINSIC_REFLECT_KEYS}, &order)) return false;
    bool typed = kind == TA_INSPECT_TYPED, brackets = kind == TA_INSPECT_ARRAY || typed;
    ta_inspect_class class = {.name = {(const uint8_t *)"O\0b\0j\0e\0c\0t\0", 12}, .fallback = ta_inspect_fallbacks[kind], .kind = kind, .typed = typed};
    if (typed) class.fallback = ta_typedarray_name(ta_record_at(state, ta_unpack_scalar(value)));
    if (!ta_inspect_class_of(inspect, value, &class)) return false;
    bool indexed = brackets || kind == TA_INSPECT_BOXED;
    ta_key tag_key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    uint32_t keys = 0;
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair pair = ta_ordered_own_slot(&own, &order, i);
        if (!ta_inspect_listed(&pair.key, indexed)) continue;
        ++keys;
        if (pair.key.type == TA_SYMBOL && pair.key.value == tag_key.value) class.tag = (ta_bytes){0};
    }
    ta_inspect_array inner = {.own = &own, .order = &order, .recurse = recurse + 1, .numbers = brackets, .value = value, .kind = kind};
    double size = -1;
    if (kind == TA_INSPECT_ARRAY) inner.length = size = ta_array_at(state, ta_unpack_scalar(value))->length;
    else if (typed) inner.length = size = own.indices;
    else if (kind >= TA_INSPECT_MAP && kind <= TA_INSPECT_WEAK_SET) {
        ta_binary64 collection = ta_collection_value(state, value);
        inner.table = ta_table_at(state, ta_unpack_scalar(collection), ta_tag_kind(collection.bits));
        if (!inner.table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (kind <= TA_INSPECT_SET) size = inner.table->size;
    }
    bool prefixed = ta_inspect_prefixed(kind, &class);
    /* What is written when there is nothing inside, or past the depth. */
    if (keys == 0 && (ta_inspect_has_base(kind) || size == 0 || kind == TA_INSPECT_OBJECT || kind == TA_INSPECT_ARGUMENTS)) {
        if (ta_inspect_has_base(kind)) return ta_inspect_base(inspect, value, &class);
        if (kind == TA_INSPECT_ARGUMENTS) return ta_inspect_ascii(inspect, "[Arguments] {}");
        if (prefixed && !ta_inspect_prefix(inspect, &class, kind == TA_INSPECT_OBJECT ? -1 : size)) return false;
        return ta_inspect_ascii(inspect, brackets ? "[]" : "{}");
    }
    if (recurse > TA_INSPECT_DEPTH) {
        if (kind == TA_INSPECT_REGEXP || kind == TA_INSPECT_DATE) return ta_inspect_base(inspect, value, &class);
        if (class.null_prototype) return ta_inspect_ascii(inspect, brackets ? "[Array: null prototype]" : "[Object: null prototype]");
        return ta_inspect_ascii(inspect, "[") && ta_inspect_units(inspect, class.name) &&
            (!ta_inspect_tagged(&class) || (ta_inspect_ascii(inspect, " [") && ta_inspect_tag(inspect, &class) && ta_inspect_ascii(inspect, "]"))) &&
            ta_inspect_ascii(inspect, "]");
    }
    if (inspect->ancestor_count == TA_INSPECT_ANCESTORS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    inspect->ancestors[inspect->ancestor_count++] = value.bits;
    inspect->current_depth = ++recurse;
    uint32_t capacity = keys + TA_INSPECT_ARRAY_MAX + 3;
    ta_inspect_entries entries = {ta_allocate(ta_heap_arena(state), (size_t)capacity * sizeof(size_t), _Alignof(size_t)), 0, capacity};
    if (!entries.offsets) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (!ta_inspect_inner(inspect, &entries, &inner)) return false;
    bool numbers = inner.numbers;
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair pair = ta_ordered_own_slot(&own, &order, i);
        if (!ta_inspect_listed(&pair.key, indexed)) continue;
        numbers = false;
        if (!ta_inspect_entry(inspect, &entries) || !ta_inspect_key(inspect, &pair.key) || !ta_inspect_ascii(inspect, ": ") ||
            !ta_inspect_member(inspect, pair.value, recurse)) return false;
    }
    entries.offsets[entries.count] = inspect->out.text.length;
    --inspect->ancestor_count;
    /* The text before the opening brace: the <ref *n> mark of an object referred to inside it,
     * then the kind's base. */
    ta_inspect_layout layout = {.base = inspect->out.text.length, .closing = brackets ? "]" : "}", .array = brackets,
        .numbers = numbers, .recurse = recurse};
    uint32_t mark = ta_inspect_mark(inspect, value.bits);
    if (mark && (!ta_inspect_ascii(inspect, "<ref *") || !ta_inspect_decimal(inspect, mark) || !ta_inspect_ascii(inspect, ">"))) return false;
    if (ta_inspect_has_base(kind) && ((mark && !ta_inspect_ascii(inspect, " ")) || !ta_inspect_base(inspect, value, &class)))
        return false;
    layout.opening = inspect->out.text.length;
    if (kind == TA_INSPECT_ARGUMENTS ? !ta_inspect_ascii(inspect, "[Arguments] ") :
        !ta_inspect_has_base(kind) && prefixed && !ta_inspect_prefix(inspect, &class, kind == TA_INSPECT_OBJECT ? -1 : size))
        return false;
    if (!ta_inspect_ascii(inspect, brackets ? "[" : "{")) return false;
    layout.end = inspect->out.text.length;
    return ta_inspect_compose(inspect, &entries, &layout);
}

/* formatValue: a primitive, a reference to an object being formatted ([Circular *n]), or a
 * container. */
static bool ta_inspect_value(ta_inspect *inspect, ta_binary64 value, uint32_t recurse)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_STRING || kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_VOID || kind == TA_NULL ||
        kind == TA_SYMBOL || kind == TA_BIGINT) return ta_inspect_primitive(inspect, value);
    for (uint32_t i = 0; i < inspect->ancestor_count; ++i) {
        if (inspect->ancestors[i] != value.bits) continue;
        uint32_t mark = ta_inspect_mark(inspect, value.bits);
        if (!mark) {
            if (inspect->circular_count == TA_INSPECT_CIRCULAR) return ta_runtime_error(inspect->state, TA_TINYSCRIPT_LIMIT);
            inspect->circular[inspect->circular_count++] = value.bits;
            mark = inspect->circular_count;
        }
        return ta_inspect_ascii(inspect, "[Circular *") && ta_inspect_decimal(inspect, mark) && ta_inspect_ascii(inspect, "]");
    }
    return ta_inspect_container(inspect, value, recurse);
}

bool ta_console_inspect(ta_tinyscript_executor *state, ta_binary64 value)
{
    ta_inspect inspect = {.state = state, .out = {.arena = ta_heap_arena(state)}};
    if (!ta_inspect_value(&inspect, value, 0)) return false;
    ta_buffer *text = &inspect.out.text;
    if (text->length <= 2) return ta_push(state, INT32_MIN + (text->length ? 1.0 + text->data[0] + ((uint32_t)text->data[1] << 8) : 0));
    ta_buffer *storage = ta_allocate(ta_heap_arena(state), sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = *text;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)storage->length, 0}});
}
