#define _POSIX_C_SOURCE 200809L
#include "replay-data.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DEPTH_LIMIT = 256, FILE_LIMIT = 64 * 1024 * 1024 };

void *replay_allocate(size_t size)
{
    void *memory = calloc(1, size == 0 ? 1 : size);
    if (memory == NULL) {
        fputs("replay: out of memory\n", stderr);
        exit(2);
    }
    return memory;
}

replay_bytes bytes_of(const char *string)
{
    return (replay_bytes){(const uint8_t *)string, strlen(string)};
}

bool bytes_equal(replay_bytes left, replay_bytes right)
{
    return left.length == right.length && (left.length == 0 || memcmp(left.data, right.data, left.length) == 0);
}

void text_append(text *output, const char *data, size_t length)
{
    if (output->length + length + 1 > output->capacity) {
        size_t capacity = output->capacity ? output->capacity : 256;
        while (capacity < output->length + length + 1) capacity *= 2;
        char *grown = realloc(output->data, capacity);
        if (grown == NULL) {
            fputs("replay: out of memory\n", stderr);
            exit(2);
        }
        output->data = grown;
        output->capacity = capacity;
    }
    if (length) memcpy(output->data + output->length, data, length);
    output->length += length;
    output->data[output->length] = '\0';
}

void text_string(text *output, const char *string)
{
    text_append(output, string, strlen(string));
}

/* --- CBOR --- */

static bool read_head(replay_bytes *input, uint8_t *major, uint64_t *argument)
{
    if (input->length == 0) return false;
    uint8_t initial = input->data[0];
    *major = (uint8_t)(initial >> 5);
    uint8_t information = initial & 31;
    size_t width = information < 24 ? 0 : information == 24 ? 1 : information == 25 ? 2 :
        information == 26 ? 4 : information == 27 ? 8 : 9;
    if (width == 9 || input->length < 1 + width) return false;
    uint64_t result = information < 24 ? information : 0;
    for (size_t index = 0; index < width; ++index) result = result << 8 | input->data[1 + index];
    *argument = result;
    input->data += 1 + width;
    input->length -= 1 + width;
    return true;
}

static double half_float(uint16_t bits)
{
    int exponent = (bits >> 10) & 31;
    double mantissa = bits & 1023;
    double magnitude = exponent == 0 ? ldexp(mantissa, -24) :
        exponent == 31 ? (mantissa == 0 ? INFINITY : NAN) : ldexp(mantissa + 1024, exponent - 25);
    return bits & 0x8000 ? -magnitude : magnitude;
}

typedef struct { replay_bytes *input; value *value; int depth; } reading;

static bool read_item(const reading *state);

static bool read_items(const reading *state, size_t count)
{
    if (count > state->input->length) return false; /* Each item takes a byte at least. */
    state->value->items = replay_allocate(count * sizeof(value));
    for (size_t index = 0; index < count; ++index) {
        reading item = {state->input, &state->value->items[index], state->depth + 1};
        if (!read_item(&item)) return false;
    }
    return true;
}

/* A BigInt's magnitude plus one: CBOR's negative bignum holds -1 - n. */
static replay_bytes increment(replay_bytes magnitude)
{
    uint8_t *data = replay_allocate(magnitude.length + 1);
    memcpy(data + 1, magnitude.data, magnitude.length);
    for (size_t index = magnitude.length + 1; index-- > 0;)
        if (++data[index] != 0) break;
    replay_bytes result = {data, magnitude.length + 1};
    while (result.length && result.data[0] == 0) { ++result.data; --result.length; }
    return result;
}

static replay_bytes strip(replay_bytes magnitude)
{
    while (magnitude.length && magnitude.data[0] == 0) { ++magnitude.data; --magnitude.length; }
    return magnitude;
}

