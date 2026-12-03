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

static bool ta_regex_branch(ta_pattern_reader *reader, ta_automaton *automaton)
{
    if (automaton->count == TA_REGEX_STATES) return false;
    automaton->start |= UINT64_C(1) << automaton->count;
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
    automaton->accept |= UINT64_C(1) << automaton->count;
    return ta_regex_transition(automaton, (ta_transition){.kind = TA_ACCEPT});
}

static bool ta_regex_pattern(ta_bytes pattern, ta_automaton *automaton)
{
    if (pattern.length < 2 || pattern.data[0] != '^' || pattern.data[pattern.length - 1] != '$')
        return false;
    ta_pattern_reader reader = {{pattern.data + 1, pattern.length - 2}, 0};
    bool alternatives = reader.pattern.length >= 4 &&
        reader.pattern.data[0] == '(' && reader.pattern.data[1] == '?' && reader.pattern.data[2] == ':' &&
        reader.pattern.data[reader.pattern.length - 1] == ')';
    if (alternatives) {
        reader.position = 3;
        --reader.pattern.length;
    }
    for (;;) {
        if (!ta_regex_branch(&reader, automaton)) return false;
        if (reader.position == reader.pattern.length) return true;
        if (!alternatives || ta_regex_peek(&reader) != '|') return false;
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

static uint64_t ta_regex_advance(const ta_automaton *automaton, uint64_t states, uint32_t byte)
{
    uint64_t target = 0;
    for (uint32_t index = 0; index + 1 < automaton->count; ++index) {
        uint64_t bit = UINT64_C(1) << index;
        const ta_transition *transition = &automaton->transitions[index];
        if ((states & bit) != 0 && ta_class_has(transition->characters, byte))
            target |= transition->kind == TA_REPEAT ? bit : bit << 1;
    }
    return ta_regex_closure(automaton, target);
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

bool ta_compile_regex(ta_bytes pattern, ta_buffer *data, ta_regex_table *table)
{
    ta_automaton automaton = {0};
    if (!ta_regex_pattern(pattern, &automaton)) return false;
    ta_deterministic deterministic = {{ta_regex_closure(&automaton, automaton.start)}, 1};
    ta_writer writer = {data, false};
    size_t start = data->length;
    for (uint32_t index = 0; index < deterministic.count && !writer.failed; ++index) {
        uint64_t states = deterministic.states[index];
        for (uint32_t byte = 0; byte < TA_REGEX_ALPHABET; ++byte) {
            uint32_t target = ta_regex_state(&deterministic, ta_regex_advance(&automaton, states, byte));
            if (target == TA_REGEX_STATES) {
                data->length = start;
                return false;
            }
            ta_write_byte(&writer, (uint8_t)target);
        }
    }
    size_t accepting = data->length;
    for (uint32_t index = 0; index < deterministic.count; ++index)
        ta_write_byte(&writer, (deterministic.states[index] & automaton.accept) != 0);
    if (writer.failed || data->length > TA_INPUT_ADDRESS) {
        data->length = start;
        return false;
    }
    *table = (ta_regex_table){(uint32_t)start, (uint32_t)accepting};
    return true;
}
