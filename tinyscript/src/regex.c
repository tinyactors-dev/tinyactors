#include "internal.h"

enum { TA_REGEX_STATES = 64, TA_REGEX_ALPHABET = 256 };

typedef struct { uint64_t low; uint64_t high; } ta_character_class;
typedef enum { TA_ONCE, TA_OPTIONAL, TA_REPEAT, TA_ACCEPT } ta_transition_kind;
typedef struct { ta_character_class characters; ta_transition_kind kind; } ta_transition;
typedef struct {
    ta_transition transitions[TA_REGEX_STATES];
    uint32_t count;
    uint64_t start;
    uint64_t accept;
} ta_automaton;

typedef struct {
    ta_bytes pattern;
    size_t position;
} ta_pattern_reader;

static void ta_class_add(ta_character_class *characters, uint8_t byte)
{
    if (byte < 64) characters->low |= UINT64_C(1) << byte;
    else characters->high |= UINT64_C(1) << (byte - 64);
}

static bool ta_class_has(ta_character_class characters, uint32_t byte)
{
    if (byte >= 128) return false;
    return byte < 64 ? ((characters.low >> byte) & 1) != 0 :
        ((characters.high >> (byte - 64)) & 1) != 0;
}

static bool ta_character(ta_pattern_reader *reader, uint8_t *byte)
{
    if (reader->position == reader->pattern.length) return false;
    uint8_t next = reader->pattern.data[reader->position++];
    if (next == '\\') {
        if (reader->position == reader->pattern.length) return false;
        next = reader->pattern.data[reader->position++];
        switch (next) {
            case 'n': next = '\n'; break;
            case 'r': next = '\r'; break;
            case 't': next = '\t'; break;
            case '\\': case '.': case '-': case '*': case '+': case '?':
            case '[': case ']': case '{': case '}': case '(': case ')':
            case '|': case '$': case '^': case '/': break;
            default: return false;
        }
    }
    if (next >= 128) return false;
    *byte = next;
    return true;
}

static uint8_t ta_regex_peek(const ta_pattern_reader *reader)
{
    return reader->position == reader->pattern.length ? 0 : reader->pattern.data[reader->position];
}

static bool ta_regex_class(ta_pattern_reader *reader, ta_character_class *characters)
{
    if (ta_regex_peek(reader) == '^') return false;
    while (ta_regex_peek(reader) != ']' && reader->position < reader->pattern.length) {
        uint8_t first;
        if (!ta_character(reader, &first)) return false;
        uint8_t last = first;
        if (ta_regex_peek(reader) == '-' && reader->position + 1 < reader->pattern.length &&
            reader->pattern.data[reader->position + 1] != ']') {
            ++reader->position;
            if (!ta_character(reader, &last) || last < first) return false;
        }
        for (uint32_t byte = first; byte <= last; ++byte) ta_class_add(characters, (uint8_t)byte);
    }
    if (ta_regex_peek(reader) != ']') return false;
    ++reader->position;
    return true;
}

static bool ta_regex_atom(ta_pattern_reader *reader, ta_character_class *characters)
{
    uint8_t next = ta_regex_peek(reader);
    if (next == '[') {
        ++reader->position;
        return ta_regex_class(reader, characters);
    }
    if (next == '\\' && reader->position + 1 < reader->pattern.length) {
        uint8_t escaped = reader->pattern.data[reader->position + 1];
        if (escaped == 'd' || escaped == 'w') {
            reader->position += 2;
            for (uint8_t byte = '0'; byte <= '9'; ++byte) ta_class_add(characters, byte);
            if (escaped == 'w') {
                for (uint8_t byte = 'a'; byte <= 'z'; ++byte) ta_class_add(characters, byte);
                for (uint8_t byte = 'A'; byte <= 'Z'; ++byte) ta_class_add(characters, byte);
                ta_class_add(characters, '_');
            }
            return true;
        }
    }
    switch (next) {
        case '.': case '*': case '+': case '?': case '(':
        case ')': case '{': case '}': case '^': case '$': case '|': return false;
        default: break;
    }
    uint8_t byte;
    if (!ta_character(reader, &byte)) return false;
    ta_class_add(characters, byte);
    return true;
}

static bool ta_regex_transition(ta_automaton *automaton, ta_transition transition)
{
    if (automaton->count == TA_REGEX_STATES) return false;
    automaton->transitions[automaton->count++] = transition;
    return true;
}

static bool ta_regex_branch(ta_pattern_reader *reader, ta_automaton *automaton, bool reverse)
{
    if (automaton->count == TA_REGEX_STATES) return false;
    uint32_t first = automaton->count;
    automaton->start |= UINT64_C(1) << first;
    while (reader->position < reader->pattern.length && ta_regex_peek(reader) != '|') {
        ta_transition transition = {0};
        if (!ta_regex_atom(reader, &transition.characters)) return false;
        switch (ta_regex_peek(reader)) {
            case '?': transition.kind = TA_OPTIONAL; ++reader->position; break;
            case '+':
                if (!ta_regex_transition(automaton, transition)) return false;
                transition.kind = TA_REPEAT;
                ++reader->position;
                break;
            case '*': transition.kind = TA_REPEAT; ++reader->position; break;
            default: break;
        }
        if (!ta_regex_transition(automaton, transition)) return false;
    }
    if (automaton->count == TA_REGEX_STATES) return false;
    if (reverse) {
        uint32_t end = automaton->count;
        while (first + 1 < end) {
            --end;
            ta_transition saved = automaton->transitions[first];
            automaton->transitions[first++] = automaton->transitions[end];
            automaton->transitions[end] = saved;
        }
    }
    automaton->accept |= UINT64_C(1) << automaton->count;
    return ta_regex_transition(automaton, (ta_transition){.kind = TA_ACCEPT});
}

