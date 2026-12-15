/* The regular expression engine (d-regexp-engine): a compiler from a pattern to bytecode and one
 * backtracking VM over it, a loop with an explicit backtrack stack, metered by fuel (d-native-fuel).
 * Neither allocates: the caller lends every buffer, and a short one is a status. */
#ifndef TA_TINYSCRIPT_REGEXP_H
#define TA_TINYSCRIPT_REGEXP_H

#include "internal.h"

/* The flags, in the order RegExp.prototype.flags spells them. */
typedef enum {
    TA_REGEXP_HAS_INDICES = 1, TA_REGEXP_GLOBAL = 2, TA_REGEXP_IGNORE_CASE = 4, TA_REGEXP_MULTILINE = 8,
    TA_REGEXP_DOT_ALL = 16, TA_REGEXP_UNICODE = 32, TA_REGEXP_UNICODE_SETS = 64, TA_REGEXP_STICKY = 128,
    TA_REGEXP_FLAG_COUNT = 8,
} ta_regexp_flag;

typedef enum {
    TA_REGEXP_OK,
    TA_REGEXP_SYNTAX,      /* The pattern or its flags are not valid; the error names why. */
    TA_REGEXP_SHORT,       /* A lent buffer is too small: grow it and call again. */
    TA_REGEXP_MATCHED,
    TA_REGEXP_FAILED,
    TA_REGEXP_PAUSED,      /* The fuel ran out; call again with the same state to go on. */
} ta_regexp_status;

/* Parse flags (UTF-16 units) into a ta_regexp_flag set; false for an unknown or repeated flag. */
bool ta_regexp_parse_flags(ta_bytes units, uint32_t *flags);
/* Write the flags as RegExp.prototype.flags spells them (at most 8 ASCII letters). */
size_t ta_regexp_flags_text(uint32_t flags, char text[TA_REGEXP_FLAG_COUNT]);

typedef struct {
    ta_bytes pattern; /* UTF-16 units. */
    uint32_t flags;
} ta_regexp_source;

typedef struct {
    ta_buffer *program; /* The compiled program is appended. */
    ta_buffer *scratch; /* The parser's stacks, empty on entry and on return. */
    const char *error;  /* Why the pattern is a SyntaxError. */
} ta_regexp_output;

ta_regexp_status ta_regexp_compile(const ta_regexp_source *source, ta_regexp_output *output);

/* A compiled program's header. Its bytes are not aligned: read them with these. first is the
 * TA_REGEXP_FIRST_BYTES after the code, empty in a program compiled without them. */
typedef struct {
    uint32_t flags, captures, registers, names; /* captures counts group 0. */
    ta_bytes name_table, code, first;
} ta_regexp_program;

/* After a program's code: a byte of TA_REGEXP_FIRST_READY (a match begins with one of the units
 * the set names) and TA_REGEXP_FIRST_HIGH (or with any unit from 256 up), then 32 bytes, a bit per
 * unit below 256. */
enum { TA_REGEXP_FIRST_BYTES = 33, TA_REGEXP_FIRST_READY = 1, TA_REGEXP_FIRST_HIGH = 2 };

bool ta_regexp_program_read(ta_bytes bytes, ta_regexp_program *program);
/* The group of the index-th name entry, and the name's units. Duplicate names repeat. */
uint32_t ta_regexp_name_at(const ta_regexp_program *program, uint32_t index, ta_bytes *units);

static const uint32_t TA_REGEXP_UNSET = UINT32_MAX;

/* A match in progress. slots holds two units per capture (start, end; TA_REGEXP_UNSET when it did not
 * participate) and then the registers; stack is the backtrack stack, TA_REGEXP_FRAME_WORDS words a frame. */
typedef struct {
    uint32_t *slots;
    uint32_t *stack;
    uint32_t stack_capacity, stack_count; /* In words. */
    uint32_t pc, position, start;
    uint32_t phase; /* 0 before the first attempt; set by the VM. */
} ta_regexp_state;

typedef struct {
    const ta_regexp_program *program;
    ta_bytes input;   /* UTF-16 units. */
    uint32_t start;   /* The first index to try. */
    bool sticky;      /* Try at start only. */
} ta_regexp_match;

/* Run until a match, a failure, the end of the fuel (PAUSED) or a full stack (SHORT: grow stack, keep
 * its contents and stack_count, and call again). *fuel is decreased by the steps spent. */
