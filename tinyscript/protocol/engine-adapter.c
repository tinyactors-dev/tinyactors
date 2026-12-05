/* Reference engine adapter for tinyscript host protocol conformance tests, versions 1 and 2.
 * Speaks the newline-delimited JSON stdio protocol described in protocol/README.md
 * against libtinyscript.a. In version 2 it checks every call it makes against the protocol's
 * transition table (host-protocol-states.inc, generated from spec/host-protocol-v2.xml) and
 * reports a call the table does not allow as "violation". */

#include "tinyscript.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host-protocol-states.inc"
/* The at-rest check reads whether a parked session kept only its compact record. */
#include "runtime.h"

enum {
    COMPILER_BYTES = 2 * 1024 * 1024,
    COMPILE_SCRATCH_BYTES = 8 * 1024 * 1024,
    IMAGE_BYTES = 2 * 1024 * 1024,
    PREPARE_BYTES = 4 * 1024 * 1024,
    EXECUTOR_BYTES = 512 * 1024,
    REALM_BYTES = 2 * 1024 * 1024,
    HOST_PACKET_BYTES = 64 * 1024,
    HOST_SCRATCH_BYTES = 64 * 1024,
    RESULT_BYTES = 64 * 1024,
    LINE_BYTES = 128 * 1024,
    DECODE_BYTES = 64 * 1024,
};

typedef struct {
    uint8_t *compiler_memory;
    uint8_t *compile_scratch;
    uint8_t *image_memory;
    uint8_t *prepare_memory;
    uint8_t *executor_memory;
    uint8_t *realm_memory;
    uint8_t *host_packet;
    uint8_t *host_scratch;
    uint8_t *result_storage;
    uint8_t *utf8_storage;
    ta_tinyscript_compiler *compiler;
    ta_tinyscript_module *module;
    ta_tinyscript_executor *executor;
    ta_tinyscript_invocation *realm;
    uint32_t protocol;       /* The version the realm asked for: 1 or 2. */
    uint32_t status;         /* The realm's status as the transition table follows it. */
    uint64_t parked_request; /* The request a reply in EFFECT answers synchronously. */
    char violation[160];     /* The first call the table did not allow, or empty. */
} adapter_state;

/* One call the adapter made: the status it found, the call, what it returned and the case. */
typedef struct {
    uint32_t call;
    uint32_t returned;
    uint32_t reply;
} adapter_call;

typedef struct {
    const char *line;
    const char *key;
} json_query;

static void write_json_string(const uint8_t *data, size_t length);

static const char *status_name(ta_tinyscript_status status)
{
    switch (status) {
        case TA_TINYSCRIPT_OK: return "OK";
        case TA_TINYSCRIPT_INVALID: return "INVALID";
        case TA_TINYSCRIPT_UNSUPPORTED: return "UNSUPPORTED";
        case TA_TINYSCRIPT_LIMIT: return "LIMIT";
        case TA_TINYSCRIPT_TRAP: return "TRAP";
        case TA_TINYSCRIPT_YIELD: return "YIELD";
        case TA_TINYSCRIPT_EFFECT: return "EFFECT";
        case TA_TINYSCRIPT_DONE: return "DONE";
        case TA_TINYSCRIPT_SUSPENDED: return "SUSPENDED";
        case TA_TINYSCRIPT_THROWN: return "THROWN";
        case TA_TINYSCRIPT_NOTIFY: return "NOTIFY";
        default: return "UNKNOWN";
    }
}

/* Follows the status through the call: the table's row for (status, call, returned, case) gives the
 * status after it; a call with no row is a violation of the protocol. */
static void follow(adapter_state *state, adapter_call call)
{
    if (state->protocol != 2) return;
    size_t count = sizeof ta_protocol_transitions / sizeof ta_protocol_transitions[0];
    for (size_t i = 0; i < count; ++i) {
        const ta_protocol_transition *row = &ta_protocol_transitions[i];
        if (row->from == state->status && row->call == call.call && row->returns == call.returned && row->reply == call.reply) {
            state->status = row->to;
            return;
        }
    }
    if (!state->violation[0])
        snprintf(state->violation, sizeof state->violation, "no transition from %s by call %u returning %s (case %u)",
                 status_name((ta_tinyscript_status)state->status), call.call,
                 status_name((ta_tinyscript_status)call.returned), call.reply);
    state->status = call.returned;
}