static bool read_item(const reading *state)
{
    replay_bytes *input = state->input;
    value *result = state->value;
    if (state->depth > DEPTH_LIMIT) return false;
    const uint8_t *start = input->data;
    uint8_t major;
    uint64_t argument;
    if (!read_head(input, &major, &argument)) return false;
    *result = (value){0};
    switch (major) {
    case 0: case 1:
        result->kind = VALUE_NUMBER;
        result->number = major == 0 ? (double)argument : -1.0 - (double)argument;
        break;
    case 2: case 3:
        if (argument > input->length) return false;
        result->kind = major == 2 ? VALUE_BYTES : VALUE_STRING;
        result->bytes = (replay_bytes){input->data, (size_t)argument};
        input->data += argument;
        input->length -= (size_t)argument;
        break;
    case 4:
        result->kind = VALUE_ARRAY;
        result->count = (size_t)argument;
        if (argument > SIZE_MAX / 2 || !read_items(state, (size_t)argument)) return false;
        break;
    case 5:
        result->kind = VALUE_MAP;
        result->count = (size_t)argument;
        if (argument > SIZE_MAX / 4 || !read_items(state, (size_t)argument * 2)) return false;
        for (size_t index = 0; index < result->count; ++index)
            if (result->items[2 * index].kind != VALUE_STRING) return false;
        break;
    case 6: {
        if (argument != 2 && argument != 3) return false;
        value magnitude;
        reading inner = {input, &magnitude, state->depth + 1};
        if (!read_item(&inner) || magnitude.kind != VALUE_BYTES) return false;
        result->kind = VALUE_BIGINT;
        result->negative = argument == 3;
        result->bytes = argument == 3 ? increment(magnitude.bytes) : strip(magnitude.bytes);
        break;
    }
    default: {
        uint8_t information = start[0] & 31;
        if (information == 20) result->kind = VALUE_FALSE;
        else if (information == 21) result->kind = VALUE_TRUE;
        else if (information == 22) result->kind = VALUE_NULL;
        else if (information == 23) result->kind = VALUE_UNDEFINED;
        else if (information == 25) { result->kind = VALUE_NUMBER; result->number = half_float((uint16_t)argument); }
        else if (information == 26) {
            uint32_t bits = (uint32_t)argument;
            float single;
            memcpy(&single, &bits, sizeof single);
            result->kind = VALUE_NUMBER;
            result->number = single;
        } else if (information == 27) {
            double number;
            memcpy(&number, &argument, sizeof number);
            result->kind = VALUE_NUMBER;
            result->number = number;
        } else return false;
    }
    }
    result->span = (replay_bytes){start, (size_t)(input->data - start)};
    return true;
}

bool value_read(replay_bytes *input, value *value)
{
    reading state = {input, value, 0};
    return read_item(&state);
}

bool value_equal(const value *left, const value *right)
{
    if (left->kind != right->kind) return false;
    switch (left->kind) {
    case VALUE_NUMBER:
        return left->number == right->number || (isnan(left->number) && isnan(right->number));
    case VALUE_BIGINT:
        return left->negative == right->negative && bytes_equal(left->bytes, right->bytes);
    case VALUE_STRING: case VALUE_BYTES:
        return bytes_equal(left->bytes, right->bytes);
    case VALUE_ARRAY:
        if (left->count != right->count) return false;
        for (size_t index = 0; index < left->count; ++index)
            if (!value_equal(&left->items[index], &right->items[index])) return false;
        return true;
    case VALUE_MAP:
        if (left->count != right->count) return false;
        for (size_t index = 0; index < left->count; ++index) {
            size_t other = 0;
            while (other < right->count && !bytes_equal(left->items[2 * index].bytes, right->items[2 * other].bytes))
                ++other;
            if (other == right->count || !value_equal(&left->items[2 * index + 1], &right->items[2 * other + 1]))
                return false;
        }
        return true;
    default:
        return true;
    }
}

/* --- Printing --- */

/* Number::toString: the shortest digits that read back, placed as
 * ECMA-262 Number::toString places them. */
