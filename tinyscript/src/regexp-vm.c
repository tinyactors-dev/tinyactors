/* The regular expression VM (d-regexp-engine): one loop over the bytecode regexp-compile.c writes, with
 * an explicit backtrack stack the caller lends. Every frame is four words: a kind and three operands.
 * A choice is a place to go on from; a trail entry undoes a write to a slot; a look frame marks where a
 * lookaround's body began; a star frame is a run of one character that can give back (greedy) or take
 * (lazy) one more. Each instruction and each frame popped costs one unit of fuel (d-native-fuel). */
#include "regexp.h"

typedef enum { TA_FRAME_CHOICE = 1, TA_FRAME_TRAIL, TA_FRAME_LOOK, TA_FRAME_STAR } ta_frame_kind;

/* The units a match can begin with, a superset: bits for the units below 256, and high for any other
 * (a surrogate's lead for a code point past the BMP). The compiler writes them after the program's
 * code (ta_regexp_first_write); a program that can match empty, or begins with what the analysis
 * does not follow, has none. */
typedef struct {
    uint8_t bits[32];
    bool high;
} ta_first_units;

enum { TA_FIRST_PENDING = 16, TA_FIRST_BUDGET = 64 };

typedef struct {
    const uint8_t *code;
    const uint8_t *input;
    uint32_t length;  /* Of the input, in units. */
    bool unicode;
    uint32_t slot_count;
    ta_regexp_state *state;
    const uint8_t *first; /* The program's first units, as the compiler wrote them; NULL: none. */
} ta_machine;

static uint32_t ta_vm_input_unit(const ta_machine *machine, uint32_t index)
{
    return ta_regexp_u16(machine->input + 2 * (size_t)index);
}

typedef struct { uint32_t point, width; } ta_character;

/* A position in the input and the direction a read from it goes. */
typedef struct {
    uint32_t position;
    bool backward;
} ta_vm_cursor;

/* The character after (forward) or before (backward) position; false at the input's edge. */
static bool ta_vm_read(const ta_machine *machine, ta_vm_cursor cursor, ta_character *character)
{
    uint32_t position = cursor.position;
    bool backward = cursor.backward;
    if (!backward) {
        if (position >= machine->length) return false;
        uint32_t unit = ta_vm_input_unit(machine, position);
        *character = (ta_character){unit, 1};
        if (machine->unicode && unit >= 0xD800 && unit <= 0xDBFF && position + 1 < machine->length) {
            uint32_t next = ta_vm_input_unit(machine, position + 1);
            if (next >= 0xDC00 && next <= 0xDFFF)
                *character = (ta_character){0x10000 + ((unit - 0xD800) << 10) + (next - 0xDC00), 2};
        }
        return true;
    }
    if (position == 0) return false;
    uint32_t unit = ta_vm_input_unit(machine, position - 1);
    *character = (ta_character){unit, 1};
    if (machine->unicode && unit >= 0xDC00 && unit <= 0xDFFF && position >= 2) {
        uint32_t lead = ta_vm_input_unit(machine, position - 2);
        if (lead >= 0xD800 && lead <= 0xDBFF)
            *character = (ta_character){0x10000 + ((lead - 0xD800) << 10) + (unit - 0xDC00), 2};
    }
    return true;
}

static bool ta_vm_class_has(const uint8_t *pairs, uint32_t count, uint32_t point)
{
    if (count == 1) return point >= ta_regexp_u32(pairs) && point <= ta_regexp_u32(pairs + 4);
    if (count == 2)
        return (point >= ta_regexp_u32(pairs) && point <= ta_regexp_u32(pairs + 4)) ||
               (point >= ta_regexp_u32(pairs + 8) && point <= ta_regexp_u32(pairs + 12));
    uint32_t low = 0, high = count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        const uint8_t *pair = pairs + 8 * (size_t)middle;
        if (point < ta_regexp_u32(pair)) high = middle;
        else if (point > ta_regexp_u32(pair + 4)) low = middle + 1;
        else return true;
    }
    return false;
}


/* A STAR's run of a class, a character or a dot over the input's units from at, at most cap of them.
 * A unit at most 0x7FF past surrogates stops it: 0xD800 under u or v, so that every unit it takes
 * is one character, as backtracking steps back by; 0x10000, none, without. */
typedef struct {
    uint32_t at, count, cap, surrogates;
} ta_vm_units;