/* Ends a JSON reply: the violation, once, if a call made one. */
static void end_reply(adapter_state *state)
{
    if (state->violation[0]) {
        fputs(",\"violation\":", stdout);
        write_json_string((const uint8_t *)state->violation, strlen(state->violation));
        state->violation[0] = 0;
    }
    puts("}");
}

static void write_json_string(const uint8_t *data, size_t length)
{
    putchar('"');
    for (size_t i = 0; i < length; ++i) {
        unsigned char byte = data[i];
        if (byte == '"') fputs("\\\"", stdout);
        else if (byte == '\\') fputs("\\\\", stdout);
        else if (byte == '\n') fputs("\\n", stdout);
        else if (byte == '\r') fputs("\\r", stdout);
        else if (byte == '\t') fputs("\\t", stdout);
        else if (byte < 0x20) printf("\\u%04x", (unsigned)byte);
        else putchar((int)byte);
    }
    putchar('"');
}

static void write_hex_string(ta_tinyscript_bytes bytes)
{
    static const char digits[] = "0123456789abcdef";
    putchar('"');
    for (size_t i = 0; i < bytes.length; ++i) {
        putchar(digits[bytes.data[i] >> 4]);
        putchar(digits[bytes.data[i] & 0x0f]);
    }
    putchar('"');
}

static int hex_nibble(char value)
{
    if (value >= '0' && value <= '9') return value - '0';
    if (value >= 'a' && value <= 'f') return value - 'a' + 10;
    if (value >= 'A' && value <= 'F') return value - 'A' + 10;
    return -1;
}