void number_text(text *output, double number)
{
    if (isnan(number)) { text_string(output, "NaN"); return; }
    if (number == 0) { text_string(output, "0"); return; }
    if (isinf(number)) { text_string(output, number < 0 ? "-Infinity" : "Infinity"); return; }
    if (number < 0) { text_string(output, "-"); number = -number; }
    char scientific[40];
    for (int precision = 1; precision <= 17; ++precision) {
        snprintf(scientific, sizeof scientific, "%.*e", precision - 1, number);
        if (strtod(scientific, NULL) == number) break;
    }
    char digits[24];
    int count = 0;
    char *cursor = scientific;
    for (; *cursor != 'e'; ++cursor)
        if (*cursor >= '0' && *cursor <= '9') digits[count++] = *cursor;
    while (count > 1 && digits[count - 1] == '0') --count;
    int point = atoi(cursor + 1) + 1; /* n of the specification. */
    char buffer[64];
    int length = 0;
    if (count <= point && point <= 21) {
        memcpy(buffer, digits, (size_t)count);
        length = count;
        while (length < point) buffer[length++] = '0';
    } else if (0 < point && point <= 21) {
        memcpy(buffer, digits, (size_t)point);
        buffer[point] = '.';
        memcpy(buffer + point + 1, digits + point, (size_t)(count - point));
        length = count + 1;
    } else if (-6 < point && point <= 0) {
        buffer[length++] = '0';
        buffer[length++] = '.';
        for (int zero = 0; zero < -point; ++zero) buffer[length++] = '0';
        memcpy(buffer + length, digits, (size_t)count);
        length += count;
    } else {
        buffer[length++] = digits[0];
        if (count > 1) {
            buffer[length++] = '.';
            memcpy(buffer + length, digits + 1, (size_t)(count - 1));
            length += count - 1;
        }
        length += snprintf(buffer + length, sizeof buffer - (size_t)length, "e%c%d",
                           point - 1 < 0 ? '-' : '+', abs(point - 1));
    }
    text_append(output, buffer, (size_t)length);
}

void bigint_decimal(text *output, const value *integer)
{
    size_t count = integer->bytes.length;
    uint8_t *work = replay_allocate(count + 1);
    if (count) memcpy(work, integer->bytes.data, count);
    char *digits = replay_allocate(count * 3 + 2);
    size_t produced = 0;
    for (;;) {
        bool zero = true;
        unsigned remainder = 0;
        for (size_t index = 0; index < count; ++index) {
            unsigned current = remainder << 8 | work[index];
            work[index] = (uint8_t)(current / 10);
            remainder = current % 10;
            if (work[index]) zero = false;
        }
        digits[produced++] = (char)('0' + remainder);
        if (zero) break;
    }
    if (integer->negative && !(produced == 1 && digits[0] == '0')) text_string(output, "-");
    while (produced--) text_append(output, &digits[produced], 1);
    free(work);
    free(digits);
}

bool bigint_from_decimal(replay_bytes digits, value *integer)
{
    *integer = (value){.kind = VALUE_BIGINT};
    size_t start = 0;
    if (digits.length && digits.data[0] == '-') { integer->negative = true; start = 1; }
    if (start == digits.length) return false;
    size_t capacity = digits.length / 2 + 2;
    uint8_t *magnitude = replay_allocate(capacity); /* Big-endian, right-aligned. */
    for (size_t index = start; index < digits.length; ++index) {
        if (digits.data[index] < '0' || digits.data[index] > '9') return false;
        unsigned carry = (unsigned)(digits.data[index] - '0');
        for (size_t byte = capacity; byte-- > 0;) {
            unsigned current = magnitude[byte] * 10u + carry;
            magnitude[byte] = (uint8_t)current;
            carry = current >> 8;
        }
    }
    integer->bytes = strip((replay_bytes){magnitude, capacity});
    if (integer->bytes.length == 0) integer->negative = false;
    return true;
}