ta_regexp_status ta_regexp_run(const ta_regexp_match *match, ta_regexp_state *state, uint64_t *fuel);
/* Whether bytes are a program the VM may run: every instruction whole and one the compiler writes,
 * every jump onto an instruction, every slot in range. An image's programs are checked once, when it
 * is prepared. scratch lends code length / 8 + 1 bytes past its length and keeps its length. */
bool ta_regexp_program_check(ta_bytes bytes, ta_buffer *scratch);

/* The bytecode, shared by the compiler and the VM. Operands follow the opcode little-endian; a jump is
 * an i32 relative to the end of its instruction. An opcode with TA_REGEXP_BACKWARD reads the input
 * before the position (a lookbehind's body). */
typedef enum {
    TA_REGEXP_OP_MATCH = 1,
    TA_REGEXP_OP_CHAR,         /* u32 unit or code point */
    TA_REGEXP_OP_CHAR_FOLD,    /* u32 canonical value; the input is canonicalized */
    TA_REGEXP_OP_ANY,          /* any but a line terminator */
    TA_REGEXP_OP_ANY_ALL,
    TA_REGEXP_OP_CLASS,        /* u8 invert, u32 count, count pairs of u32 (first, last) */
    TA_REGEXP_OP_CLASS_FOLD,   /* the same over canonical values */
    TA_REGEXP_OP_BACKREF,      /* u16 count, count u16 groups: the first that participated */
    TA_REGEXP_OP_BACKREF_FOLD,
    TA_REGEXP_OP_LINE_START,   /* u8 multiline */
    TA_REGEXP_OP_LINE_END,     /* u8 multiline */
    TA_REGEXP_OP_WORD_BOUNDARY, /* u8 (1: \B), u8 (1: the u and i word characters) */
    TA_REGEXP_OP_GOTO,         /* i32 */
    TA_REGEXP_OP_SPLIT_NEXT,   /* i32: try the next instruction first, then the target */
    TA_REGEXP_OP_SPLIT_JUMP,   /* i32: try the target first, then the next instruction */
    TA_REGEXP_OP_SAVE,         /* u16 slot: the position */
    TA_REGEXP_OP_RESET,        /* u16 first slot, u16 last slot (exclusive): unset */
    TA_REGEXP_OP_SET,          /* u16 register, u32 value */
    TA_REGEXP_OP_LOOP,         /* u16 register, u32 min, u32 max, u8 greedy, i32 exit */
    TA_REGEXP_OP_CHECK,        /* u16 count register, u32 min, u16 position register: fail on no progress */
    TA_REGEXP_OP_INCREMENT,    /* u16 register */
    TA_REGEXP_OP_STAR,         /* u32 min, u32 max, u8 greedy, u32 atom length, then the atom */
    TA_REGEXP_OP_LOOK,         /* u8 kind (1 negative, 2 behind), i32 to after its LOOK_END */
    TA_REGEXP_OP_LOOK_END,
    TA_REGEXP_BACKWARD = 0x80,
} ta_regexp_opcode;

enum { TA_REGEXP_LOOK_NEGATIVE = 1, TA_REGEXP_LOOK_BEHIND = 2, TA_REGEXP_FRAME_WORDS = 4,
       TA_REGEXP_HEADER_BYTES = 20 };
static const uint32_t TA_REGEXP_INFINITY = UINT32_MAX;

static inline uint32_t ta_regexp_u16(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8);
}

static inline uint32_t ta_regexp_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) | ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

/* Whether point is in one of a class's count ranges, each two words, sorted. */
static inline bool ta_regexp_class_has(const uint8_t *pairs, uint32_t count, uint32_t point)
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

/* The length of the instruction at pc, for the single-character atoms a STAR repeats. */
static inline uint32_t ta_regexp_atom_length(const uint8_t *instruction)
{
    switch (instruction[0] & ~(uint32_t)TA_REGEXP_BACKWARD) {
        case TA_REGEXP_OP_CHAR: case TA_REGEXP_OP_CHAR_FOLD: return 5;
        case TA_REGEXP_OP_CLASS: case TA_REGEXP_OP_CLASS_FOLD: return 6 + 8 * ta_regexp_u32(instruction + 2);
        default: return 1;
    }
}

/* Canonicalize (ECMA-262, 22.2.2.7.3): simple case folding with u or v, else the single-unit upper case
 * that does not leave ASCII. */
uint32_t ta_regexp_canonicalize(uint32_t point, bool unicode);
bool ta_regexp_line_terminator(uint32_t point);
bool ta_regexp_word_character(uint32_t point, bool unicode_fold);

/* ID_Start, or ID_Continue when not start (source.c), for group names. */
bool ta_unicode_identifier(uint32_t point, bool start);

#endif