static bool decode_hex(ta_tinyscript_bytes hex, ta_tinyscript_buffer *output)
{
    if ((hex.length & 1u) != 0 || hex.length / 2 > output->capacity) return false;
    size_t count = hex.length / 2;
    for (size_t i = 0; i < count; ++i) {
        int hi = hex_nibble((char)hex.data[i * 2]);
        int lo = hex_nibble((char)hex.data[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        output->data[i] = (uint8_t)((hi << 4) | lo);
    }
    output->length = count;
    return true;
}

static const char *find_json_value(json_query query)
{
    char needle[128];
    int written = snprintf(needle, sizeof needle, "\"%s\":", query.key);
    if (written <= 0 || (size_t)written >= sizeof needle) return NULL;
    const char *found = strstr(query.line, needle);
    if (!found) return NULL;
    found += written;
    while (*found == ' ' || *found == '\t') ++found;
    return found;
}

static bool json_read_string(json_query query, ta_tinyscript_buffer *output)
{
    const char *cursor = find_json_value(query);
    if (!cursor || *cursor != '"') return false;
    ++cursor;
    size_t used = 0;
    while (*cursor && *cursor != '"') {
        uint8_t byte;
        if (*cursor == '\\') {
            ++cursor;
            if (!*cursor) return false;
            if (*cursor == 'n') byte = '\n';
            else if (*cursor == 'r') byte = '\r';
            else if (*cursor == 't') byte = '\t';
            else if (*cursor == '"' || *cursor == '\\' || *cursor == '/') byte = (uint8_t)*cursor;
            else if (*cursor == 'u') {
                unsigned code = 0;
                for (unsigned i = 0; i < 4; ++i) {
                    int n = hex_nibble(cursor[1 + i]);
                    if (n < 0) return false;
                    code = (code << 4) | (unsigned)n;
                }
                cursor += 4;
                if (code < 0x80) {
                    byte = (uint8_t)code;
                } else if (code < 0x800) {
                    if (used + 2 >= output->capacity) return false;
                    output->data[used++] = (uint8_t)(0xc0 | (code >> 6));
                    byte = (uint8_t)(0x80 | (code & 0x3f));
                } else {
                    if (used + 3 >= output->capacity) return false;
                    output->data[used++] = (uint8_t)(0xe0 | (code >> 12));
                    output->data[used++] = (uint8_t)(0x80 | ((code >> 6) & 0x3f));
                    byte = (uint8_t)(0x80 | (code & 0x3f));
                }
            } else return false;
        } else {
            byte = (uint8_t)*cursor;
        }
        if (used + 1 >= output->capacity) return false;
        output->data[used++] = byte;
        ++cursor;
    }
    if (*cursor != '"') return false;
    output->data[used] = 0;
    output->length = used;
    return true;
}

static bool json_read_bool(json_query query, bool fallback)
{
    const char *cursor = find_json_value(query);
    if (!cursor) return fallback;
    if (strncmp(cursor, "true", 4) == 0) return true;
    if (strncmp(cursor, "false", 5) == 0) return false;
    return fallback;
}

static uint64_t json_read_u64(json_query query, uint64_t fallback)
{
    const char *cursor = find_json_value(query);
    if (!cursor || *cursor < '0' || *cursor > '9') return fallback;
    return strtoull(cursor, NULL, 10);
}

static void reset_session(adapter_state *state)
{
    if (state->realm) {
        ta_tinyscript_close_realm(state->realm);
        state->realm = NULL;
    }
    if (state->executor) {
        ta_tinyscript_close_executor(state->executor);
        state->executor = NULL;
    }
    state->module = NULL;
}

static void handle_start(adapter_state *state, const char *line, ta_tinyscript_buffer *scratch)
{
    reset_session(state);
    if (!json_read_string((json_query){line, "script"}, scratch)) {
        puts("{\"ok\":false,\"error\":\"missing script\"}");
        return;
    }
    bool attach_buffers = json_read_bool((json_query){line, "hostBuffers"}, true);
    state->protocol = (uint32_t)json_read_u64((json_query){line, "protocol"}, 1);
    static const char source_name[] = "main.ts";
    ta_tinyscript_source source = {
        .name = {(const uint8_t *)source_name, sizeof source_name - 1},
        .text = {scratch->data, scratch->length},
    };
    ta_tinyscript_compile_request compile_request = {
        .sources = &source,
        .source_count = 1,
        .entry_source = 0,
        .workspace = {state->compile_scratch, COMPILE_SCRATCH_BYTES, 0},
    };
    ta_tinyscript_compile_result compile_result = {
        .image = {state->image_memory, IMAGE_BYTES, 0},
    };
    ta_tinyscript_status status = ta_tinyscript_compile_with(state->compiler, &compile_request, &compile_result);
    if (status != TA_TINYSCRIPT_OK) {
        fputs("{\"ok\":false,\"error\":", stdout);
        const char *message = compile_result.diagnostic.message ? compile_result.diagnostic.message : status_name(status);
        write_json_string((const uint8_t *)message, strlen(message));
        puts("}");
        return;
    }
    ta_tinyscript_prepare_request prepare_request = {
        .image = {compile_result.image.data, compile_result.image.length},
        .workspace = {state->prepare_memory, PREPARE_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepare_result = {0};
    status = ta_tinyscript_prepare(&prepare_request, &prepare_result);
    if (status != TA_TINYSCRIPT_OK) {
        printf("{\"ok\":false,\"error\":\"prepare:%s\"}\n", status_name(status));
        return;
    }
    state->module = prepare_result.module;

    ta_tinyscript_executor_request executor_request = {
        .workspace = {state->executor_memory, EXECUTOR_BYTES, 0},
    };
    status = ta_tinyscript_open_executor(&executor_request, &state->executor);
    if (status != TA_TINYSCRIPT_OK) {
        printf("{\"ok\":false,\"error\":\"executor:%s\"}\n", status_name(status));
        return;
    }
    ta_tinyscript_realm_request realm_request = {
        .module = state->module,
        .workspace = {state->realm_memory, REALM_BYTES, 0},
        .slot_count = 4,
        .executor = state->executor,
        .host_protocol = state->protocol,
    };
    status = ta_tinyscript_open_realm(&realm_request, &state->realm);
    if (status != TA_TINYSCRIPT_OK) {
        printf("{\"ok\":false,\"error\":\"realm:%s\"}\n", status_name(status));
        return;
    }
    if (attach_buffers) {
        status = ta_tinyscript_set_host_buffers(
            state->realm,
            (ta_tinyscript_buffer){state->host_packet, HOST_PACKET_BYTES, 0},
            (ta_tinyscript_buffer){state->host_scratch, HOST_SCRATCH_BYTES, 0});
        if (status != TA_TINYSCRIPT_OK) {
            printf("{\"ok\":false,\"error\":\"buffers:%s\"}\n", status_name(status));
            return;
        }
    }
    static const char entry_name[] = "main";
    ta_tinyscript_call_request call_request = {
        .name = {(const uint8_t *)entry_name, sizeof entry_name - 1},
    };
    state->status = TA_TINYSCRIPT_OK;
    state->violation[0] = 0;
    status = ta_tinyscript_call(state->realm, &call_request);
    follow(state, (adapter_call){TA_PROTOCOL_CALL_CALL, status, TA_PROTOCOL_CASE_NONE});
    if (status != TA_TINYSCRIPT_OK) {
        printf("{\"ok\":false,\"error\":\"call:%s\"}\n", status_name(status));
        return;
    }
    puts("{\"ok\":true}");
}

static void format_result_field(adapter_state *state, const ta_tinyscript_outcome *outcome)
{
    ta_tinyscript_buffer storage = {state->result_storage, RESULT_BYTES, 0};
    ta_tinyscript_value value = {0};
    ta_tinyscript_status read_status = ta_tinyscript_read_result(state->realm, &storage, &value);
    if (read_status != TA_TINYSCRIPT_OK) {
        if (outcome->has_result) {
            char formatted[64];
            int length = snprintf(formatted, sizeof formatted, "%.17g", outcome->number);
            if (length > 0) {
                fputs(",\"result\":", stdout);
                write_json_string((const uint8_t *)formatted, (size_t)length);
            }
        }
        return;
    }
    fputs(",\"result\":", stdout);
    if (value.kind == TA_TINYSCRIPT_STRING_VALUE) {
        ta_tinyscript_buffer utf8 = {state->utf8_storage, RESULT_BYTES, 0};
        if (ta_tinyscript_encode_utf8(value.bytes, &utf8) == TA_TINYSCRIPT_OK) {
            write_json_string(utf8.data, utf8.length);
            return;
        }
    } else if (value.kind == TA_TINYSCRIPT_NUMBER_VALUE) {
        char formatted[64];
        int length = snprintf(formatted, sizeof formatted, "%.17g", value.number);
        if (length > 0) {
            write_json_string((const uint8_t *)formatted, (size_t)length);
            return;
        }
    } else if (value.kind == TA_TINYSCRIPT_BOOLEAN_VALUE) {
        fputs(value.number != 0 ? "\"true\"" : "\"false\"", stdout);
        return;
    } else if (value.kind == TA_TINYSCRIPT_NULL_VALUE) {
        fputs("\"null\"", stdout);
        return;
    } else if (value.kind == TA_TINYSCRIPT_UNDEFINED_VALUE) {
        fputs("\"undefined\"", stdout);
        return;
    }
    fputs("\"\"", stdout);
}

static void handle_run(adapter_state *state, const char *line)
{
    if (!state->realm) {
        puts("{\"status\":\"INVALID\"}");
        return;
    }
    uint64_t fuel = json_read_u64((json_query){line, "fuel"}, 10000000);
    ta_tinyscript_outcome outcome = {0};
    ta_tinyscript_status status = ta_tinyscript_run(state->realm, fuel, &outcome);
    follow(state, (adapter_call){TA_PROTOCOL_CALL_RUN, status, TA_PROTOCOL_CASE_NONE});
    printf("{\"status\":\"%s\",\"instructions\":%llu",
           status_name(status), (unsigned long long)outcome.instructions);
    if (status == TA_TINYSCRIPT_EFFECT || status == TA_TINYSCRIPT_NOTIFY) {
        if (status == TA_TINYSCRIPT_EFFECT) state->parked_request = outcome.request;
        printf(",\"requestID\":%llu,\"messageHex\":", (unsigned long long)outcome.request);
        write_hex_string(outcome.message);
    } else if (status == TA_TINYSCRIPT_DONE || status == TA_TINYSCRIPT_THROWN) {
        format_result_field(state, &outcome);
    }
    end_reply(state);
}

/* A reply frame's id: the unsigned after its head and kind (an accepted reply is well-formed). */
static uint64_t reply_id(ta_tinyscript_bytes frame)
{
    if (frame.length < 3) return 0;
    uint8_t head = frame.data[2];
    if (head < 24) return head;
    size_t width = head == 24 ? 1 : head == 25 ? 2 : head == 26 ? 4 : 8;
    uint64_t id = 0;
    for (size_t i = 0; i < width && 3 + i < frame.length; ++i) id = (id << 8) | frame.data[3 + i];
    return id;
}

static void handle_reply(adapter_state *state, const char *line, ta_tinyscript_buffer *scratch)
{
    if (!state->realm || !json_read_string((json_query){line, "replyHex"}, scratch)) {
        puts("{\"status\":\"INVALID\"}");
        return;
    }
    ta_tinyscript_buffer decoded = {state->utf8_storage, RESULT_BYTES, 0};
    if (!decode_hex((ta_tinyscript_bytes){scratch->data, scratch->length}, &decoded)) {
        puts("{\"status\":\"INVALID\"}");
        return;
    }
    ta_tinyscript_status status = ta_tinyscript_reply(
        state->realm, (ta_tinyscript_bytes){decoded.data, decoded.length});
    /* The case: a refusal, the parked request's reply, or an async request's. */
    uint32_t reply = TA_PROTOCOL_CASE_REFUSED;
    if (status == TA_TINYSCRIPT_OK) {
        uint64_t id = reply_id((ta_tinyscript_bytes){decoded.data, decoded.length});
        reply = state->status == TA_TINYSCRIPT_EFFECT && id == state->parked_request ?
            TA_PROTOCOL_CASE_SYNC_REPLY : TA_PROTOCOL_CASE_ASYNC_REPLY;
    }
    follow(state, (adapter_call){TA_PROTOCOL_CALL_REPLY, status, reply});
    printf("{\"status\":\"%s\"", status_name(status));
    end_reply(state);
}

static void handle_start_jobs(adapter_state *state)
{
    if (!state->realm) {
        puts("{\"status\":\"INVALID\"}");
        return;
    }
    ta_tinyscript_status status = ta_tinyscript_run_jobs(state->realm);
    follow(state, (adapter_call){TA_PROTOCOL_CALL_RUN_JOBS, status, TA_PROTOCOL_CASE_NONE});
    printf("{\"status\":\"%s\"", status_name(status));
    end_reply(state);
}

/* Another realm opens on the executor and closes again: the session is parked meanwhile, and swapped
 * back in by its next call. */
static void handle_park(adapter_state *state)
{
    uint8_t *memory = malloc(REALM_BYTES);
    ta_tinyscript_invocation *other = NULL;
    ta_tinyscript_status status = memory ? ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){
        .module = state->module, .workspace = {memory, REALM_BYTES, 0}, .slot_count = 4,
        .executor = state->executor, .host_protocol = state->protocol}, &other) : TA_TINYSCRIPT_LIMIT;
    if (other) ta_tinyscript_close_realm(other);
    free(memory);
    printf("{\"status\":\"%s\"}\n", status_name(status));
}

static void handle_collect(adapter_state *state)
{
    if (!state->realm) {
        puts("{\"status\":\"INVALID\"}");
        return;
    }
    ta_tinyscript_collection collection = {0};
    ta_tinyscript_status status = ta_tinyscript_collect(
        state->realm, (ta_tinyscript_buffer){state->result_storage, RESULT_BYTES, 0}, &collection);
    follow(state, (adapter_call){TA_PROTOCOL_CALL_COLLECT, status, TA_PROTOCOL_CASE_NONE});
    printf("{\"status\":\"%s\"", status_name(status));
    end_reply(state);
}

static void handle_buffer_check(adapter_state *state, const char *line, ta_tinyscript_buffer *scratch)
{
    uint32_t protocol = (uint32_t)json_read_u64((json_query){line, "protocol"}, 1);
    if (!json_read_string((json_query){line, "id"}, scratch)) {
        puts("{\"status\":\"INVALID\"}");
        return;
    }
    /* This check is of a version 1 realm whatever the vectors' version. */
    if (strcmp((const char *)scratch->data, "v1-refuses-async") == 0) protocol = 1;
    static const char probe_script[] =
        "import { request, requestAsync } from \"tinyscript:host\"; export function main(): number { return request(\"echo\", [1]); }"
        " export function later(): void { requestAsync(\"echo\", [1]); }";

    reset_session(state);
    static const char source_name[] = "probe.ts";
    ta_tinyscript_source source = {
        .name = {(const uint8_t *)source_name, sizeof source_name - 1},
        .text = {(const uint8_t *)probe_script, sizeof probe_script - 1},
    };
    ta_tinyscript_compile_request compile_request = {
        .sources = &source, .source_count = 1, .entry_source = 0,
        .workspace = {state->compile_scratch, COMPILE_SCRATCH_BYTES, 0},
    };
    ta_tinyscript_compile_result compile_result = {.image = {state->image_memory, IMAGE_BYTES, 0}};
    if (ta_tinyscript_compile_with(state->compiler, &compile_request, &compile_result) != TA_TINYSCRIPT_OK) {
        puts("{\"status\":\"TRAP\"}");
        return;
    }
    ta_tinyscript_prepare_result prepare_result = {0};
    if (ta_tinyscript_prepare(&(ta_tinyscript_prepare_request){
            .image = {compile_result.image.data, compile_result.image.length},
            .workspace = {state->prepare_memory, PREPARE_BYTES, 0},
        }, &prepare_result) != TA_TINYSCRIPT_OK) {
        puts("{\"status\":\"TRAP\"}");
        return;
    }
    state->module = prepare_result.module;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){
            .workspace = {state->executor_memory, EXECUTOR_BYTES, 0},
        }, &state->executor) != TA_TINYSCRIPT_OK) {
        puts("{\"status\":\"TRAP\"}");
        return;
    }
    if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){
            .module = state->module,
            .workspace = {state->realm_memory, REALM_BYTES, 0},
            .slot_count = 4,
            .executor = state->executor,
            .host_protocol = protocol,
        }, &state->realm) != TA_TINYSCRIPT_OK) {
        puts("{\"status\":\"TRAP\"}");
        return;
    }

    const char *check_id = (const char *)scratch->data;
    ta_tinyscript_status result = TA_TINYSCRIPT_TRAP;
    if (strcmp(check_id, "protocol-version-api") == 0) {
        result = ta_tinyscript_host_protocol_version() == 2 ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_TRAP;
    } else if (strcmp(check_id, "overlap-packet-scratch") == 0) {
        ta_tinyscript_buffer packet = {state->host_packet, 1024, 0};
        ta_tinyscript_buffer overlap = {state->host_packet + 512, 1024, 0};
        result = ta_tinyscript_set_host_buffers(state->realm, packet, overlap);
    } else if (strcmp(check_id, "overlap-workspace") == 0 || strcmp(check_id, "overlap-packet-workspace") == 0) {
        ta_tinyscript_buffer in_workspace = {state->realm_memory + 64, 1024, 0};
        ta_tinyscript_buffer good_scratch = {state->host_scratch, 1024, 0};
        result = ta_tinyscript_set_host_buffers(state->realm, in_workspace, good_scratch);
    } else if (strcmp(check_id, "collect-clears-effect-message") == 0) {
        /* Parked on a request, a collection leaves the request parked and its message empty. */
        static const char entry_name[] = "main";
        ta_tinyscript_outcome outcome = {0}, after = {0};
        ta_tinyscript_collection collection = {0};
        if (ta_tinyscript_set_host_buffers(state->realm, (ta_tinyscript_buffer){state->host_packet, HOST_PACKET_BYTES, 0},
                (ta_tinyscript_buffer){state->host_scratch, HOST_SCRATCH_BYTES, 0}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_call(state->realm, &(ta_tinyscript_call_request){
                .name = {(const uint8_t *)entry_name, sizeof entry_name - 1}}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(state->realm, 10000000, &outcome) == TA_TINYSCRIPT_EFFECT &&
            ta_tinyscript_collect(state->realm, (ta_tinyscript_buffer){state->result_storage, RESULT_BYTES, 0},
                &collection) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(state->realm, 5, &after) == TA_TINYSCRIPT_EFFECT && after.message.length == 0 &&
            after.request == outcome.request)
            result = TA_TINYSCRIPT_OK;
    } else if (strcmp(check_id, "hibernation-refused-in-flight") == 0 || strcmp(check_id, "v1-refuses-async") == 0) {
        /* With an async request in flight, read_globals refuses; a version 1 realm refuses the request. */
        static const char entry_name[] = "later";
        ta_tinyscript_outcome outcome = {0};
        ta_tinyscript_status ran = TA_TINYSCRIPT_TRAP;
        if (ta_tinyscript_set_host_buffers(state->realm, (ta_tinyscript_buffer){state->host_packet, HOST_PACKET_BYTES, 0},
                (ta_tinyscript_buffer){state->host_scratch, HOST_SCRATCH_BYTES, 0}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_call(state->realm, &(ta_tinyscript_call_request){
                .name = {(const uint8_t *)entry_name, sizeof entry_name - 1}}) == TA_TINYSCRIPT_OK)
            ran = ta_tinyscript_run(state->realm, 10000000, &outcome);
        if (strcmp(check_id, "v1-refuses-async") == 0) {
            result = ran;
        } else if (ran == TA_TINYSCRIPT_NOTIFY && ta_tinyscript_run(state->realm, 10000000, &outcome) == TA_TINYSCRIPT_DONE) {
            ta_tinyscript_buffer output = {state->result_storage, RESULT_BYTES, 0};
            result = ta_tinyscript_read_globals(state->realm, &(ta_tinyscript_globals_read){
                .scratch = {state->utf8_storage, RESULT_BYTES, 0}}, &output);
        }
    } else if (strcmp(check_id, "at-rest-with-host-buffers") == 0) {
        /* An idle realm with host buffers, parked by another realm's opening, keeps only its compact
         * record (parked is 0), and its buffers serve its next request. */
        static const char entry_name[] = "main";
        static const uint8_t reply_v1[] = {0x83, 0x01, 0x01, 0x01}, reply_v2[] = {0x83, 0x02, 0x01, 0x01};
        ta_tinyscript_outcome outcome = {0};
        ta_tinyscript_invocation *other = NULL;
        uint8_t *other_memory = malloc(REALM_BYTES);
        ta_tinyscript_call_request call = {.name = {(const uint8_t *)entry_name, sizeof entry_name - 1}};
        ta_tinyscript_bytes reply = protocol == 2 ? (ta_tinyscript_bytes){reply_v2, sizeof reply_v2} :
            (ta_tinyscript_bytes){reply_v1, sizeof reply_v1};
        if (other_memory &&
            ta_tinyscript_set_host_buffers(state->realm, (ta_tinyscript_buffer){state->host_packet, HOST_PACKET_BYTES, 0},
                (ta_tinyscript_buffer){state->host_scratch, HOST_SCRATCH_BYTES, 0}) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_call(state->realm, &call) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(state->realm, 10000000, &outcome) == TA_TINYSCRIPT_EFFECT &&
            ta_tinyscript_reply(state->realm, reply) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(state->realm, 10000000, &outcome) == TA_TINYSCRIPT_DONE &&
            ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){
                .module = state->module, .workspace = {other_memory, REALM_BYTES, 0}, .slot_count = 4,
                .executor = state->executor, .host_protocol = protocol}, &other) == TA_TINYSCRIPT_OK &&
            state->realm->parked == 0 &&
            ta_tinyscript_call(state->realm, &call) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(state->realm, 10000000, &outcome) == TA_TINYSCRIPT_EFFECT &&
            outcome.message.data == state->host_packet)
            result = TA_TINYSCRIPT_OK;
        if (other) ta_tinyscript_close_realm(other);
        free(other_memory);
    } else if (strcmp(check_id, "replace-while-effect") == 0 ||
               strcmp(check_id, "run-while-effect-zero-fuel") == 0) {
        ta_tinyscript_buffer packet = {state->host_packet, HOST_PACKET_BYTES, 0};
        ta_tinyscript_buffer scratch_buffer = {state->host_scratch, HOST_SCRATCH_BYTES, 0};
        static const char entry_name[] = "main";
        ta_tinyscript_outcome outcome = {0};
        if (ta_tinyscript_set_host_buffers(state->realm, packet, scratch_buffer) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_call(state->realm, &(ta_tinyscript_call_request){
                .name = {(const uint8_t *)entry_name, sizeof entry_name - 1},
            }) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_run(state->realm, 10000000, &outcome) == TA_TINYSCRIPT_EFFECT) {
            if (strcmp(check_id, "replace-while-effect") == 0) {
                result = ta_tinyscript_set_host_buffers(state->realm, packet, scratch_buffer);
            } else {
                ta_tinyscript_outcome second = {0};
                ta_tinyscript_status second_status = ta_tinyscript_run(state->realm, 5, &second);
                result = (second_status == TA_TINYSCRIPT_EFFECT && second.instructions == 0) ?
                    TA_TINYSCRIPT_EFFECT : TA_TINYSCRIPT_TRAP;
            }
        }
    }
    printf("{\"status\":\"%s\"}\n", status_name(result));
}