static void string_literal(text *output, replay_bytes string)
{
    text_string(output, "\"");
    for (size_t index = 0; index < string.length; ++index) {
        uint8_t byte = string.data[index];
        char escape[8];
        if (byte == '"' || byte == '\\') { escape[0] = '\\'; escape[1] = (char)byte; text_append(output, escape, 2); }
        else if (byte == '\n') text_string(output, "\\n");
        else if (byte < 0x20) { snprintf(escape, sizeof escape, "\\u%04x", byte); text_string(output, escape); }
        else text_append(output, (const char *)&byte, 1);
    }
    text_string(output, "\"");
}

void value_print(text *output, const value *value)
{
    switch (value->kind) {
    case VALUE_UNDEFINED: text_string(output, "undefined"); break;
    case VALUE_NULL: text_string(output, "null"); break;
    case VALUE_FALSE: text_string(output, "false"); break;
    case VALUE_TRUE: text_string(output, "true"); break;
    case VALUE_NUMBER: number_text(output, value->number); break;
    case VALUE_BIGINT: bigint_decimal(output, value); text_string(output, "n"); break;
    case VALUE_STRING: string_literal(output, value->bytes); break;
    case VALUE_BYTES:
        text_string(output, "h'");
        for (size_t index = 0; index < value->bytes.length; ++index) {
            char hex[3];
            snprintf(hex, sizeof hex, "%02x", value->bytes.data[index]);
            text_append(output, hex, 2);
        }
        text_string(output, "'");
        break;
    case VALUE_ARRAY:
        text_string(output, "[");
        for (size_t index = 0; index < value->count; ++index) {
            if (index) text_string(output, ", ");
            value_print(output, &value->items[index]);
        }
        text_string(output, "]");
        break;
    case VALUE_MAP:
        text_string(output, "{");
        for (size_t index = 0; index < value->count; ++index) {
            if (index) text_string(output, ", ");
            string_literal(output, value->items[2 * index].bytes);
            text_string(output, ": ");
            value_print(output, &value->items[2 * index + 1]);
        }
        text_string(output, "}");
        break;
    }
}

/* --- Loading --- */

static const value *field(const value *map, const char *key)
{
    for (size_t index = 0; index < map->count; ++index)
        if (bytes_equal(map->items[2 * index].bytes, bytes_of(key))) return &map->items[2 * index + 1];
    return NULL;
}

static bool string_field(const value *map, const char *key, replay_bytes *result)
{
    const value *found = field(map, key);
    if (found == NULL || found->kind != VALUE_STRING) return false;
    *result = found->bytes;
    return true;
}

static bool number_field(const value *map, const char *key, double *result)
{
    const value *found = field(map, key);
    if (found == NULL || found->kind != VALUE_NUMBER) return false;
    *result = found->number;
    return true;
}

static bool load_step(const value *item, step *result)
{
    if (item->kind != VALUE_ARRAY || item->count < 2 || item->items[0].kind != VALUE_NUMBER) return false;
    *result = (step){.kind = (int)item->items[0].number};
    if (result->kind == STEP_ADVANCE) {
        result->milliseconds = item->items[1].number;
        return item->count == 2 && item->items[1].kind == VALUE_NUMBER;
    }
    if (result->kind != STEP_REQUEST || item->count != 5 || item->items[1].kind != VALUE_STRING ||
        item->items[2].kind != VALUE_ARRAY || item->items[3].kind != VALUE_NUMBER) return false;
    result->method = item->items[1].bytes;
    result->arguments = item->items[2];
    result->throws = item->items[3].number != 0;
    result->reply = item->items[4];
    return true;
}

static bool load_source(const value *item, replay_source *result)
{
    if (item->kind != VALUE_ARRAY || item->count != 4) return false;
    for (size_t index = 0; index < 4; ++index)
        if (item->items[index].kind != VALUE_STRING) return false;
    *result = (replay_source){item->items[0].bytes, item->items[1].bytes, item->items[2].bytes, item->items[3].bytes};
    return true;
}

