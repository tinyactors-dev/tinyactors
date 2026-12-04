/* The regular expression engine against fixed vectors (tests/regexp-vectors.txt, made from V8 by
 * tools/regexp-vectors.mjs). Each vector runs twice: with fuel to spare and a large stack, and
 * resumed after every 2 to 5 steps with a stack that starts at 8 words and grows on SHORT. The second
 * run compiles in scratch that starts at an odd address, as the executor's workspace may lend it. */
#include <stdio.h>
#include <string.h>
#include "regexp.h"

enum { TA_TEST_UNITS = 4096, TA_TEST_PROGRAM = 1 << 16, TA_TEST_SLOTS = 1024, TA_TEST_STACK = 1 << 20 };
static const uint64_t ta_test_fuel = 100000000;

typedef struct {
    uint8_t pattern[2 * TA_TEST_UNITS], flags[2 * TA_TEST_UNITS], input[2 * TA_TEST_UNITS];
    ta_bytes pattern_units, flag_units, input_units;
    uint32_t start;
    const char *expected;
} ta_test_vector;

typedef struct {
    uint8_t program[TA_TEST_PROGRAM], scratch[TA_TEST_PROGRAM];
    uint32_t slots[TA_TEST_SLOTS], stack[TA_TEST_STACK];
    char answer[4 * TA_TEST_SLOTS * 12];
} ta_test_memory;

/* A field: printable ASCII as is, %XXXX a UTF-16 unit, a lone % the empty text. */
static bool ta_test_field(const char *text, uint8_t *units, ta_bytes *out)
{
    size_t count = 0;
    if (strcmp(text, "%") == 0) { *out = (ta_bytes){units, 0}; return true; }
    while (*text) {
        unsigned unit = (unsigned char)*text;
        if (unit == '%') {
            if (sscanf(text + 1, "%4x", &unit) != 1) return false;
            text += 5;
        } else ++text;
        if (count + 2 > 2 * TA_TEST_UNITS) return false;
        units[count++] = (uint8_t)unit;
        units[count++] = (uint8_t)(unit >> 8);
    }
    *out = (ta_bytes){units, count};
    return true;
}

static bool ta_test_parse(char *line, ta_test_vector *vector)
{
    char *fields[5];
    for (unsigned index = 0; index < 5; ++index) {
        fields[index] = line;
        char *tab = strchr(line, index < 4 ? '\t' : '\n');
        if (!tab && index < 4) return false;
        if (tab) { *tab = 0; line = tab + 1; }
    }
    unsigned start;
    if (sscanf(fields[3], "%u", &start) != 1) return false;
    vector->start = start;
    vector->expected = fields[4];
    return ta_test_field(fields[0], vector->pattern, &vector->pattern_units) &&
           ta_test_field(fields[1], vector->flags, &vector->flag_units) &&
           ta_test_field(fields[2], vector->input, &vector->input_units);
}

/* Run the vector and write its answer as the vectors spell it. slice 0: all the fuel at once. */
static void ta_test_run(const ta_test_vector *vector, ta_test_memory *memory, uint32_t slice)
{
    char *answer = memory->answer;
    uint32_t flags;
    ta_buffer program_buffer = {memory->program, sizeof memory->program, 0};
    ta_buffer scratch_buffer = {memory->scratch + slice % 2, sizeof memory->scratch - slice % 2, 0};
    ta_regexp_output output = {&program_buffer, &scratch_buffer, NULL};
    if (!ta_regexp_parse_flags(vector->flag_units, &flags)) { strcpy(answer, "SyntaxError"); return; }
    ta_regexp_source source = {vector->pattern_units, flags};
    ta_regexp_status status = ta_regexp_compile(&source, &output);
    if (scratch_buffer.length) { strcpy(answer, "scratch not released"); return; }
    if (status != TA_REGEXP_OK) {
        sprintf(answer, status == TA_REGEXP_SYNTAX ? "SyntaxError" : "compile status %d", (int)status);
        return;
    }
    ta_regexp_program compiled;
    if (!ta_regexp_program_read((ta_bytes){memory->program, program_buffer.length}, &compiled) ||
        2 * compiled.captures + compiled.registers > TA_TEST_SLOTS) {
        strcpy(answer, "unreadable program");
        return;
    }
    ta_regexp_state state = {memory->slots, memory->stack, slice ? 8 : TA_TEST_STACK, 0, 0, 0, 0, 0};
    ta_regexp_match match = {&compiled, vector->input_units, vector->start, (flags & TA_REGEXP_STICKY) != 0};
    uint64_t remaining = ta_test_fuel;
    uint32_t step = 0;
    do {
        uint64_t granted = slice ? 2 + step++ % 4 : remaining;
        if (granted > remaining) granted = remaining;
        uint64_t fuel = granted;
        status = ta_regexp_run(&match, &state, &fuel);
        remaining -= granted - fuel;
        if (status == TA_REGEXP_SHORT) {
            if (state.stack_capacity >= TA_TEST_STACK) break;
            state.stack_capacity *= 2;
            status = TA_REGEXP_PAUSED;
        }
    } while (status == TA_REGEXP_PAUSED && remaining);
    if (status == TA_REGEXP_FAILED) { strcpy(answer, "null"); return; }
    if (status != TA_REGEXP_MATCHED) { sprintf(answer, "run status %d", (int)status); return; }
    size_t length = 0;
    for (uint32_t group = 0; group < compiled.captures; ++group) {
        if (group) answer[length++] = ' ';
        if (memory->slots[2 * group] == TA_REGEXP_UNSET) answer[length++] = '-';
        else length += (size_t)sprintf(answer + length, "%u,%u", memory->slots[2 * group], memory->slots[2 * group + 1]);
    }
    answer[length] = 0;
}

int main(int count, char **arguments)
{
    static char line[1 << 16];
    static ta_test_vector vector;
    static ta_test_memory memory;
    if (count != 2) { fprintf(stderr, "usage: regexp-engine-test VECTORS\n"); return 2; }
    FILE *file = fopen(arguments[1], "r");
    if (!file) { fprintf(stderr, "cannot read %s\n", arguments[1]); return 2; }
    unsigned number = 0, vectors = 0, failures = 0;
    while (fgets(line, sizeof line, file)) {
        ++number;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (!ta_test_parse(line, &vector)) {
            fprintf(stderr, "%s:%u: not a vector\n", arguments[1], number);
            ++failures;
            continue;
        }
        ++vectors;
        for (uint32_t slice = 0; slice < 2; ++slice) {
            ta_test_run(&vector, &memory, slice);
            if (strcmp(memory.answer, vector.expected) == 0) continue;
            fprintf(stderr, "%s:%u: %s: got %s, want %s\n", arguments[1], number,
                    slice ? "resumed every 2 to 5 steps, stack from 8 words, scratch at an odd address" : "at once", memory.answer, vector.expected);
            ++failures;
        }
    }
    fclose(file);
    printf("regexp engine: %u vectors, %u failures\n", vectors, failures);
    return failures || !vectors ? 1 : 0;
}