static bool init_adapter(adapter_state *state)
{
    state->compiler_memory = malloc(COMPILER_BYTES);
    state->compile_scratch = malloc(COMPILE_SCRATCH_BYTES);
    state->image_memory = malloc(IMAGE_BYTES);
    state->prepare_memory = malloc(PREPARE_BYTES);
    state->executor_memory = malloc(EXECUTOR_BYTES);
    state->realm_memory = malloc(REALM_BYTES);
    state->host_packet = malloc(HOST_PACKET_BYTES);
    state->host_scratch = malloc(HOST_SCRATCH_BYTES);
    state->result_storage = malloc(RESULT_BYTES);
    state->utf8_storage = malloc(RESULT_BYTES);
    if (!state->compiler_memory || !state->compile_scratch || !state->image_memory ||
        !state->prepare_memory || !state->executor_memory || !state->realm_memory ||
        !state->host_packet || !state->host_scratch || !state->result_storage || !state->utf8_storage) {
        return false;
    }
    return ta_tinyscript_compiler_init(
        (ta_tinyscript_buffer){state->compiler_memory, COMPILER_BYTES, 0},
        &state->compiler) == TA_TINYSCRIPT_OK;
}

static void free_adapter(adapter_state *state)
{
    reset_session(state);
    free(state->compiler_memory);
    free(state->compile_scratch);
    free(state->image_memory);
    free(state->prepare_memory);
    free(state->executor_memory);
    free(state->realm_memory);
    free(state->host_packet);
    free(state->host_scratch);
    free(state->result_storage);
    free(state->utf8_storage);
}