bool replay_load(const char *path, replay *result)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL) return false;
    uint8_t *data = replay_allocate(FILE_LIMIT);
    size_t length = fread(data, 1, FILE_LIMIT, file);
    fclose(file);
    replay_bytes input = {data, length};
    value root;
    if (!value_read(&input, &root) || input.length != 0 || root.kind != VALUE_MAP) return false;
    *result = (replay){0};
    const value *sources = field(&root, "sources");
    const value *steps = field(&root, "steps");
    const value *export_name = field(&root, "export");
    const value *seed = field(&root, "seed");
    double exit_code;
    if (!string_field(&root, "name", &result->name) || !string_field(&root, "stdout", &result->stdout_text) ||
        !number_field(&root, "clock", &result->clock) || !number_field(&root, "exit", &exit_code) ||
        sources == NULL || sources->kind != VALUE_ARRAY || sources->count == 0 ||
        steps == NULL || steps->kind != VALUE_ARRAY || export_name == NULL ||
        seed == NULL || seed->kind != VALUE_NUMBER) return false;
    result->exit = (int)exit_code;
    result->seed = (uint64_t)seed->number;
    result->has_export = export_name->kind == VALUE_STRING;
    if (result->has_export) result->export_name = export_name->bytes;
    result->source_count = sources->count;
    result->sources = replay_allocate(sources->count * sizeof(replay_source));
    for (size_t index = 0; index < sources->count; ++index)
        if (!load_source(&sources->items[index], &result->sources[index])) return false;
    result->step_count = steps->count;
    result->steps = replay_allocate(steps->count * sizeof(step) + 1);
    for (size_t index = 0; index < steps->count; ++index)
        if (!load_step(&steps->items[index], &result->steps[index])) return false;
    const value *expected = field(&root, "result");
    result->has_result = expected != NULL;
    if (expected != NULL) result->result = *expected;
    return true;
}

/* --- The session --- */

static void report(session *session, const char *message)
{
    fprintf(stderr, "%.*s: %s\n", (int)session->replay->name.length,
            (const char *)session->replay->name.data, message);
    session->failed = true;
}

void session_fail(session *session, const char *message)
{
    report(session, message);
}

static void advance(session *session)
{
    while (session->step < session->replay->step_count &&
           session->replay->steps[session->step].kind == STEP_ADVANCE)
        session->now += session->replay->steps[session->step++].milliseconds;
}

void session_start(session *session, const replay *replay)
{
    *session = (struct session){.replay = replay, .now = replay->clock, .random = replay->seed ? replay->seed : 1};
    advance(session);
}

static void print_call(text *output, replay_bytes method, const value *arguments)
{
    text_append(output, (const char *)method.data, method.length);
    text_string(output, "(");
    for (size_t index = 0; index < arguments->count; ++index) {
        if (index) text_string(output, ", ");
        value_print(output, &arguments->items[index]);
    }
    text_string(output, ")");
}

bool session_request(session *session, const request_call *call, const step **answer)
{
    *answer = NULL;
    ++session->requests;
    const step *expected = session->step < session->replay->step_count ?
        &session->replay->steps[session->step] : NULL;
    if (expected != NULL && bytes_equal(expected->method, call->method) &&
        value_equal(&expected->arguments, call->arguments)) {
        *answer = expected;
        ++session->step;
        advance(session);
        return true;
    }
    text message = {0};
    char heading[96];
    snprintf(heading, sizeof heading, "request %zu differs from the transcript\n  expected: ", session->requests);
    text_string(&message, heading);
    if (expected == NULL) text_string(&message, "(no more requests)");
    else print_call(&message, expected->method, &expected->arguments);
    text_string(&message, "\n  actual:   ");
    print_call(&message, call->method, call->arguments);
    report(session, message.data);
    free(message.data);
    return false;
}

double session_now(const session *session)
{
    return floor(session->now);
}

double session_random(session *session)
{
    uint64_t state = session->random; /* xorshift64*, the same sequence on every engine. */
    state ^= state >> 12;
    state ^= state << 25;
    state ^= state >> 27;
    session->random = state;
    return (double)((state * UINT64_C(2685821657736338717)) >> 11) / 9007199254740992.0;
}

