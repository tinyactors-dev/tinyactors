/* Replay data, as tests/transcripts/compile.xq writes it, and the session
 * both replay drivers run against it: the requests the transcript expects,
 * the clock, the random generator, the program's output and the checks at
 * the end. A driver turns its engine's requests and values into these. */
#ifndef REPLAY_DATA_H
#define REPLAY_DATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct { const uint8_t *data; size_t length; } replay_bytes;

typedef enum {
    VALUE_UNDEFINED, VALUE_NULL, VALUE_FALSE, VALUE_TRUE, VALUE_NUMBER, VALUE_BIGINT,
    VALUE_STRING, VALUE_BYTES, VALUE_ARRAY, VALUE_MAP,
} value_kind;

/* A value of the transcript's data model. Strings are UTF-8. A BigInt is its
 * sign and big-endian magnitude. A map holds count pairs: items[2i] is a key
 * (a string), items[2i + 1] its value. span is the CBOR the value was read
 * from, when it was read from CBOR. */
typedef struct value {
    value_kind kind;
    bool negative;
    double number;
    replay_bytes bytes;
    struct value *items;
    size_t count;
    replay_bytes span;
} value;

typedef struct { char *data; size_t length, capacity; } text;

enum { STEP_REQUEST, STEP_ADVANCE };

typedef struct {
    int kind;
    replay_bytes method;
    value arguments; /* An array. */
    bool throws;
    value reply;
    double milliseconds;
} step;

typedef struct {
    replay_bytes name, path, text, javascript;
} replay_source;

typedef struct {
    replay_bytes name;
    replay_source *sources;
    size_t source_count;
    bool has_export;
    replay_bytes export_name;
    double clock;
    uint64_t seed;
    step *steps;
    size_t step_count;
    replay_bytes stdout_text;
    bool has_result;
    value result;
    int exit;
} replay;

/* A pending timer: its engine's handle and its deadline on the transcript's clock. */
typedef struct { uint64_t id; double deadline; } session_timer;

typedef struct session {
    const replay *replay;
    size_t step;
    size_t requests;
    double now;
    uint64_t random;
    text output;
    bool failed;
    session_timer *timers; /* In the order they were set. */
    size_t timer_count, timer_capacity;
} session;

typedef struct {
    replay_bytes method;
    const value *arguments; /* An array. */
} request_call;

typedef struct {
    int exit; /* 0 done, 1 uncaught exception, 2 the engine failed. */
    const value *result; /* NULL when the export returned nothing. */
    const char *uncaught; /* The uncaught exception, printed when the exit differs. */
} ending;

void *replay_allocate(size_t size);
bool replay_load(const char *path, replay *replay);
bool value_read(replay_bytes *input, value *value);
bool value_equal(const value *left, const value *right);
void value_print(text *output, const value *value);
void text_append(text *output, const char *data, size_t length);
void text_string(text *output, const char *string);
void number_text(text *output, double number);
void bigint_decimal(text *output, const value *integer);
/* A BigInt's magnitude from decimal digits, for engines that print them. */
bool bigint_from_decimal(replay_bytes digits, value *integer);
bool bytes_equal(replay_bytes left, replay_bytes right);
replay_bytes bytes_of(const char *string);

void session_start(session *session, const replay *replay);
/* Match one host request against the next expected one. On success,
 * *answer is the step whose reply answers it; on a mismatch the session
 * prints both requests and fails. */
bool session_request(session *session, const request_call *call, const step **answer);
double session_now(const session *session);
double session_random(session *session);
/* setTimeout and clearTimeout on the transcript's clock, the same on every engine: a timer's
 * deadline is the clock when it is set plus its delay (0 when not positive). When the program has
 * nothing else to run, the driver takes the next timer, the first set of the earliest deadline,
 * which moves the clock to its deadline; false when none is pending. */
void session_timer_set(session *session, uint64_t id, double delay);
void session_timer_cancel(session *session, uint64_t id);
bool session_timer_next(session *session, uint64_t *id);
/* console.log: one value, printed as JavaScript prints a primitive. */
void session_log(session *session, const value *value);
/* Check the output, the result, the exit and that every request came. */
bool session_finish(session *session, const ending *end);
/* Report a driver error and fail the session. */
void session_fail(session *session, const char *message);

#endif