int main(void)
{
    adapter_state state = {0};
    char *line = malloc(LINE_BYTES);
    uint8_t *scratch_bytes = malloc(DECODE_BYTES);
    if (!line || !scratch_bytes || !init_adapter(&state)) {
        fputs("adapter initialization failed\n", stderr);
        free(line);
        free(scratch_bytes);
        free_adapter(&state);
        return 1;
    }
    while (fgets(line, LINE_BYTES, stdin) != NULL) {
        ta_tinyscript_buffer op_buffer = {scratch_bytes, DECODE_BYTES, 0};
        if (!json_read_string((json_query){line, "op"}, &op_buffer)) continue;
        if (strcmp((const char *)op_buffer.data, "start") == 0) {
            ta_tinyscript_buffer script_buffer = {scratch_bytes, DECODE_BYTES, 0};
            handle_start(&state, line, &script_buffer);
        } else if (strcmp((const char *)op_buffer.data, "run") == 0) {
            handle_run(&state, line);
        } else if (strcmp((const char *)op_buffer.data, "reply") == 0) {
            ta_tinyscript_buffer reply_buffer = {scratch_bytes, DECODE_BYTES, 0};
            handle_reply(&state, line, &reply_buffer);
        } else if (strcmp((const char *)op_buffer.data, "startJobs") == 0) {
            handle_start_jobs(&state);
        } else if (strcmp((const char *)op_buffer.data, "park") == 0) {
            handle_park(&state);
        } else if (strcmp((const char *)op_buffer.data, "collect") == 0) {
            handle_collect(&state);
        } else if (strcmp((const char *)op_buffer.data, "bufferCheck") == 0) {
            ta_tinyscript_buffer check_buffer = {scratch_bytes, DECODE_BYTES, 0};
            handle_buffer_check(&state, line, &check_buffer);
        }
        fflush(stdout);
    }
    free(line);
    free(scratch_bytes);
    free_adapter(&state);
    return 0;
}