static inline __attribute__((always_inline)) void ta_vm_star_units(const ta_machine *machine, const uint8_t *atom, ta_vm_units *run)
{
    uint32_t at = run->at, count = run->count, cap = run->cap, surrogates = run->surrogates;
    const uint8_t *input = machine->input;
    if (atom[0] == TA_REGEXP_OP_CLASS) {
        bool inverted = atom[1] != 0;
        uint32_t range_count = ta_regexp_u32(atom + 2);
        const uint8_t *pairs = atom + 6;
        if (range_count == 1) {
            uint32_t lo = ta_regexp_u32(pairs), hi = ta_regexp_u32(pairs + 4);
            while (count < cap) {
                uint32_t unit = ta_regexp_u16(input + 2 * (size_t)at);
                if (unit - surrogates < 0x800u || (unit >= lo && unit <= hi) == inverted) break;
                ++at;
                ++count;
            }
        } else {
            while (count < cap) {
                uint32_t unit = ta_regexp_u16(input + 2 * (size_t)at);
                if (unit - surrogates < 0x800u || ta_vm_class_has(pairs, range_count, unit) == inverted) break;
                ++at;
                ++count;
            }
        }
    } else if (atom[0] == TA_REGEXP_OP_CHAR) {
        uint32_t expected = ta_regexp_u32(atom + 1);
        while (count < cap) {
            uint32_t unit = ta_regexp_u16(input + 2 * (size_t)at);
            if (unit - surrogates < 0x800u || unit != expected) break;
            ++at;
            ++count;
        }
    } else if (atom[0] == TA_REGEXP_OP_ANY_ALL && surrogates > 0xFFFFu) {
        count = cap;
        at += cap;
    } else {
        bool all = atom[0] == TA_REGEXP_OP_ANY_ALL;
        while (count < cap) {
            uint32_t unit = ta_regexp_u16(input + 2 * (size_t)at);
            if (unit - surrogates < 0x800u || (!all && ta_regexp_line_terminator(unit))) break;
            ++at;
            ++count;
        }
    }
    run->at = at;
    run->count = count;
}

/* The run under u or v, out of line: the loop without u stays as small as it was. */
static __attribute__((noinline)) void ta_vm_star_unicode(const ta_machine *machine, const uint8_t *atom, ta_vm_units *run)
{
    run->surrogates = 0xD800u;
    ta_vm_star_units(machine, atom, run);
}

/* The length of the instruction at pc, for the single-character atoms a STAR repeats. */
static uint32_t ta_vm_atom_length(const uint8_t *instruction)
{
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_CHAR: case TA_REGEXP_OP_CHAR_FOLD: return 5;
        case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD: return 6 + 8 * ta_regexp_u32(instruction + 2);
        default: return 1;
    }
}

/* Match one single-character atom at position; the new position, or UINT32_MAX. */
static uint32_t ta_vm_atom(const ta_machine *machine, const uint8_t *instruction, uint32_t position)
{
    bool backward = (instruction[0] & TA_REGEXP_BACKWARD) != 0;
    ta_character character;
    if (!ta_vm_read(machine, (ta_vm_cursor){.position = position, .backward = backward}, &character)) return UINT32_MAX;
    bool good;
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_CHAR: good = character.point == ta_regexp_u32(instruction + 1); break;
        case TA_REGEXP_OP_CHAR_FOLD:
            good = ta_regexp_canonicalize(character.point, machine->unicode) == ta_regexp_u32(instruction + 1); break;
        case TA_REGEXP_OP_ANY: good = !ta_regexp_line_terminator(character.point); break;
        case TA_REGEXP_OP_ANY_ALL: good = true; break;
        case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD: {
            uint32_t point = (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) == TA_REGEXP_OP_CLASS_FOLD ?
                ta_regexp_canonicalize(character.point, machine->unicode) : character.point;
            good = ta_vm_class_has(instruction + 6, ta_regexp_u32(instruction + 2), point) != (instruction[1] != 0);
            break;
        }
        default: good = false; break;
    }
    if (!good) return UINT32_MAX;
    return backward ? position - character.width : position + character.width;
}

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
            if (ta_vm_class_has(pairs, count, ta_regexp_canonicalize(unit, unicode)) != inverted) ta_first_add(first, unit, unit);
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