static bool ta_regex_pattern(ta_regex_request request, ta_automaton *automaton, bool anchored)
{
    ta_pattern_reader reader = {request.pattern, 0};
    bool alternatives = reader.pattern.length >= 4 &&
        reader.pattern.data[0] == '(' && reader.pattern.data[1] == '?' && reader.pattern.data[2] == ':' &&
        reader.pattern.data[reader.pattern.length - 1] == ')';
    if (alternatives) {
        reader.position = 3;
        --reader.pattern.length;
    }
    for (;;) {
        if (!ta_regex_branch(&reader, automaton, request.reverse)) return false;
        if (reader.position == reader.pattern.length) return true;
        if ((!alternatives && anchored) || ta_regex_peek(&reader) != '|') return false;
        ++reader.position;
    }
}

static uint64_t ta_regex_closure(const ta_automaton *automaton, uint64_t states)
{
    for (uint32_t index = 0; index + 1 < automaton->count; ++index) {
        uint64_t bit = UINT64_C(1) << index;
        ta_transition_kind kind = automaton->transitions[index].kind;
        if ((states & bit) != 0 && (kind == TA_OPTIONAL || kind == TA_REPEAT))
            states |= bit << 1;
    }
    return states;
}

typedef struct { uint64_t states[TA_REGEX_STATES]; uint32_t count; } ta_deterministic;

static uint32_t ta_regex_state(ta_deterministic *deterministic, uint64_t states)
{
    for (uint32_t index = 0; index < deterministic->count; ++index)
        if (deterministic->states[index] == states) return index;
    if (deterministic->count == TA_REGEX_STATES) return TA_REGEX_STATES;
    uint32_t index = deterministic->count++;
    deterministic->states[index] = states;
    return index;
}

/* Characters that match the same atoms share one transition column.
 * Non-ASCII units always select the empty column in this pattern profile. */
typedef struct {
    uint64_t columns[129], repeats;
    uint8_t bytes[TA_REGEX_ALPHABET];
    uint32_t width;
} ta_alphabet;

static void ta_classify_atoms(const ta_automaton *automaton, bool ignore_case, ta_alphabet *alphabet)
{
    alphabet->width = 1; /* Column zero matches no atoms. */
    for (uint32_t i = 0; i < automaton->count; ++i)
        if (automaton->transitions[i].kind == TA_REPEAT) alphabet->repeats |= UINT64_C(1) << i;
    for (uint32_t c = 0; c < 128; ++c) {
        uint32_t folded = c;
        if (ignore_case && ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'))) folded = c ^ 32u;
        uint64_t mask = 0;
        for (uint32_t i = 0; i < automaton->count; ++i) {
            ta_character_class set = automaton->transitions[i].characters;
            if (ta_class_has(set, c) || ta_class_has(set, folded)) mask |= UINT64_C(1) << i;
        }
        uint32_t n = 0;
        while (n < alphabet->width && alphabet->columns[n] != mask) ++n;
        if (n == alphabet->width) alphabet->columns[alphabet->width++] = mask;
        alphabet->bytes[c] = (uint8_t)n;
    }
}

bool ta_compile_regex(ta_regex_request request, ta_buffer *data, ta_regex_table *table)
{
    ta_bytes pattern = request.pattern;
    bool anchored = pattern.length && pattern.data[0] == '^';
    if (anchored) { ++pattern.data; --pattern.length; }
    bool end = pattern.length && pattern.data[pattern.length - 1] == '$';
    if (end) {
        size_t i = pattern.length - 1;
        while (i && pattern.data[i - 1] == '\\') --i;
        end = ((pattern.length - 1 - i) % 2) == 0;
        if (end) --pattern.length;
    }
    ta_automaton automaton = {0};
    request.pattern = pattern;
    if (!ta_regex_pattern(request, &automaton, anchored || end)) return false;
    bool restart = !(request.reverse ? end : anchored);
    ta_alphabet alphabet = {0};
    ta_classify_atoms(&automaton, request.ignore_case, &alphabet);
    uint64_t initial = ta_regex_closure(&automaton, automaton.start);
    ta_deterministic deterministic = {{initial}, 1};
    ta_writer writer = {data, false, false};
    size_t start = data->length;
    ta_write(&writer, (ta_bytes){alphabet.bytes, sizeof alphabet.bytes});
    size_t rows = data->length;
    for (uint32_t i = 0; i < deterministic.count && !writer.failed; ++i) {
        for (uint32_t c = 0; c < alphabet.width; ++c) {
            uint64_t atoms = deterministic.states[i] & alphabet.columns[c];
            uint64_t next = (atoms & alphabet.repeats) | ((atoms & ~alphabet.repeats) << 1);
            if (restart) next |= automaton.start;
            uint32_t target = ta_regex_state(&deterministic, ta_regex_closure(&automaton, next));
            if (target == TA_REGEX_STATES) { data->length = start; return false; }
            ta_write_byte(&writer, (uint8_t)target);
        }
    }
    size_t accepting = data->length;
    for (uint32_t i = 0; i < deterministic.count; ++i)
        ta_write_byte(&writer, (deterministic.states[i] & automaton.accept) != 0);
    if (writer.failed || data->length > TA_INPUT_ADDRESS) { data->length = start; return false; }
    *table = (ta_regex_table){(uint32_t)start, (uint32_t)rows, (uint32_t)accepting, alphabet.width, request.reverse ? anchored : end, request.reverse};
    return true;
}