void session_timer_set(session *session, uint64_t id, double delay)
{
    if (session->timer_count == session->timer_capacity) {
        session->timer_capacity = session->timer_capacity ? session->timer_capacity * 2 : 16;
        session_timer *grown = replay_allocate(session->timer_capacity * sizeof *grown);
        if (session->timer_count) memcpy(grown, session->timers, session->timer_count * sizeof *grown);
        free(session->timers);
        session->timers = grown;
    }
    session->timers[session->timer_count++] = (session_timer){id, session->now + (delay > 0 ? delay : 0)};
}

static void timer_remove(session *session, size_t index)
{
    memmove(&session->timers[index], &session->timers[index + 1], (session->timer_count - index - 1) * sizeof *session->timers);
    --session->timer_count;
}

void session_timer_cancel(session *session, uint64_t id)
{
    for (size_t index = 0; index < session->timer_count; ++index)
        if (session->timers[index].id == id) {
            timer_remove(session, index);
            return;
        }
}

bool session_timer_next(session *session, uint64_t *id)
{
    if (!session->timer_count) return false;
    size_t next = 0;
    for (size_t index = 1; index < session->timer_count; ++index)
        if (session->timers[index].deadline < session->timers[next].deadline) next = index;
    if (session->timers[next].deadline > session->now) session->now = session->timers[next].deadline;
    *id = session->timers[next].id;
    timer_remove(session, next);
    return true;
}

void session_log(session *session, const value *logged)
{
    switch (logged->kind) {
    case VALUE_STRING: text_append(&session->output, (const char *)logged->bytes.data, logged->bytes.length); break;
    case VALUE_BIGINT: bigint_decimal(&session->output, logged); break;
    default: value_print(&session->output, logged); break;
    }
    text_string(&session->output, "\n");
}

static void print_block(text *output, const char *label, replay_bytes block)
{
    text_string(output, label);
    size_t start = 0;
    for (size_t index = 0; index <= block.length; ++index) {
        if (index == block.length && start == index) break;
        if (index == block.length || block.data[index] == '\n') {
            text_string(output, "\n    | ");
            text_append(output, (const char *)block.data + start, index - start);
            start = index + 1;
        }
    }
    if (block.length && block.data[block.length - 1] != '\n') text_string(output, "\n    (no newline at the end)");
}

bool session_finish(session *session, const ending *end)
{
    const replay *replay = session->replay;
    replay_bytes actual = {(const uint8_t *)session->output.data, session->output.length};
    if (!bytes_equal(actual, replay->stdout_text)) {
        text message = {0};
        text_string(&message, "stdout differs from the transcript");
        print_block(&message, "\n  expected:", replay->stdout_text);
        print_block(&message, "\n  actual:", actual);
        report(session, message.data);
        free(message.data);
    }
    if (session->step < replay->step_count) {
        text message = {0};
        text_string(&message, "the program ended before this request\n  expected: ");
        const step *next = &replay->steps[session->step];
        print_call(&message, next->method, &next->arguments);
        report(session, message.data);
        free(message.data);
    }
    if (end->exit != replay->exit) {
        char message[96];
        snprintf(message, sizeof message, "exit %d, the transcript expects %d", end->exit, replay->exit);
        report(session, message);
        if (end->uncaught != NULL) fprintf(stderr, "  %s\n", end->uncaught);
    }
    if (replay->has_result && end->exit == 0) {
        static const value missing = {.kind = VALUE_UNDEFINED};
        const value *result = end->result != NULL ? end->result : &missing;
        if (!value_equal(result, &replay->result)) {
            text message = {0};
            text_string(&message, "the result differs from the transcript\n  expected: ");
            value_print(&message, &replay->result);
            text_string(&message, "\n  actual:   ");
            value_print(&message, result);
            report(session, message.data);
            free(message.data);
        }
    }
    return !session->failed;
}