void ta_regexp_first_write(ta_bytes code, uint32_t flags, uint8_t trailer[TA_REGEXP_FIRST_BYTES])
{
    ta_first_units first = {0};
    bool unicode = (flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0;
    bool ready = code.length && ta_first_build(code.data, unicode, &first);
    trailer[0] = (uint8_t)(ready ? TA_REGEXP_FIRST_READY | (first.high ? TA_REGEXP_FIRST_HIGH : 0) : 0);
    for (uint32_t byte = 0; byte < sizeof first.bits; ++byte) trailer[1 + byte] = ready ? first.bits[byte] : 0;
}

static bool ta_vm_push(ta_machine *machine, const uint32_t frame[TA_REGEXP_FRAME_WORDS])
{
    ta_regexp_state *state = machine->state;
    if (state->stack_capacity - state->stack_count < TA_REGEXP_FRAME_WORDS) return false;
    for (uint32_t word = 0; word < TA_REGEXP_FRAME_WORDS; ++word) state->stack[state->stack_count + word] = frame[word];
    state->stack_count += TA_REGEXP_FRAME_WORDS;
    return true;
}

static bool ta_vm_room(const ta_machine *machine, uint32_t frames)
{
    const ta_regexp_state *state = machine->state;
    return (state->stack_capacity - state->stack_count) / TA_REGEXP_FRAME_WORDS >= frames;
}

/* Write a slot, keeping its old value on the trail. The caller made room. */
static void ta_vm_write_slot(ta_machine *machine, uint32_t slot, uint32_t value)
{
    uint32_t frame[TA_REGEXP_FRAME_WORDS] = {TA_FRAME_TRAIL, slot, machine->state->slots[slot], 0};
    (void)ta_vm_push(machine, frame);
    machine->state->slots[slot] = value;
}

/* Compare the input at position with a capture: forward, or backward ending at position. */
static uint32_t ta_vm_backreference(const ta_machine *machine, const uint8_t *instruction, uint32_t position)
{
    bool backward = (instruction[0] & TA_REGEXP_BACKWARD) != 0;
    bool fold = (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) == TA_REGEXP_OP_BACKREF_FOLD;
    uint32_t count = ta_regexp_u16(instruction + 1), start = TA_REGEXP_UNSET, end = TA_REGEXP_UNSET;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t group = ta_regexp_u16(instruction + 3 + 2 * index);
        if (machine->state->slots[2 * group] != TA_REGEXP_UNSET && machine->state->slots[2 * group + 1] != TA_REGEXP_UNSET) {
            start = machine->state->slots[2 * group];
            end = machine->state->slots[2 * group + 1];
            break;
        }
    }
    if (start == TA_REGEXP_UNSET || start >= end) return position;
    if (!fold) {
        uint32_t length = end - start;
        if (backward) {
            if (position < length) return UINT32_MAX;
            position -= length;
        } else if (machine->length - position < length) return UINT32_MAX;
        for (uint32_t index = 0; index < length; ++index)
            if (ta_vm_input_unit(machine, position + index) != ta_vm_input_unit(machine, start + index)) return UINT32_MAX;
        /* Under u or v the input is code points: the units matched may not end or begin inside a pair. */
        if (machine->unicode) {
            uint32_t edge = backward ? position : position + length;
            if (edge > 0 && edge < machine->length && ta_vm_input_unit(machine, edge - 1) >= 0xD800 &&
                ta_vm_input_unit(machine, edge - 1) <= 0xDBFF && ta_vm_input_unit(machine, edge) >= 0xDC00 &&
                ta_vm_input_unit(machine, edge) <= 0xDFFF)
                return UINT32_MAX;
        }
        return backward ? position : position + length;
    }
    uint32_t captured = backward ? end : start;
    while (backward ? captured > start : captured < end) {
        ta_character expected, actual;
        (void)ta_vm_read(machine, (ta_vm_cursor){.position = captured, .backward = backward}, &expected);
        if (!ta_vm_read(machine, (ta_vm_cursor){.position = position, .backward = backward}, &actual)) return UINT32_MAX;
        if (ta_regexp_canonicalize(expected.point, machine->unicode) != ta_regexp_canonicalize(actual.point, machine->unicode))
            return UINT32_MAX;
        captured = backward ? captured - expected.width : captured + expected.width;
        position = backward ? position - actual.width : position + actual.width;
    }
    return position;
}

static void ta_vm_begin_attempt(ta_machine *machine)
{
    ta_regexp_state *state = machine->state;
    for (uint32_t slot = 0; slot < machine->slot_count; ++slot) state->slots[slot] = TA_REGEXP_UNSET;
    state->slots[0] = state->start;
    state->position = state->start;
    state->pc = 0;
    state->stack_count = 0;
}

/* After an attempt failed: the next start, or false when none is left. */
static bool ta_vm_next_start(ta_machine *machine, bool sticky)
{
    ta_regexp_state *state = machine->state;
    if (sticky || state->start >= machine->length) return false;
    ta_character character;
    (void)ta_vm_read(machine, (ta_vm_cursor){.position = state->start, .backward = false}, &character);
    state->start += character.width;
    ta_vm_begin_attempt(machine);
    return true;
}

/* A new attempt's start moved past the units no match begins with, each one character, as a
 * surrogate stops the skip. */
static void ta_vm_skip(ta_machine *machine)
{
    const uint8_t *bits = machine->first + 1;
    bool high = (machine->first[0] & TA_REGEXP_FIRST_HIGH) != 0;
    ta_regexp_state *state = machine->state;
    uint32_t start = state->start;
    while (start < machine->length) {
        uint32_t unit = ta_vm_input_unit(machine, start);
        if (unit < 256 ? (bits[unit / 8] >> (unit % 8)) & 1u
                       : high || (machine->unicode && unit >= 0xD800 && unit <= 0xDFFF)) break;
        ++start;
    }
    state->start = state->slots[0] = state->position = start;
}

typedef enum { TA_STEP_GO, TA_STEP_FAIL, TA_STEP_SHORT, TA_STEP_MATCH } ta_step_result;

/* Pop frames until one resumes; false when the stack is empty. */
static bool ta_vm_backtrack(ta_machine *machine, uint64_t *fuel)
{
    ta_regexp_state *state = machine->state;
    while (state->stack_count) {
        if (*fuel) --*fuel;
        state->stack_count -= TA_REGEXP_FRAME_WORDS;
        const uint32_t *frame = state->stack + state->stack_count;
        switch (frame[0]) {
            case TA_FRAME_TRAIL: state->slots[frame[1]] = frame[2]; continue;
            case TA_FRAME_CHOICE: state->pc = frame[1]; state->position = frame[2]; return true;
            case TA_FRAME_LOOK:
                if (!(frame[3] & TA_REGEXP_LOOK_NEGATIVE)) continue;
                state->pc = frame[1];
                state->position = frame[2];
                return true;
            case TA_FRAME_STAR: {
                uint32_t at = frame[1], position = frame[2], count = frame[3];
                const uint8_t *star = machine->code + at;
                uint32_t min = ta_regexp_u32(star + 1), max = ta_regexp_u32(star + 5);
                const uint8_t *atom = star + 14;
                uint32_t continuation = at + 14 + ta_regexp_u32(star + 10);
                if (star[9]) {
                    /* Greedy: give one character back. */
                    bool backward = (atom[0] & TA_REGEXP_BACKWARD) != 0;
                    ta_character character;
                    (void)ta_vm_read(machine, (ta_vm_cursor){.position = position, .backward = !backward}, &character);
                    position = backward ? position + character.width : position - character.width;
                    --count;
                } else {
                    if (count == max) continue;
                    position = ta_vm_atom(machine, atom, position);
                    if (position == UINT32_MAX) continue;
                    ++count;
                }
                if (star[9] ? count > min : count < max) {
                    uint32_t again[TA_REGEXP_FRAME_WORDS] = {TA_FRAME_STAR, at, position, count};
                    (void)ta_vm_push(machine, again); /* The popped frame's room. */
                }
                state->pc = continuation;
                state->position = position;
                return true;
            }
            default: continue;
        }
    }
    return false;
}

static ta_step_result ta_vm_step(ta_machine *machine)
{
    ta_regexp_state *state = machine->state;
    const uint8_t *instruction = machine->code + state->pc;
    uint32_t position = state->position;
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_MATCH:
            state->slots[1] = position;
            return TA_STEP_MATCH;
        case TA_REGEXP_OP_CHAR: case TA_REGEXP_OP_CHAR_FOLD: case TA_REGEXP_OP_ANY: case TA_REGEXP_OP_ANY_ALL:
        case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD:
            position = ta_vm_atom(machine, instruction, position);
            if (position == UINT32_MAX) return TA_STEP_FAIL;
            state->position = position;
            state->pc += ta_vm_atom_length(instruction);
            return TA_STEP_GO;
        case TA_REGEXP_OP_BACKREF: case TA_REGEXP_OP_BACKREF_FOLD:
            position = ta_vm_backreference(machine, instruction, position);
            if (position == UINT32_MAX) return TA_STEP_FAIL;
            state->position = position;
            state->pc += 3 + 2 * ta_regexp_u16(instruction + 1);
            return TA_STEP_GO;
        case TA_REGEXP_OP_LINE_START: {
            bool good = position == 0 || (instruction[1] && ta_regexp_line_terminator(ta_vm_input_unit(machine, position - 1)));
            if (!good) return TA_STEP_FAIL;
            state->pc += 2;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_LINE_END: {
            bool good = position == machine->length ||
                (instruction[1] && ta_regexp_line_terminator(ta_vm_input_unit(machine, position)));
            if (!good) return TA_STEP_FAIL;
            state->pc += 2;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_WORD_BOUNDARY: {
            bool fold = instruction[2] != 0;
            bool before = position > 0 && ta_regexp_word_character(ta_vm_input_unit(machine, position - 1), fold);
            bool after = position < machine->length && ta_regexp_word_character(ta_vm_input_unit(machine, position), fold);
            if ((before != after) == (instruction[1] != 0)) return TA_STEP_FAIL;
            state->pc += 3;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_GOTO:
            state->pc += 5 + ta_regexp_u32(instruction + 1);
            return TA_STEP_GO;
        case TA_REGEXP_OP_SPLIT_NEXT: case TA_REGEXP_OP_SPLIT_JUMP: {
            uint32_t next = state->pc + 5, target = next + ta_regexp_u32(instruction + 1);
            bool jump = (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) == TA_REGEXP_OP_SPLIT_JUMP;
            uint32_t frame[TA_REGEXP_FRAME_WORDS] = {TA_FRAME_CHOICE, jump ? next : target, position, 0};
            if (!ta_vm_push(machine, frame)) return TA_STEP_SHORT;
            state->pc = jump ? target : next;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_SAVE:
            if (!ta_vm_room(machine, 1)) return TA_STEP_SHORT;
            ta_vm_write_slot(machine, ta_regexp_u16(instruction + 1), position);
            state->pc += 3;
            return TA_STEP_GO;
        case TA_REGEXP_OP_RESET: {
            uint32_t first = ta_regexp_u16(instruction + 1), last = ta_regexp_u16(instruction + 3);
            if (!ta_vm_room(machine, last - first)) return TA_STEP_SHORT;
            for (uint32_t slot = first; slot < last; ++slot)
                if (state->slots[slot] != TA_REGEXP_UNSET) ta_vm_write_slot(machine, slot, TA_REGEXP_UNSET);
            state->pc += 5;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_SET:
            if (!ta_vm_room(machine, 1)) return TA_STEP_SHORT;
            ta_vm_write_slot(machine, ta_regexp_u16(instruction + 1), ta_regexp_u32(instruction + 3));
            state->pc += 7;
            return TA_STEP_GO;
        case TA_REGEXP_OP_INCREMENT: {
            if (!ta_vm_room(machine, 1)) return TA_STEP_SHORT;
            uint32_t slot = ta_regexp_u16(instruction + 1);
            if (state->slots[slot] != UINT32_MAX) ta_vm_write_slot(machine, slot, state->slots[slot] + 1);
            state->pc += 3;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_LOOP: {
            uint32_t count = state->slots[ta_regexp_u16(instruction + 1)];
            uint32_t min = ta_regexp_u32(instruction + 3), max = ta_regexp_u32(instruction + 7);
            uint32_t next = state->pc + 16, exit = next + ta_regexp_u32(instruction + 12);
            if (count < min) { state->pc = next; return TA_STEP_GO; }
            if (count == max) { state->pc = exit; return TA_STEP_GO; }
            bool greedy = instruction[11] != 0;
            uint32_t frame[TA_REGEXP_FRAME_WORDS] = {TA_FRAME_CHOICE, greedy ? exit : next, position, 0};
            if (!ta_vm_push(machine, frame)) return TA_STEP_SHORT;
            state->pc = greedy ? next : exit;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_CHECK: {
            uint32_t count = state->slots[ta_regexp_u16(instruction + 1)];
            uint32_t min = ta_regexp_u32(instruction + 3), start = state->slots[ta_regexp_u16(instruction + 7)];
            if (count >= min && start == position) return TA_STEP_FAIL;
            state->pc += 9;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_STAR: {
            uint32_t min = ta_regexp_u32(instruction + 1), max = ta_regexp_u32(instruction + 5);
            bool greedy = instruction[9] != 0;
            uint32_t length = ta_regexp_u32(instruction + 10), count = 0, at = position;
            const uint8_t *atom = instruction + 14;
            if (!ta_vm_room(machine, 1)) return TA_STEP_SHORT;
            uint32_t limit = greedy ? max : min;
            /* Forward, a class, a character and a dot repeat over the input's units directly; under u
             * or v a surrogate stops them, and the general loop goes on from it, a pair as one
             * character. */
            uint8_t kind = atom[0];
            bool direct = kind == TA_REGEXP_OP_CLASS || kind == TA_REGEXP_OP_CHAR || kind == TA_REGEXP_OP_ANY ||
                kind == TA_REGEXP_OP_ANY_ALL;
            if (direct) {
                uint32_t available = machine->length - at;
                ta_vm_units run = {at, count, limit < available ? limit : available, 0x10000u};
                if (machine->unicode) ta_vm_star_unicode(machine, atom, &run);
                else ta_vm_star_units(machine, atom, &run);
                at = run.at;
                count = run.count;
                /* What stopped it was a surrogate: the general loop decides there. */
                direct = !(machine->unicode && count < limit && at < machine->length &&
                           ta_vm_input_unit(machine, at) - 0xD800u < 0x800u);
            }
            if (!direct) {
                while (count < limit) {
                    uint32_t next = ta_vm_atom(machine, atom, at);
                    if (next == UINT32_MAX) break;
                    at = next;
                    ++count;
                }
            }
            if (count < min) return TA_STEP_FAIL;
            if (greedy ? count > min : count < max) {
                uint32_t frame[TA_REGEXP_FRAME_WORDS] = {TA_FRAME_STAR, state->pc, at, count};
                (void)ta_vm_push(machine, frame);
            }
            state->position = at;
            state->pc += 14 + length;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_LOOK: {
            uint32_t after = state->pc + 6 + ta_regexp_u32(instruction + 2);
            uint32_t frame[TA_REGEXP_FRAME_WORDS] = {TA_FRAME_LOOK, after, position, instruction[1]};
            if (!ta_vm_push(machine, frame)) return TA_STEP_SHORT;
            state->pc += 6;
            return TA_STEP_GO;
        }
        case TA_REGEXP_OP_LOOK_END: {
            uint32_t found = state->stack_count;
            while (found) {
                found -= TA_REGEXP_FRAME_WORDS;
                if (state->stack[found] == TA_FRAME_LOOK) break;
            }
            if (!state->stack_count || state->stack[found] != TA_FRAME_LOOK) return TA_STEP_FAIL; /* Not in a lookaround. */
            uint32_t *look = state->stack + found;
            uint32_t after = look[1], start = look[2], kind = look[3];
            if (kind & TA_REGEXP_LOOK_NEGATIVE) {
                /* The body matched: undo its writes, drop the frame, and fail. */
                while (state->stack_count > found + TA_REGEXP_FRAME_WORDS) {
                    state->stack_count -= TA_REGEXP_FRAME_WORDS;
                    const uint32_t *frame = state->stack + state->stack_count;
                    if (frame[0] == TA_FRAME_TRAIL) state->slots[frame[1]] = frame[2];
                }
                state->stack_count = found;
                return TA_STEP_FAIL;
            }
            /* Keep the body's trail (its captures stay, and later backtracking undoes them); drop its
             * choices: a lookaround is atomic. */
            uint32_t kept = found;
            for (uint32_t frame = found + TA_REGEXP_FRAME_WORDS; frame < state->stack_count; frame += TA_REGEXP_FRAME_WORDS) {
                if (state->stack[frame] != TA_FRAME_TRAIL) continue;
                for (uint32_t word = 0; word < TA_REGEXP_FRAME_WORDS; ++word)
                    state->stack[kept + word] = state->stack[frame + word];
                kept += TA_REGEXP_FRAME_WORDS;
            }
            state->stack_count = kept;
            state->position = start;
            state->pc = after;
            return TA_STEP_GO;
        }
        default:
            return TA_STEP_FAIL;
    }
}

ta_regexp_status ta_regexp_run(const ta_regexp_match *match, ta_regexp_state *state, uint64_t *fuel)
{
    const ta_regexp_program *program = match->program;
    ta_machine machine = {
        .code = program->code.data, .input = match->input.data, .length = (uint32_t)(match->input.length / 2),
        .unicode = (program->flags & (TA_REGEXP_UNICODE | TA_REGEXP_UNICODE_SETS)) != 0,
        .slot_count = 2 * program->captures + program->registers, .state = state,
    };
    bool anchored_start = !(program->flags & TA_REGEXP_MULTILINE) &&
        ((program->code.length >= 2 && machine.code[0] == TA_REGEXP_OP_LINE_START && machine.code[1] == 0) ||
         (program->code.length >= 5 && machine.code[0] == TA_REGEXP_OP_SAVE &&
          machine.code[3] == TA_REGEXP_OP_LINE_START && machine.code[4] == 0));
    bool single_start = match->sticky || anchored_start;
    /* A search skips the starts no match begins at. */
    if (!single_start && program->first.length && (program->first.data[0] & TA_REGEXP_FIRST_READY))
        machine.first = program->first.data;
    if (!state->phase) {
        state->phase = 1;
        state->start = match->start;
        if (match->start > machine.length || (anchored_start && match->start > 0)) return TA_REGEXP_FAILED;
        /* With u or v the input is code points: a start inside a pair is the pair's (22.2.7.2). */
        if (machine.unicode && state->start > 0 && state->start < machine.length) {
            uint32_t unit = ta_vm_input_unit(&machine, state->start), lead = ta_vm_input_unit(&machine, state->start - 1);
            if (unit >= 0xDC00 && unit <= 0xDFFF && lead >= 0xD800 && lead <= 0xDBFF) --state->start;
        }
        ta_vm_begin_attempt(&machine);
        if (machine.first) ta_vm_skip(&machine);
    }
    for (;;) {
        if (!*fuel) return TA_REGEXP_PAUSED;
        --*fuel;
        switch (ta_vm_step(&machine)) {
            case TA_STEP_GO: continue;
            case TA_STEP_MATCH: return TA_REGEXP_MATCHED;
            case TA_STEP_SHORT: return TA_REGEXP_SHORT;
            case TA_STEP_FAIL:
                if (ta_vm_backtrack(&machine, fuel)) continue;
                if (!ta_vm_next_start(&machine, single_start)) return TA_REGEXP_FAILED;
                if (machine.first) ta_vm_skip(&machine);
                continue;
        }
    }
}

/* The operand bytes of the instruction at code[pc] past its opcode, or UINT32_MAX when it is not one
 * the compiler writes or does not fit. */
static uint32_t ta_vm_instruction_length(ta_bytes code, uint32_t pc)
{
    uint32_t left = (uint32_t)code.length - pc;
    const uint8_t *instruction = code.data + pc;
    uint32_t length;
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_MATCH: case TA_REGEXP_OP_ANY: case TA_REGEXP_OP_ANY_ALL: case TA_REGEXP_OP_LOOK_END: return 1;
        case TA_REGEXP_OP_CHAR: case TA_REGEXP_OP_CHAR_FOLD: case TA_REGEXP_OP_GOTO:
        case TA_REGEXP_OP_SPLIT_NEXT: case TA_REGEXP_OP_SPLIT_JUMP: case TA_REGEXP_OP_RESET: return 5;
        case TA_REGEXP_OP_LINE_START: case TA_REGEXP_OP_LINE_END: return 2;
        case TA_REGEXP_OP_WORD_BOUNDARY: case TA_REGEXP_OP_SAVE: case TA_REGEXP_OP_INCREMENT: return 3;
        case TA_REGEXP_OP_SET: return 7;
        case TA_REGEXP_OP_CHECK: return 9;
        case TA_REGEXP_OP_LOOP: return 16;
        case TA_REGEXP_OP_LOOK: return 6;
        case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD:
            if (left < 6 || ta_regexp_u32(instruction + 2) > (left - 6) / 8) return UINT32_MAX;
            return 6 + 8 * ta_regexp_u32(instruction + 2);
        case TA_REGEXP_OP_BACKREF: case TA_REGEXP_OP_BACKREF_FOLD:
            if (left < 3) return UINT32_MAX;
            return 3 + 2 * ta_regexp_u16(instruction + 1);
        case TA_REGEXP_OP_STAR: {
            if (left < 15) return UINT32_MAX;
            /* The atom: one character, whose length ta_vm_atom_length gives once its count fits. */
            length = ta_regexp_u32(instruction + 10);
            uint32_t kind = instruction[14] & ~(uint32_t)TA_REGEXP_BACKWARD;
            bool single = kind == TA_REGEXP_OP_CHAR || kind == TA_REGEXP_OP_CHAR_FOLD || kind == TA_REGEXP_OP_ANY ||
                          kind == TA_REGEXP_OP_ANY_ALL || kind == TA_REGEXP_OP_CLASS || kind == TA_REGEXP_OP_CLASS_FOLD;
            bool counted = kind != TA_REGEXP_OP_CLASS && kind != TA_REGEXP_OP_CLASS_FOLD ?
                left - 14 >= 5 || kind == TA_REGEXP_OP_ANY || kind == TA_REGEXP_OP_ANY_ALL :
                left - 14 >= 6 && ta_regexp_u32(instruction + 16) <= (left - 20) / 8;
            return single && counted && ta_vm_atom_length(instruction + 14) == length ? 14 + length : UINT32_MAX;
        }
        default: return UINT32_MAX;
    }
}

/* The jump target of a checked instruction, or UINT32_MAX when it has none. */
static uint32_t ta_vm_jump_target(const uint8_t *instruction, uint32_t pc)
{
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_GOTO: case TA_REGEXP_OP_SPLIT_NEXT: case TA_REGEXP_OP_SPLIT_JUMP:
            return pc + 5 + ta_regexp_u32(instruction + 1);
        case TA_REGEXP_OP_LOOP: return pc + 16 + ta_regexp_u32(instruction + 12);
        case TA_REGEXP_OP_LOOK: return pc + 6 + ta_regexp_u32(instruction + 2);
        default: return UINT32_MAX;
    }
}

/* Whether an instruction's slots are in range: captures' groups for a back-reference, registers for
 * what writes a number that is not a position. */
static bool ta_vm_slots_valid(const uint8_t *instruction, const ta_regexp_program *program)
{
    uint32_t slots = 2 * program->captures + program->registers, first_register = 2 * program->captures;
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_SAVE: return ta_regexp_u16(instruction + 1) < slots;
        case TA_REGEXP_OP_RESET:
            return ta_regexp_u16(instruction + 1) <= ta_regexp_u16(instruction + 3) && ta_regexp_u16(instruction + 3) <= slots;
        case TA_REGEXP_OP_SET: case TA_REGEXP_OP_INCREMENT: case TA_REGEXP_OP_LOOP: {
            uint32_t slot = ta_regexp_u16(instruction + 1);
            return slot >= first_register && slot < slots;
        }
        case TA_REGEXP_OP_CHECK:
            return ta_regexp_u16(instruction + 1) < slots && ta_regexp_u16(instruction + 7) < slots;
        case TA_REGEXP_OP_BACKREF: case TA_REGEXP_OP_BACKREF_FOLD:
            for (uint32_t index = 0; index < ta_regexp_u16(instruction + 1); ++index)
                if (ta_regexp_u16(instruction + 3 + 2 * index) >= program->captures) return false;
            return true;
        default: return true;
    }
}

bool ta_regexp_program_check(ta_bytes bytes, ta_buffer *scratch)
{
    ta_regexp_program program;
    if (!ta_regexp_program_read(bytes, &program) || !program.captures || !program.code.length ||
        program.code.length > UINT32_MAX - 64) return false;
    ta_bytes names = program.name_table;
    size_t at = 0;
    for (uint32_t index = 0; index < program.names; ++index) {
        if (names.length - at < 4) return false;
        uint32_t group = ta_regexp_u16(names.data + at), units = ta_regexp_u16(names.data + at + 2);
        if (!group || group >= program.captures || (names.length - at - 4) / 2 < units) return false;
        at += 4 + 2 * (size_t)units;
    }
    if (at != names.length) return false;
    /* One bit per code byte: set where an instruction begins. */
    size_t bitmap = program.code.length / 8 + 1;
    if (scratch->capacity - scratch->length < bitmap) return false;
    uint8_t *starts = scratch->data + scratch->length;
    for (size_t index = 0; index < bitmap; ++index) starts[index] = 0;
    uint32_t pc = 0, last = 0;
    while (pc < program.code.length) {
        uint32_t length = ta_vm_instruction_length(program.code, pc);
        if (length == UINT32_MAX || length > program.code.length - pc ||
            !ta_vm_slots_valid(program.code.data + pc, &program)) return false;
        starts[pc / 8] = (uint8_t)(starts[pc / 8] | (1u << (pc % 8)));
        last = pc;
        pc += length;
    }
    /* The VM never runs off the end: the last instruction ends the match or jumps. */
    uint32_t final = program.code.data[last] & ~(uint32_t)TA_REGEXP_BACKWARD;
    if (final != TA_REGEXP_OP_MATCH && final != TA_REGEXP_OP_GOTO) return false;
    for (pc = 0; pc < program.code.length; pc += ta_vm_instruction_length(program.code, pc)) {
        uint32_t target = ta_vm_jump_target(program.code.data + pc, pc);
        if (target == UINT32_MAX) continue;
        if (target >= program.code.length || !(starts[target / 8] & (1u << (target % 8)))) return false;
    }
    return true;
}
