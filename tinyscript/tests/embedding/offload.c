/* Session offloading (ADR 0026): the hashes that bind an offload, then offload and reload. */
#include "support.h"

/* A digest's 64 hexadecimal digits. */
static bool digest_is(const ta_digest *digest, const char *hex)
{
    for (unsigned i = 0; i < TA_DIGEST_BYTES; ++i) {
        unsigned byte;
        if (sscanf(hex + 2 * i, "%2x", &byte) != 1 || byte != digest->bytes[i]) return false;
    }
    return true;
}

static ta_digest sha256_of(ta_bytes bytes)
{
    ta_sha256 hash;
    ta_digest digest;
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, bytes);
    ta_sha256_end(&hash, &digest);
    return digest;
}

/* FIPS 180-4's examples (one block, two blocks, empty), and the two-block message taken a byte at a
 * time and in uneven pieces, which must hash as it does whole. */
static int sha256_vectors(regions memory)
{
    (void)memory;
    static const char two_blocks[] = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    static const char two_blocks_hex[] = "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1";
    ta_digest abc = sha256_of(ta_text("abc")), empty = sha256_of(ta_text("")), two = sha256_of(ta_text(two_blocks));
    ta_sha256 hash;
    ta_digest bytewise, pieces;
    ta_sha256_begin(&hash);
    for (size_t i = 0; i < sizeof two_blocks - 1; ++i) ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks + i, 1});
    ta_sha256_end(&hash, &bytewise);
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks, 3});
    ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks + 3, 50});
    ta_sha256_add(&hash, (ta_bytes){(const uint8_t *)two_blocks + 53, sizeof two_blocks - 54});
    ta_sha256_end(&hash, &pieces);
    /* A million 'a's: many whole blocks through the fast path. */
    static uint8_t million[1000000];
    memset(million, 'a', sizeof million);
    ta_digest many = sha256_of((ta_bytes){million, sizeof million});
    return check(digest_is(&abc, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") &&
                 digest_is(&empty, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") &&
                 digest_is(&two, two_blocks_hex) && digest_is(&bytewise, two_blocks_hex) && digest_is(&pieces, two_blocks_hex) &&
                 digest_is(&many, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"),
                 "SHA-256 gives FIPS 180-4's digests, whole or in pieces");
}

/* RFC 4231's test cases 2 (a short key) and 6 (a key longer than a block, hashed first). */
static int hmac_vectors(regions memory)
{
    (void)memory;
    ta_hmac hmac;
    ta_digest short_key, long_key;
    ta_hmac_begin(&hmac, ta_text("Jefe"));
    ta_hmac_add(&hmac, ta_text("what do ya want "));
    ta_hmac_add(&hmac, ta_text("for nothing?"));
    ta_hmac_end(&hmac, &short_key);
    uint8_t key[131];
    memset(key, 0xaa, sizeof key);
    ta_hmac_begin(&hmac, (ta_bytes){key, sizeof key});
    ta_hmac_add(&hmac, ta_text("Test Using Larger Than Block-Size Key - Hash Key First"));
    ta_hmac_end(&hmac, &long_key);
    return check(digest_is(&short_key, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843") &&
                 digest_is(&long_key, "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54"),
                 "HMAC-SHA-256 gives RFC 4231's digests");
}

/* A program's hash is SHA-256 of its image: two programs of one source agree, another source's
 * differs. Programs of the same intrinsics share the image heap's digest, so the runtime ABI hash is
 * the same for both sources. */
static int program_fingerprints(regions memory)
{
    static const char order[] = "export function main() { return 1; }";
    static const char refund[] = "export function main() { return 2; }";
    const ta_tinyscript_program *first = prepare_source(memory, (ta_tinyscript_source){ta_text("order.ts"), ta_text(order)});
    if (!check(first != NULL, "prepare the first program")) return 0;
    ta_digest first_hash = first->program_hash, first_abi;
    uint64_t first_image = first->image_digest;
    ta_runtime_abi_hash(first, &first_abi);
    const ta_tinyscript_program *again = prepare_source(memory, (ta_tinyscript_source){ta_text("order.ts"), ta_text(order)});
    bool same = again && !memcmp(&again->program_hash, &first_hash, sizeof first_hash);
    const ta_tinyscript_program *other = prepare_source(memory, (ta_tinyscript_source){ta_text("refund.ts"), ta_text(refund)});
    ta_digest other_abi;
    if (other) ta_runtime_abi_hash(other, &other_abi);
    return check(same && other && memcmp(&other->program_hash, &first_hash, sizeof first_hash) != 0 &&
                 other->image_digest == first_image && first_image != 0 && !memcmp(&other_abi, &first_abi, sizeof first_abi),
                 "a program's hash names its image, and its image heap's digest its intrinsics");
}

/* A checkout's state of every kind the heap holds: a class instance (a layout), a Map keyed by
 * objects and strings, a Set, an array with a hole, a BigInt, a symbol-keyed property, a closure's
 * captured counter, a Date, a typed array over an ArrayBuffer and a RegExp made at run time. */
static const char checkout_source[] =
    "class Line { constructor(sku, quantity) { this.sku = sku; this.quantity = quantity; } }\n"
    "const audit = Symbol(\"audit\");\n"
    "const lines = new Map();\n"
    "const seen = new Set();\n"
    "const history = [];\n"
    "let total = 0n;\n"
    "let counter = (() => { let n = 0; return () => ++n; })();\n"
    "const bytes = new Uint8Array(new ArrayBuffer(8), 2, 4);\n"
    "let pattern = null;\n"
    "export function add(quantity) {\n"
    "  const line = new Line(\"sku-\" + counter(), quantity);\n"
    "  lines.set(line, line.sku);\n"
    "  lines.set(line.sku, line);\n"
    "  seen.add(line.sku.length * quantity);\n"
    "  history[quantity] = line;\n"
    "  total += BigInt(quantity) * 1000000000000n;\n"
    "  bytes[quantity % 4] = quantity;\n"
    "  pattern = new RegExp(\"sku-(\\\\d+)\", \"g\");\n"
    "  lines[audit] = { at: new Date(1700000000000 + quantity), quantity };\n"
    "  return lines.size;\n"
    "}\n"
    "export function describe() {\n"
    "  const skus = [];\n"
    "  for (const [key, value] of lines) if (typeof key === \"string\") skus.push(key + \"=\" + value.quantity);\n"
    "  const matched = [...skus.join(\",\").matchAll(pattern)].map((m) => m[1]).join(\"\");\n"
    "  return skus.join(\",\") + \"|\" + [...seen].join(\",\") + \"|\" + history.length + \"|\" + total + \"|\" +\n"
    "    lines[audit].at.getTime() + \"|\" + Array.from(bytes).join(\",\") + \"|\" + matched + \"|\" + counter();\n"
    "}\n";

/* An engine with its own allocator, counted, so a test sees every block a session takes back. */
static ta_tinyscript_engine *counted_engine(void *workspace, heap_count *count)
{
    ta_tinyscript_engine *engine = NULL;
    return ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {workspace, RUN_BYTES, 0},
        .allocator = {count, counted_allocate, counted_release}, .host_packet = {NULL, 65536, 0}, .host_scratch = {NULL, 65536, 0}},
        &engine) == TA_TINYSCRIPT_OK ?
        engine : NULL;
}

/* An export and its one Number argument; NaN for none. */
typedef struct { const char *name; double argument; } export_number;

static ta_tinyscript_status call_export(ta_tinyscript_session *session, export_number export, ta_tinyscript_step *step)
{
    double argument = export.argument;
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = argument};
    ta_tinyscript_status status = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text(export.name),
        .values = argument == argument ? &value : NULL, .argument_count = argument == argument});
    return status == TA_TINYSCRIPT_OK ? ta_tinyscript_run(session, 100000000, step) : status;
}

/* The result of describe() as CBOR, into room. */
static size_t described(ta_tinyscript_session *session, uint8_t *room, size_t capacity)
{
    ta_tinyscript_step step;
    ta_tinyscript_buffer output = {room, capacity, 0};
    if (call_export(session, (export_number){"describe", 0.0 / 0.0}, &step) != TA_TINYSCRIPT_DONE ||
        ta_tinyscript_read_result_cbor(session, &output) != TA_TINYSCRIPT_OK) return 0;
    return output.length;
}

static ta_tinyscript_session *reloaded(const ta_tinyscript_reload_request *request, ta_tinyscript_status *status)
{
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_diagnostic diagnostic;
    *status = ta_tinyscript_session_reload(request, &session, &diagnostic);
    if (*status != TA_TINYSCRIPT_OK) fprintf(stderr, "embedding: reload: %s\n", diagnostic.message);
    return session;
}

/* A session between calls, offloaded, closed and reloaded on another engine, describes itself as
 * the one that never left, and goes on the same way: another call, then describe() again. A short
 * buffer answers LIMIT with the length it needs; the offload under a scope key reloads only with
 * it. */
static int offload_at_rest(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("checkout.ts"), ta_text(checkout_source)});
    heap_count first_count = {0}, second_count = {0};
    ta_tinyscript_engine *first = counted_engine(memory.other_frames, &first_count);
    ta_tinyscript_session *kept = NULL, *moved = NULL;
    ta_tinyscript_step step;
    if (!check(program && first && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = first,
            .workspace = {NULL, 8u << 20, 0}}, &kept) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = first,
            .workspace = {NULL, 8u << 20, 0}}, &moved) == TA_TINYSCRIPT_OK, "open the checkout sessions")) return 0;
    bool ran = true;
    for (int quantity = 1; quantity <= 5; ++quantity)
        ran = ran && call_export(kept, (export_number){"add", quantity}, &step) == TA_TINYSCRIPT_DONE &&
            call_export(moved, (export_number){"add", quantity}, &step) == TA_TINYSCRIPT_DONE;
    static uint8_t blob[1 << 20];
    uint8_t scope[32];
    for (unsigned i = 0; i < sizeof scope; ++i) scope[i] = (uint8_t)(7 * i + 1);
    ta_tinyscript_buffer short_output = {blob, 16, 0};
    bool limited = ta_tinyscript_session_offload(moved, &(ta_tinyscript_offload_request){.scope_key = scope}, &short_output) ==
        TA_TINYSCRIPT_LIMIT && short_output.length > 16;
    ta_tinyscript_buffer output = {blob, short_output.length, 0};
    bool offloaded = ta_tinyscript_session_offload(moved, &(ta_tinyscript_offload_request){.scope_key = scope}, &output) ==
        TA_TINYSCRIPT_OK && output.length == short_output.length;
    fprintf(stderr, "embedding: a checkout of five lines offloads in %zu bytes\n", output.length);
    ta_tinyscript_session_close(moved);
    ta_tinyscript_engine *second = counted_engine(memory.frames, &second_count);
    ta_tinyscript_reload_request request = {.program = program, .engine = second, .workspace = {NULL, 8u << 20, 0},
        .image = {blob, output.length}, .scope_key = scope};
    ta_tinyscript_status status;
    ta_tinyscript_session *back = second ? reloaded(&request, &status) : NULL;
    uint8_t want[512], got[512];
    size_t want_length = described(kept, want, sizeof want), got_length = back ? described(back, got, sizeof got) : 0;
    bool same = want_length && want_length == got_length && !memcmp(want, got, want_length);
    bool again = back && call_export(kept, (export_number){"add", 7}, &step) == TA_TINYSCRIPT_DONE && call_export(back, (export_number){"add", 7}, &step) == TA_TINYSCRIPT_DONE;
    want_length = described(kept, want, sizeof want);
    got_length = back ? described(back, got, sizeof got) : 0;
    bool still = again && want_length && want_length == got_length && !memcmp(want, got, want_length);
    ta_tinyscript_session *unkeyed = NULL;
    request.scope_key = NULL;
    bool scoped = ta_tinyscript_session_reload(&request, &unkeyed, NULL) == TA_TINYSCRIPT_STALE && !unkeyed;
    if (back) ta_tinyscript_session_close(back);
    ta_tinyscript_session_close(kept);
    if (second) ta_tinyscript_engine_close(second);
    ta_tinyscript_engine_close(first);
    return check(ran && limited && offloaded && same && still && scoped && first_count.blocks == 0 && second_count.blocks == 0,
                 "a session between calls reloads as it was, and runs on the same");
}

/* A checkout session with five lines, on engine, and its offload in blob (unkeyed): its length. */
static size_t offloaded_checkout(const ta_tinyscript_program *program, ta_tinyscript_engine *engine, ta_buffer blob)
{
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_step step;
    if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 8u << 20, 0}}, &session) != TA_TINYSCRIPT_OK) return 0;
    bool ran = true;
    for (int quantity = 1; quantity <= 5 && ran; ++quantity) ran = call_export(session, (export_number){"add", quantity}, &step) == TA_TINYSCRIPT_DONE;
    bool offloaded = ran && ta_tinyscript_session_offload(session, NULL, &blob) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(session);
    return offloaded ? blob.length : 0;
}

/* SHA-256's trailer over a changed offload, as an offload of another runtime build would carry. */
static void sign(uint8_t *blob, size_t length)
{
    ta_digest digest = sha256_of((ta_bytes){blob, length - TA_DIGEST_BYTES});
    memcpy(blob + length - TA_DIGEST_BYTES, digest.bytes, TA_DIGEST_BYTES);
}

/* What a reload refuses: another program (a changed hash, and a program of another source) or
 * runtime build, another scope key or none (STALE); a
 * damaged byte, a slot count the offload has not, an offload in the workspace the session would be
 * made in, a request without a program (INVALID). Each
 * leaves the engine as it was. */
static int offload_refusals(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("checkout.ts"), ta_text(checkout_source)});
    heap_count count = {0};
    ta_tinyscript_engine *engine = program ? counted_engine(memory.other_frames, &count) : NULL;
    static uint8_t blob[1 << 16], changed[1 << 16];
    size_t length = engine ? offloaded_checkout(program, engine, (ta_buffer){blob, sizeof blob, 0}) : 0;
    if (!check(length != 0, "offload a checkout")) return 0;
    ta_digest abi;
    ta_runtime_abi_hash(program, &abi);
    uint32_t realms = engine->realms;
    size_t blocks = count.blocks;
    ta_tinyscript_reload_request request = {.program = program, .engine = engine, .workspace = {NULL, 8u << 20, 0},
        .image = {changed, length}};
    int stale = 0, invalid = 0;
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_diagnostic diagnostic;
    /* The runtime ABI hash is the header's third field, the program's hash the fourth. */
    for (unsigned field = 0; field < 2; ++field) {
        memcpy(changed, blob, length);
        changed[12 + field * TA_DIGEST_BYTES] ^= 1;
        sign(changed, length);
        stale += ta_tinyscript_session_reload(&request, &session, &diagnostic) == TA_TINYSCRIPT_STALE && !session &&
            strstr(diagnostic.message, field ? "program" : "runtime") != NULL;
    }
    memcpy(changed, blob, length);
    uint8_t scope[32] = {1};
    request.scope_key = scope;
    stale += ta_tinyscript_session_reload(&request, &session, &diagnostic) == TA_TINYSCRIPT_STALE && strstr(diagnostic.message, "scope");
    request.scope_key = NULL;
    int expected_invalid = 3;
    for (size_t at = 0; at < length; at += length / 7) {
        ++expected_invalid;
        memcpy(changed, blob, length);
        changed[at] ^= 0x10;
        invalid += ta_tinyscript_session_reload(&request, &session, NULL) == TA_TINYSCRIPT_INVALID && !session;
    }
    memcpy(changed, blob, length);
    request.slot_count = 3;
    invalid += ta_tinyscript_session_reload(&request, &session, NULL) == TA_TINYSCRIPT_INVALID;
    request.slot_count = 0;
    /* An offload in the workspace the session would be made in. */
    request.workspace = (ta_buffer){changed, sizeof changed, 0};
    invalid += ta_tinyscript_session_reload(&request, &session, &diagnostic) == TA_TINYSCRIPT_INVALID && !session &&
        strstr(diagnostic.message, "overlaps") != NULL;
    request.workspace = (ta_buffer){NULL, 8u << 20, 0};
    request.slot_count = 0;
    request.program = NULL;
    invalid += ta_tinyscript_session_reload(&request, &session, NULL) == TA_TINYSCRIPT_INVALID;
    request.program = program;
    bool reloads = ta_tinyscript_session_reload(&request, &session, NULL) == TA_TINYSCRIPT_OK;
    if (session) ta_tinyscript_session_close(session);
    session = NULL;
    bool untouched = engine->realms == realms && count.blocks == blocks;
    /* Another program of the same runtime: a refund's, prepared over the checkout's. */
    request.program = prepare_source(memory, (ta_tinyscript_source){ta_text("refund.ts"),
        ta_text("export function refund(amount) { return -amount; }\n")});
    stale += request.program && ta_tinyscript_session_reload(&request, &session, &diagnostic) == TA_TINYSCRIPT_STALE && !session &&
        strstr(diagnostic.message, "program") != NULL;
    ta_tinyscript_engine_close(engine);
    return check(stale == 4 && invalid == expected_invalid && reloads && untouched && count.blocks == 0,
                 "a reload refuses another program, build or key as STALE and damage as INVALID, changing nothing");
}

/* A reload in a heap capped below what it needs answers LIMIT at every cap, with the engine's
 * sessions, the one it ran and its blocks as they were; the first cap that holds it reloads it whole. */
static int offload_limit_rollback(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("checkout.ts"), ta_text(checkout_source)});
    heap_count count = {0};
    ta_tinyscript_engine *engine = program ? counted_engine(memory.other_frames, &count) : NULL;
    static uint8_t blob[1 << 16];
    size_t length = engine ? offloaded_checkout(program, engine, (ta_buffer){blob, sizeof blob, 0}) : 0;
    ta_tinyscript_session *running = NULL;
    ta_tinyscript_step step;
    if (!check(length && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 8u << 20, 0}}, &running) == TA_TINYSCRIPT_OK && call_export(running, (export_number){"add", 2}, &step) == TA_TINYSCRIPT_DONE,
            "offload a checkout and run another")) return 0;
    uint32_t realms = engine->realms;
    size_t blocks = count.blocks;
    int limited = 0, kept = 0;
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_session *session = NULL;
    size_t cap = 2048;
    for (; status == TA_TINYSCRIPT_LIMIT && cap < (1u << 20); cap += 256) {
        status = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {NULL, cap, 0}, .image = {blob, length}}, &session, NULL);
        if (status != TA_TINYSCRIPT_LIMIT) break;
        ++limited;
        kept += !session && engine->realms == realms && engine->current == running && count.blocks == blocks;
    }
    /* The least heap that holds it leaves a call no room: it runs in a heap of the usual size. */
    bool fits = status == TA_TINYSCRIPT_OK && session;
    if (session) ta_tinyscript_session_close(session);
    session = NULL;
    uint8_t got[512];
    bool whole = fits && ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 8u << 20, 0}, .image = {blob, length}}, &session, NULL) == TA_TINYSCRIPT_OK &&
        described(session, got, sizeof got) && call_export(running, (export_number){"add", 3}, &step) == TA_TINYSCRIPT_DONE;
    fprintf(stderr, "embedding: the checkout reloads in a heap of %zu bytes after %d refusals\n", cap, limited);
    if (session) ta_tinyscript_session_close(session);
    ta_tinyscript_session_close(running);
    ta_tinyscript_engine_close(engine);
    return check(limited > 2 && kept == limited && whole && count.blocks == 0,
                 "a reload short of room is LIMIT and leaves the engine as it was");
}

/* Two engines with compile caches that a session moves between, offloaded and reloaded at every
 * stop of its run, and what that took: the moves, the ones made with a native paused inside a run
 * (a RegExp's match), the largest offload, and what the session told its host. */
typedef struct {
    const ta_tinyscript_program *program;
    ta_tinyscript_engine *engines[2];
    heap_count counts[2];
    uint64_t fuel;
    bool moving, failed;
    unsigned at, moves, paused_moves;
    size_t largest;
    uint8_t message[512]; /* The last stop's message, kept across a move. */
    uint8_t transcript[8192];
    size_t transcript_length;
} mover;

/* An engine with a counted allocator, host buffers and a compile cache of cache bytes. */
typedef struct { void *workspace; heap_count *count; size_t cache; } cache_engine_request;

static ta_tinyscript_engine *cache_engine(cache_engine_request request)
{
    ta_tinyscript_engine *engine = NULL;
    return ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {request.workspace, RUN_BYTES, 0},
        .allocator = {request.count, counted_allocate, counted_release}, .host_packet = {NULL, 65536, 0},
        .host_scratch = {NULL, 65536, 0}, .compile_cache_bytes = request.cache}, &engine) == TA_TINYSCRIPT_OK ? engine : NULL;
}

static bool movers_open(mover *mover, regions memory)
{
    for (unsigned i = 0; i < 2; ++i)
        if (!(mover->engines[i] = cache_engine((cache_engine_request){i ? memory.other_frames : memory.frames, &mover->counts[i],
                16u << 20}))) return false;
    return true;
}

static void movers_close(mover *mover)
{
    for (unsigned i = 0; i < 2; ++i)
        if (mover->engines[i]) ta_tinyscript_engine_close(mover->engines[i]);
}

/* Whether the transcript holds text. */
static bool transcript_has(const mover *mover, const char *text)
{
    size_t length = strlen(text);
    for (size_t at = 0; at + length <= mover->transcript_length; ++at)
        if (!memcmp(mover->transcript + at, text, length)) return true;
    return false;
}

static void note(mover *mover, ta_bytes bytes)
{
    if (bytes.length > sizeof mover->transcript - mover->transcript_length) {
        mover->failed = true;
        return;
    }
    memcpy(mover->transcript + mover->transcript_length, bytes.data, bytes.length);
    mover->transcript_length += bytes.length;
}

/* The session offloaded, closed and reloaded on the other engine. */
static ta_tinyscript_session *moved(mover *mover, ta_tinyscript_session *session)
{
    static uint8_t blob[1 << 20];
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    bool paused = session->executor->current == session && session->executor->hot.pending != 0;
    ta_tinyscript_status status = ta_tinyscript_session_offload(session, NULL, &output);
    if (status != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "embedding: offload refused (%d) after %u moves\n", (int)status, mover->moves);
        mover->failed = true;
        return session;
    }
    ta_tinyscript_session_close(session);
    mover->at ^= 1;
    ta_tinyscript_session *back = NULL;
    ta_tinyscript_diagnostic diagnostic;
    status = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = mover->program,
        .engine = mover->engines[mover->at], .workspace = {NULL, 8u << 20, 0}, .image = {blob, output.length}}, &back, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "embedding: reload refused after %u moves: %s\n", mover->moves, diagnostic.message);
        mover->failed = true;
        return NULL;
    }
    /* The offload was borrowed for the call: the session owns everything it needs of it. */
    memset(blob, 0xa5, output.length);
    ++mover->moves;
    mover->paused_moves += paused;
    if (output.length > mover->largest) mover->largest = output.length;
    return back;
}

/* The session's run in slices of the mover's fuel until it stops for its host or ends, moved after
 * each slice when the mover moves; the stop's message kept in the mover. */
static ta_tinyscript_status drive(mover *mover, ta_tinyscript_session **session, ta_tinyscript_step *step)
{
    ta_tinyscript_status status;
    do {
        status = ta_tinyscript_run(*session, mover->fuel, step);
        if (step->message.length > sizeof mover->message) return TA_TINYSCRIPT_LIMIT;
        if (step->message.length) memcpy(mover->message, step->message.data, step->message.length);
        step->message.data = mover->message;
        bool kept = status == TA_TINYSCRIPT_YIELD || status == TA_TINYSCRIPT_EFFECT || status == TA_TINYSCRIPT_NOTIFY ||
            status == TA_TINYSCRIPT_WAITING || status == TA_TINYSCRIPT_SUSPENDED || status == TA_TINYSCRIPT_DONE ||
            status == TA_TINYSCRIPT_THROWN;
        if (!kept) fprintf(stderr, "embedding: the run stopped with %d\n", (int)status);
        if (mover->moving && kept && !mover->failed) *session = moved(mover, *session);
    } while (status == TA_TINYSCRIPT_YIELD && *session && !mover->failed);
    return status;
}

/* A reply to request id with a Number. */
static ta_tinyscript_status reply_number(ta_tinyscript_session *session, uint64_t id, double number)
{
    uint8_t room[32];
    ta_tinyscript_buffer output = {room, sizeof room, 0};
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){.kind = TA_TINYSCRIPT_FRAME_REPLY, .id = id});
    ta_tinyscript_cbor_write_number(&writer, number);
    return ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_OK ? ta_tinyscript_reply(session, (ta_bytes){room, output.length}) :
        TA_TINYSCRIPT_INVALID;
}

/* The session's conversation with its host from a call to its end, in the mover's transcript: each
 * request answered with its SKU's length times three, each async one with 14 once the session waits,
 * each yielded value given back, and the end's result. The status it ended with. */
static ta_tinyscript_status converse(mover *mover, ta_tinyscript_session **session)
{
    ta_tinyscript_step step;
    uint64_t waiting = 0;
    for (unsigned stops = 0; stops < 1000 && *session && !mover->failed; ++stops) {
        ta_tinyscript_status status = drive(mover, session, &step);
        if (!*session || mover->failed) break;
        ta_tinyscript_cbor_frame frame;
        if (status == TA_TINYSCRIPT_EFFECT) {
            ta_tinyscript_cbor_item items[4];
            ta_tinyscript_cbor_document arguments = {.items = items, .capacity = 4};
            if (ta_tinyscript_cbor_read_frame(step.message, &frame) != TA_TINYSCRIPT_OK) break;
            arguments.message = frame.arguments;
            if (ta_tinyscript_cbor_decode(&arguments) != TA_TINYSCRIPT_OK || arguments.count < 2) break;
            note(mover, step.message);
            if (reply_number(*session, frame.id, 3.0 * (double)items[1].bytes.length) != TA_TINYSCRIPT_OK) break;
        } else if (status == TA_TINYSCRIPT_NOTIFY) {
            note(mover, step.message);
            if (step.request) waiting = step.request;
        } else if (status == TA_TINYSCRIPT_WAITING) {
            note(mover, ta_text("waiting;"));
            if (!waiting || reply_number(*session, waiting, 14) != TA_TINYSCRIPT_OK) break;
            waiting = 0;
        } else if (status == TA_TINYSCRIPT_SUSPENDED) {
            char yielded[32];
            note(mover, (ta_bytes){(const uint8_t *)yielded, (size_t)snprintf(yielded, sizeof yielded, "yield %g;", step.number)});
            ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = step.number / 2};
            if (ta_tinyscript_resume(*session, &(ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .request = step.request,
                    .value = &value}) != TA_TINYSCRIPT_OK) break;
        } else if (status == TA_TINYSCRIPT_DONE || status == TA_TINYSCRIPT_THROWN) {
            uint8_t room[512];
            ta_tinyscript_buffer result = {room, sizeof room, 0};
            if (ta_tinyscript_read_result_cbor(*session, &result) != TA_TINYSCRIPT_OK) break;
            note(mover, (ta_bytes){room, result.length});
            return status;
        } else break;
    }
    mover->failed = true;
    return TA_TINYSCRIPT_INVALID;
}

/* A call of an export with one Number argument, or none (NaN), conversed to its end. */
static ta_tinyscript_status converse_call(mover *mover, ta_tinyscript_session **session, export_number export)
{
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = export.argument};
    bool argument = export.argument == export.argument;
    if (ta_tinyscript_call(*session, &(ta_tinyscript_call_request){.name = ta_text(export.name), .values = argument ? &value : NULL,
            .argument_count = argument}) != TA_TINYSCRIPT_OK) {
        mover->failed = true;
        return TA_TINYSCRIPT_INVALID;
    }
    return converse(mover, session);
}

static ta_tinyscript_session *mover_session(mover *mover)
{
    ta_tinyscript_session *session = NULL;
    return ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = mover->program, .engine = mover->engines[mover->at],
        .workspace = {NULL, 8u << 20, 0}, .slot_count = 1}, &session) == TA_TINYSCRIPT_OK ? session : NULL;
}

/* A checkout that asks its host for prices and yields its running total to it: an exported
 * generator over a generator delegating (yield*) to one compiled at run time, a price asked through a
 * callback that code compiled at run time calls (its frame below the request's), a note made by a
 * function compiled at run time, a tally in a closure an indirect eval made, lines in a Map, and a RegExp over
 * the SKUs that fails only at their end, so its match backtracks long. */
static const char moving_source[] =
    "import { request } from \"tinyscript:host\";\n"
    "class Line { constructor(sku, price) { this.sku = sku; this.price = price; } }\n"
    "const lines = new Map();\n"
    "let describe, ask, tally, tail;\n"
    "function compiled() {\n"
    "  if (describe) return;\n"
    "  describe = new Function(\"sku\", \"price\", \"return sku + '=' + price + ';';\");\n"
    "  ask = new Function(\"price\", \"sku\", \"return price(sku) + 0;\");\n"
    "  tally = (0, eval)(\"(() => { let seen = 0; return (n) => (seen += n); })()\");\n"
    "  tail = (0, eval)(\"(function* () { yield 'sku-tail'; yield 'sku-last'; })\");\n"
    "}\n"
    "export function warm() { return (0, eval)(\"'warm-' + 'up'\").length; }\n"
    "function* skus(n) { for (let i = 1; i <= n; ++i) yield 'sku-' + i; yield* tail(); }\n"
    "export function* checkout(n) {\n"
    "  compiled();\n"
    "  let total = 0, notes = '';\n"
    "  for (const sku of skus(n)) {\n"
    "    const price = ask((s) => request(\"catalog.price\", [s]), sku);\n"
    "    notes += describe(sku, price);\n"
    "    lines.set(sku, new Line(sku, price));\n"
    "    total = tally(price);\n"
    "    const given = yield total;\n"
    "    console.log(sku + ':' + given);\n"
    "  }\n"
    "  const keys = [...lines.keys()].join(',') + ',sku-x';\n"
    "  const matched = /^(sku-[0-9a-z]+,)+$/.test(keys);\n"
    "  return notes + '|' + total + '|' + matched + '|' + lines.get('sku-tail').price;\n"
    "}\n";

/* A checkout's conversation with its host, its session offloaded, closed and reloaded on another
 * engine at every stop of its run (each slice of fuel, each request, log and yield, its end), tells
 * its host what the same conversation without a move does: so does every live frame (bridges and
 * frames of code compiled at run time among them), the value stack, a generator parked in a
 * yield*, a RegExp's match paused in its middle, and code compiled at run time reloaded where its
 * engine's cache puts it. */
static int offload_moving_checkout(regions memory)
{
    static mover still, moving;
    memset(&still, 0, sizeof still);
    memset(&moving, 0, sizeof moving);
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("moving.js"), ta_text(moving_source)});
    still.program = moving.program = program;
    still.fuel = moving.fuel = 97;
    moving.moving = true;
    if (!check(program && movers_open(&moving, memory), "open the moving checkout's engines")) {
        movers_close(&moving);
        return 0;
    }
    /* The second engine compiles code of its own first, so code it reloads lands at other references. */
    moving.at = 1;
    ta_tinyscript_session *other = mover_session(&moving);
    ta_tinyscript_step step;
    bool opened = other && call_export(other, (export_number){"warm", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE && step.number == 7;
    moving.at = 0;
    still.engines[0] = moving.engines[0];
    ta_tinyscript_session *reference = mover_session(&still), *session = mover_session(&moving);
    ta_tinyscript_status want = reference ? converse_call(&still, &reference, (export_number){"checkout", 6}) : TA_TINYSCRIPT_INVALID;
    ta_tinyscript_status got = session ? converse_call(&moving, &session, (export_number){"checkout", 6}) : TA_TINYSCRIPT_INVALID;
    fprintf(stderr, "embedding: the checkout moved %u times (%u inside a native's run), its largest offload %zu bytes\n",
            moving.moves, moving.paused_moves, moving.largest);
    if (other) ta_tinyscript_session_close(other);
    if (reference) ta_tinyscript_session_close(reference);
    if (session) ta_tinyscript_session_close(session);
    movers_close(&moving);
    return check(opened && want == TA_TINYSCRIPT_DONE && got == want && !moving.failed && !still.failed && moving.moves > 20 &&
                 moving.paused_moves > 0 && moving.transcript_length == still.transcript_length &&
                 !memcmp(moving.transcript, still.transcript, still.transcript_length) &&
                 moving.counts[0].blocks == 0 && moving.counts[1].blocks == 0,
                 "a checkout moved at every stop of its run converses as one that never moved");
}

/* A checkout parked on its first request, with code compiled at run time, reloaded on an engine whose
 * cache holds other code, in heaps capped below what it needs: LIMIT at every cap, with the engine's
 * blocks, its sessions and its current one as they were, though each attempt compiled the code again;
 * the first cap holds it, and in a heap of the usual size it takes the reply and converses to its end. */
static int offload_linked_rollback(regions memory)
{
    static mover parked;
    memset(&parked, 0, sizeof parked);
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("moving.js"), ta_text(moving_source)});
    parked.program = program;
    parked.fuel = 100000000;
    if (!check(program && movers_open(&parked, memory), "open the parked checkout's engines")) {
        movers_close(&parked);
        return 0;
    }
    ta_tinyscript_session *session = mover_session(&parked);
    ta_tinyscript_step step;
    ta_tinyscript_value six = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 6};
    bool asked = session && ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("checkout"), .values = &six,
        .argument_count = 1}) == TA_TINYSCRIPT_OK && drive(&parked, &session, &step) == TA_TINYSCRIPT_EFFECT;
    uint64_t request = step.request;
    static uint8_t blob[1 << 20];
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    asked = asked && ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    if (session) ta_tinyscript_session_close(session);
    parked.at = 1;
    ta_tinyscript_session *running = mover_session(&parked);
    asked = asked && running && call_export(running, (export_number){"warm", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE;
    ta_tinyscript_engine *engine = parked.engines[1];
    /* A session that ran packs its heap when it parks, which gives blocks back: the engine is counted
     * with the one that ran parked. */
    ta_tinyscript_session *settling = mover_session(&parked);
    if (settling) ta_tinyscript_session_close(settling);
    asked = asked && settling;
    const ta_tinyscript_invocation *current = engine->current;
    uint32_t realms = engine->realms;
    size_t blocks = parked.counts[1].blocks;
    int limited = 0, kept = 0;
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    session = NULL;
    size_t cap = 4096;
    for (; asked && cap < (1u << 20); cap += 1024) {
        status = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {NULL, cap, 0}, .image = {blob, output.length}}, &session, NULL);
        if (status != TA_TINYSCRIPT_LIMIT) break;
        ++limited;
        kept += !session && engine->realms == realms && engine->current == current && parked.counts[1].blocks == blocks;
    }
    fprintf(stderr, "embedding: the parked checkout offloads in %zu bytes, reloads in a heap of %zu after %d refusals\n",
            output.length, cap, limited);
    /* The least heap that holds it leaves its run no room: it goes on in a heap of the usual size. */
    bool fits = status == TA_TINYSCRIPT_OK && session;
    if (session) ta_tinyscript_session_close(session);
    session = NULL;
    bool finished = fits && ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {NULL, 8u << 20, 0}, .image = {blob, output.length}}, &session, NULL) == TA_TINYSCRIPT_OK &&
        reply_number(session, request, 15) == TA_TINYSCRIPT_OK && converse(&parked, &session) == TA_TINYSCRIPT_DONE && !parked.failed;
    finished = finished && call_export(running, (export_number){"warm", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE && step.number == 7;
    if (session) ta_tinyscript_session_close(session);
    if (running) ta_tinyscript_session_close(running);
    movers_close(&parked);
    return check(asked && limited > 2 && kept == limited && finished && parked.counts[0].blocks == 0 && parked.counts[1].blocks == 0,
                 "a reload of compiled code short of room is LIMIT and leaves the engine and its cache as they were");
}

/* A counter, a price asked of the host and an exported generator delegating to another. */
static const char sizes_source[] =
    "import { request } from \"tinyscript:host\";\n"
    "let count = 0;\n"
    "export function increment() { return ++count; }\n"
    "export function price(quantity) { const line = { sku: 'sku-7', quantity }; return request(\"catalog.price\", [line.sku]) * line.quantity; }\n"
    "function* inner() { yield 1; yield 2; }\n"
    "export function* lines() { yield* inner(); yield 3; }\n";

/* The session offloaded, closed and reloaded on the same engine; its offload's length in *length. */
static ta_tinyscript_session *reopened(ta_tinyscript_session *session, const ta_tinyscript_program *program, size_t *length)
{
    static uint8_t blob[1 << 16];
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    ta_tinyscript_engine *engine = session->executor;
    bool offloaded = ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(session);
    ta_tinyscript_status status;
    *length = output.length;
    return offloaded ? reloaded(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 1u << 20, 0}, .image = {blob, output.length}}, &status) : NULL;
}

/* What an offload takes: a counter between calls, a call parked on its request, and a generator
 * parked inside a yield*; each reloaded goes on as it would have. */
static int offload_sizes(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("sizes.js"), ta_text(sizes_source)});
    heap_count count = {0};
    ta_tinyscript_engine *engine = program ? counted_engine(memory.other_frames, &count) : NULL;
    ta_tinyscript_session *session = NULL;
    if (!check(engine && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}}, &session) == TA_TINYSCRIPT_OK, "open the sizes session")) return 0;
    ta_tinyscript_step step;
    size_t counter = 0, parked = 0, delegating = 0;
    bool counted = call_export(session, (export_number){"increment", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        call_export(session, (export_number){"increment", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        (session = reopened(session, program, &counter)) != NULL &&
        call_export(session, (export_number){"increment", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE && step.number == 3;
    bool priced = counted && call_export(session, (export_number){"price", 4}, &step) == TA_TINYSCRIPT_EFFECT;
    uint64_t request = step.request;
    priced = priced && (session = reopened(session, program, &parked)) != NULL && reply_number(session, request, 25) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 1000000, &step) == TA_TINYSCRIPT_DONE && step.number == 100;
    bool delegated = priced && call_export(session, (export_number){"lines", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_SUSPENDED && step.number == 1;
    ta_tinyscript_value given = {.kind = TA_TINYSCRIPT_UNDEFINED_VALUE};
    delegated = delegated && (session = reopened(session, program, &delegating)) != NULL &&
        ta_tinyscript_resume(session, &(ta_tinyscript_resume_request){.kind = TA_TINYSCRIPT_NEXT, .request = step.request,
            .value = &given}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 1000000, &step) == TA_TINYSCRIPT_SUSPENDED && step.number == 2;
    fprintf(stderr, "embedding: offloads: a counter %zu bytes, a call parked on a request %zu, a generator parked in a yield* %zu\n",
            counter, parked, delegating);
    if (session) ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(counted && priced && delegated && count.blocks == 0, "a counter, a parked request and a parked yield* reload and go on");
}

/* Whether bytes hold text. */
static bool bytes_have(ta_bytes bytes, const char *text)
{
    size_t length = strlen(text);
    for (size_t at = 0; at + length <= bytes.length; ++at)
        if (!memcmp(bytes.data + at, text, length)) return true;
    return false;
}

/* The session's result as CBOR into room: its length, 0 for none. */
static size_t result_cbor(ta_tinyscript_session *session, uint8_t *room, size_t capacity)
{
    ta_tinyscript_buffer output = {room, capacity, 0};
    return session && ta_tinyscript_read_result_cbor(session, &output) == TA_TINYSCRIPT_OK ? output.length : 0;
}

/* Two functions compiled at run time, each with literals of its own: alpha, then beta, whose
 * literals follow alpha's. beta keeps a literal in a global and returns one; asked for a price, it
 * pauses with string, BigInt and Number literals (0x60000000 among them) in its frame. */
static const char relocating_source[] =
    "import { request } from \"tinyscript:host\";\n"
    "let alpha = null, beta = null, kept = null;\n"
    "const BETA = \"if (!ask) return 'beta-literal-kept'; const tag = 'order-tag-line'; const big = 12345678901234567890n;"
    " const n = 0x60000000; const got = ask(); return tag + ':' + got + ':' + big + ':' + n + ':' + (n === 1610612736);\";\n"
    "export function warm() { beta = new Function(\"ask\", BETA); return 1; }\n"
    "export function build() { alpha = new Function(\"return 'alpha-literal-value';\"); beta = new Function(\"ask\", BETA);"
    " kept = beta(null); return 2; }\n"
    "export function label() { return beta(null); }\n"
    "export function both() { return kept + '|' + alpha(); }\n"
    "export function parked() { return beta(() => request(\"catalog.price\", [\"sku-1\"])); }\n";

/* The session offloaded on its engine and reloaded on the mover's other engine, closed. */
static ta_tinyscript_session *carried(mover *mover, ta_tinyscript_session *session)
{
    mover->at = 0;
    return moved(mover, session);
}

/* Code compiled at run time whose literals move by different amounts on reload: the other engine
 * compiled beta first, so beta's literals start lower there and alpha's, whose range beta's took,
 * are compiled again past them. A linked string in a global, a slot and the result, and a run parked
 * inside beta with its literals, read as they did. */
static int offload_relocated_literals(regions memory)
{
    static mover pair;
    memset(&pair, 0, sizeof pair);
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("relocating.js"), ta_text(relocating_source)});
    pair.program = program;
    pair.fuel = 100000000;
    if (!check(program && movers_open(&pair, memory), "open the relocating engines")) {
        movers_close(&pair);
        return 0;
    }
    ta_tinyscript_step step;
    pair.at = 1;
    ta_tinyscript_session *warmed = mover_session(&pair);
    pair.at = 0;
    ta_tinyscript_session *session = mover_session(&pair);
    bool ready = warmed && call_export(warmed, (export_number){"warm", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        session && call_export(session, (export_number){"build", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        call_export(session, (export_number){"label", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_save_result(session, 0) == TA_TINYSCRIPT_OK;
    static uint8_t want[512], got[512], slot_want[512], slot_got[512];
    size_t want_length = result_cbor(session, want, sizeof want);
    ta_tinyscript_buffer slot = {slot_want, sizeof slot_want, 0};
    ready = ready && want_length && ta_tinyscript_read_cbor_slot(session, 0, &slot) == TA_TINYSCRIPT_OK;
    size_t slot_length = slot.length;
    ta_tinyscript_session *back = ready ? carried(&pair, session) : NULL;
    session = NULL;
    slot = (ta_tinyscript_buffer){slot_got, sizeof slot_got, 0};
    size_t got_length = result_cbor(back, got, sizeof got);
    bool kept = back && got_length == want_length && !memcmp(want, got, want_length) &&
        bytes_have((ta_bytes){got, got_length}, "beta-literal-kept") &&
        ta_tinyscript_read_cbor_slot(back, 0, &slot) == TA_TINYSCRIPT_OK && slot.length == slot_length &&
        !memcmp(slot_want, slot_got, slot_length) &&
        call_export(back, (export_number){"both", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        bytes_have((ta_bytes){got, result_cbor(back, got, sizeof got)}, "beta-literal-kept|alpha-literal-value");
    /* Parked inside beta, on the engine that compiled it first, and carried to the other. */
    if (back) ta_tinyscript_session_close(back);
    pair.at = 0;
    session = mover_session(&pair);
    bool asked = session && call_export(session, (export_number){"build", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        call_export(session, (export_number){"parked", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_EFFECT;
    uint64_t request = step.request;
    back = asked ? carried(&pair, session) : NULL;
    bool resumed = back && reply_number(back, request, 14) == TA_TINYSCRIPT_OK && ta_tinyscript_run(back, 100000000, &step) == TA_TINYSCRIPT_DONE &&
        bytes_have((ta_bytes){got, result_cbor(back, got, sizeof got)}, "order-tag-line:14:12345678901234567890:1610612736:true");
    if (back) ta_tinyscript_session_close(back);
    if (warmed) ta_tinyscript_session_close(warmed);
    movers_close(&pair);
    return check(ready && kept && asked && resumed && !pair.failed && pair.counts[0].blocks == 0 && pair.counts[1].blocks == 0,
                 "literals of code compiled at run time read the same after their bundles moved by different amounts");
}

/* A session with another realm, made by createRealm, and a ShadowRealm whose evaluate gave a closure
 * over a RegExp of its own. */
static const char realms_source[] =
    "import { createRealm } from \"tinyscript:compiler\";\n"
    "const g = createRealm().global;\n"
    "let matcher = null;\n"
    "export function probe() {\n"
    "  return [Object.getPrototypeOf(g.Array) === g.Function.prototype, Object.getPrototypeOf(g.Object.keys) === g.Function.prototype,\n"
    "    Object.getPrototypeOf(Reflect.construct(Object, [], g.Array)) === g.Array.prototype, g.Array === Array,\n"
    "    Object.getPrototypeOf(new g.Map()) === g.Map.prototype, new g.Map() instanceof Map].join();\n"
    "}\n"
    "export function arm() {\n"
    "  matcher = new ShadowRealm().evaluate(\"const pattern = new RegExp('sku-[0-9]+', 'g'); (text) => pattern.test(text) + ':' + pattern.lastIndex\");\n"
    "  return matcher('sku-12 sku-3');\n"
    "}\n"
    "export function match() { return matcher('sku-12 sku-3') + '|' + matcher('sku-12 sku-3'); }\n";

/* An export's result as CBOR, into room: its length, 0 when it did not finish. */
static size_t called_cbor(ta_tinyscript_session *session, const char *name, uint8_t *room)
{
    ta_tinyscript_step step;
    return session && call_export(session, (export_number){name, 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE ? result_cbor(session, room, 256) : 0;
}

/* Guest realms through reloads: a session with another realm and no code compiled at run time,
 * reloaded on an engine that never compiled, finds that realm's built-ins and prototypes; then with
 * a ShadowRealm's closure over a RegExp of its realm, reloaded again, matches on. */
static int offload_guest_realms(regions memory)
{
    static mover still, moving;
    memset(&still, 0, sizeof still);
    memset(&moving, 0, sizeof moving);
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("realms.js"), ta_text(realms_source)});
    still.program = moving.program = program;
    still.fuel = moving.fuel = 100000000;
    if (!check(program && movers_open(&moving, memory), "open the realm engines")) {
        movers_close(&moving);
        return 0;
    }
    still.engines[0] = moving.engines[0];
    ta_tinyscript_session *reference = mover_session(&still), *session = mover_session(&moving);
    static uint8_t want[3][256], got[3][256];
    size_t want_probe = called_cbor(reference, "probe", want[0]);
    bool unlinked = session && ta_tinyscript_run(session, 0, &(ta_tinyscript_step){0}) != TA_TINYSCRIPT_TRAP;
    /* Moved before any code was compiled: no bundle, and the other engine has no compile cache yet. */
    session = session ? moved(&moving, session) : NULL;
    size_t got_probe = called_cbor(session, "probe", got[0]);
    size_t want_arm = called_cbor(reference, "arm", want[1]), got_arm = called_cbor(session, "arm", got[1]);
    session = session ? moved(&moving, session) : NULL;
    size_t want_match = called_cbor(reference, "match", want[2]), got_match = called_cbor(session, "match", got[2]);
    bool probed = want_probe && got_probe == want_probe && !memcmp(want[0], got[0], want_probe) &&
        bytes_have((ta_bytes){want[0], want_probe}, "true,true,true,false,true,false");
    bool armed = want_arm && got_arm == want_arm && !memcmp(want[1], got[1], want_arm);
    bool matched = want_match && got_match == want_match && !memcmp(want[2], got[2], want_match) &&
        bytes_have((ta_bytes){want[2], want_match}, "true:12|false:0");
    if (reference) ta_tinyscript_session_close(reference);
    if (session) ta_tinyscript_session_close(session);
    movers_close(&moving);
    return check(unlinked && probed && armed && matched && moving.moves == 2 && !moving.failed &&
                 moving.counts[0].blocks == 0 && moving.counts[1].blocks == 0,
                 "a session with guest realms reloads with their built-ins, prototypes and RegExps");
}

/* A host's shared memory: blocks of 32 bytes, each with the engine's references. */
typedef struct {
    ta_tinyscript_shared_block blocks[4];
    uint64_t words[4][4];
    uint32_t references[4];
    uint32_t count;
} shared_lender;

static ta_tinyscript_shared_block *lend_create(void *context, const ta_tinyscript_shared_request *request)
{
    shared_lender *lender = context;
    if (lender->count == 4 || request->max_length > sizeof lender->words[0]) return NULL;
    uint32_t at = lender->count++;
    lender->blocks[at] = (ta_tinyscript_shared_block){(uint8_t *)lender->words[at], request->max_length, request->length, at + 1u, request->growable};
    lender->references[at] = 1;
    return &lender->blocks[at];
}

static ta_tinyscript_shared_block *lend_open(void *context, uint64_t id)
{
    shared_lender *lender = context;
    if (id == 0 || id > lender->count || !lender->references[id - 1]) return NULL;
    ++lender->references[id - 1];
    return &lender->blocks[id - 1];
}

static void lend_release(void *context, ta_tinyscript_shared_block *block)
{
    --((shared_lender *)context)->references[block->id - 1];
}

/* A session holding a live SharedArrayBuffer does not offload (UNSUPPORTED); once it drops it, an
 * offload collects it first and succeeds, and one told not to collect still finds it. */
static int offload_shared_memory(regions memory)
{
    static const char source[] =
        "let ledger = null;\n"
        "export function hold() { ledger = new SharedArrayBuffer(16); new Uint8Array(ledger)[0] = 7; return 1; }\n"
        "export function drop() { ledger = null; return 2; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("ledger.js"), ta_text(source)});
    static shared_lender lender;
    memset(&lender, 0, sizeof lender);
    heap_count count = {0};
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_session *session = NULL;
    if (!check(program && ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&count, counted_allocate, counted_release}, .host_scratch = {NULL, 65536, 0},
            .shared = {&lender, lend_create, lend_open, lend_release}}, &engine) == TA_TINYSCRIPT_OK &&
            ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}}, &session) == TA_TINYSCRIPT_OK, "open the ledger session")) return 0;
    static uint8_t blob[1 << 16];
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    ta_tinyscript_step step;
    bool live = call_export(session, (export_number){"hold", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_UNSUPPORTED && output.length == 0;
    output = (ta_tinyscript_buffer){blob, sizeof blob, 0};
    bool dropped = call_export(session, (export_number){"drop", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_end_job(session) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_offload(session, &(ta_tinyscript_offload_request){.flags = TA_TINYSCRIPT_OFFLOAD_NO_COLLECT}, &output) ==
            TA_TINYSCRIPT_UNSUPPORTED;
    output = (ta_tinyscript_buffer){blob, sizeof blob, 0};
    dropped = dropped && ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK && lender.references[0] == 0;
    ta_tinyscript_session_close(session);
    ta_tinyscript_status status;
    session = dropped ? reloaded(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 1u << 20, 0}, .image = {blob, output.length}}, &status) : NULL;
    bool runs = session && call_export(session, (export_number){"hold", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE;
    if (session) ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(live && dropped && runs && count.blocks == 0,
                 "live shared memory refuses an offload, shared memory dropped does not once collected");
}

/* A session on an engine without an allocator, in a workspace of the caller's, with a large heap and
 * no RegExp made at run time: its reload needs no scratch for RegExps it has not. */
static int offload_fixed_workspace(regions memory)
{
    static const char source[] =
        "const notes = [];\n"
        "export function fill(n) { for (let i = 0; i < n; ++i) notes.push('line-' + i + '-' + 'x'.repeat(40)); return notes.length; }\n"
        "export function last() { return notes[notes.length - 1]; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("notes.js"), ta_text(source)});
    static uint8_t first[4u << 20], second[4u << 20], blob[2u << 20];
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_session *session = NULL;
    /* The smallest engine workspace that opens, so the engine's free tail is small. */
    size_t bytes = 4096;
    while (program && bytes < RUN_BYTES && ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, bytes, 0}},
            &engine) != TA_TINYSCRIPT_OK) bytes += 4096;
    ta_tinyscript_step step;
    if (!check(engine && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {first, sizeof first, 0}}, &session) == TA_TINYSCRIPT_OK &&
            call_export(session, (export_number){"fill", 4000}, &step) == TA_TINYSCRIPT_DONE, "fill a session in a fixed workspace")) return 0;
    uint8_t want[128], got[128];
    size_t want_length = called_cbor(session, "last", want);
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    /* Collecting needs more room than this engine has, so it offloads as it stands. */
    ta_tinyscript_status os = ta_tinyscript_session_offload(session, &(ta_tinyscript_offload_request){.flags = TA_TINYSCRIPT_OFFLOAD_NO_COLLECT}, &output);
    bool offloaded = want_length && os == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(session);
    ta_tinyscript_status status = TA_TINYSCRIPT_INVALID;
    session = offloaded ? reloaded(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {second, sizeof second, 0}, .image = {blob, output.length}}, &status) : NULL;
    size_t got_length = called_cbor(session, "last", got);
    fprintf(stderr, "embedding: %zu notes offload in %zu bytes beside an engine of %zu\n", (size_t)4000, output.length, bytes);
    if (session) ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(offloaded && status == TA_TINYSCRIPT_OK && got_length == want_length && !memcmp(want, got, want_length),
                 "a session reloads on an engine without an allocator, needing no scratch for RegExps it has not");
}

/* Code compiled at run time, each source alone on an engine of its own, so both start at the first
 * literal reference. */
static const char cached_source[] =
    "let first = null, second = null;\n"
    "export function makeFirst() { first = new Function(\"return 'first-literal-text';\"); return first().length; }\n"
    "export function makeSecond() { second = new Function(\"return 'second-literal-text-longer';\"); return second().length; }\n"
    "export function say() { return (first ? first() : '') + '|' + (second ? second() : ''); }\n";

/* An offload of a session that compiled export on an engine of its own, into blob: its length. */
static size_t compiled_offload(const ta_tinyscript_program *program, const char *export, ta_buffer blob)
{
    heap_count count = {0};
    static uint8_t workspace[RUN_BYTES];
    ta_tinyscript_engine *engine = cache_engine((cache_engine_request){workspace, &count, 16u << 20});
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_step step;
    bool made = engine && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
        .workspace = {NULL, 8u << 20, 0}}, &session) == TA_TINYSCRIPT_OK &&
        call_export(session, (export_number){export, 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE &&
        ta_tinyscript_session_offload(session, NULL, &blob) == TA_TINYSCRIPT_OK;
    if (session) ta_tinyscript_session_close(session);
    if (engine) ta_tinyscript_engine_close(engine);
    return made ? blob.length : 0;
}

/* A reload, on the engine, of the image: the session's say(), into said; its length, 0 when refused. */
typedef struct { ta_tinyscript_engine *engine; const ta_tinyscript_program *program; ta_bytes image; } cached_reload;

static size_t reload_say(cached_reload reload, uint8_t said[64])
{
    ta_tinyscript_session *session = NULL;
    size_t length = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = reload.program, .engine = reload.engine,
        .workspace = {NULL, 8u << 20, 0}, .image = reload.image}, &session, NULL) == TA_TINYSCRIPT_OK ? called_cbor(session, "say", said) : 0;
    if (session) ta_tinyscript_session_close(session);
    return length;
}

/* A reload refused at each of its allocations in turn, on an engine whose cache holds an entry no
 * session uses: the second source's bundle finds its range taken, so the reload compiles it again,
 * making the compiler, and in a cache of a byte trims what it can. Each LIMIT leaves the engine's
 * blocks, its current session and the cache's entry as they were; the first that is not refused
 * reloads, and the first source then reloads without compiling. */
static int offload_cache_rollback(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("cached.js"), ta_text(cached_source)});
    static uint8_t first_blob[1 << 16], second_blob[1 << 16];
    size_t first = program ? compiled_offload(program, "makeFirst", (ta_buffer){first_blob, sizeof first_blob, 0}) : 0;
    size_t second = program ? compiled_offload(program, "makeSecond", (ta_buffer){second_blob, sizeof second_blob, 0}) : 0;
    if (!check(first && second, "offload two sessions that compiled code")) return 0;
    static const size_t caches[] = {1, 4u << 20};
    int passed = 0;
    for (unsigned c = 0; c < 2; ++c) {
        static ration budget;
        budget = (ration){.left = SIZE_MAX};
        ta_tinyscript_engine *engine = NULL;
        bool opened = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {memory.other_frames, RUN_BYTES, 0},
            .allocator = {&budget, rationed_allocate, rationed_release}, .host_packet = {NULL, 65536, 0},
            .host_scratch = {NULL, 65536, 0}, .compile_cache_bytes = caches[c]}, &engine) == TA_TINYSCRIPT_OK;
        uint8_t said[64];
        /* The first source placed at its own base, without a compile; its session closed. */
        bool placed = opened && bytes_have((ta_bytes){said, reload_say((cached_reload){engine, program, {first_blob, first}}, said)},
                                           "first-literal-text|");
        size_t blocks = budget.count.blocks;
        int limited = 0, kept = 0, compiled = 0;
        ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
        ta_tinyscript_session *session = NULL;
        for (size_t left = 0; placed && status == TA_TINYSCRIPT_LIMIT && left < 4096; ++left) {
            size_t before = budget.count.taken;
            budget.left = left;
            status = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
                .workspace = {NULL, 8u << 20, 0}, .image = {second_blob, second}}, &session, NULL);
            budget.left = SIZE_MAX;
            if (status != TA_TINYSCRIPT_LIMIT) break;
            ++limited;
            kept += !session && budget.count.blocks == blocks && engine->current == NULL;
            compiled += budget.count.taken - before > (64u << 10);
        }
        size_t said_length = status == TA_TINYSCRIPT_OK && session ? called_cbor(session, "say", said) : 0;
        bool fits = bytes_have((ta_bytes){said, said_length}, "|second-literal-text-longer");
        if (session) ta_tinyscript_session_close(session);
        /* The first source reloads; with room in the cache its entry is still there, so it compiles nothing. */
        size_t before = budget.count.taken;
        bool still = bytes_have((ta_bytes){said, reload_say((cached_reload){engine, program, {first_blob, first}}, said)},
                                "first-literal-text|") && (caches[c] == 1 || budget.count.taken - before < (64u << 10));
        if (engine) ta_tinyscript_engine_close(engine);
        fprintf(stderr, "embedding: a cache of %zu bytes: %d refusals, %d of them after compiling\n", caches[c], limited, compiled);
        passed += placed && limited > 0 && kept == limited && compiled > 0 && fits && still && budget.count.blocks == 0;
    }
    return check(passed == 2, "a reload refused at each allocation keeps the compile cache's entries and gives back what it took");
}

/* A module start waiting on an async request, and promise jobs queued between calls. */
static const char waiting_source[] =
    "import { requestAsync } from \"tinyscript:host\";\n"
    "const base = await requestAsync(\"catalog.price\", [\"sku-1\"]);\n"
    "const steps = [];\n"
    "let settled = 0;\n"
    "async function line(i) { await null; steps.push(i); settled += i; return i * base; }\n"
    "export function start(n) { for (let i = 1; i <= n; ++i) line(i).then((v) => steps.push(-v)); return base; }\n"
    "export function report() { return steps.join(',') + '|' + settled; }\n";

/* The same, with its jobs run between calls as an embedder runs them: each run of them conversed. */
static ta_tinyscript_status converse_jobs(mover *mover, ta_tinyscript_session **session)
{
    ta_tinyscript_status status = converse_call(mover, session, (export_number){"start", 9});
    for (unsigned runs = 0; status == TA_TINYSCRIPT_DONE && runs < 200; ++runs) {
        ta_tinyscript_status jobs = ta_tinyscript_run_jobs(*session);
        if (jobs == TA_TINYSCRIPT_DONE) return converse_call(mover, session, (export_number){"report", 0.0 / 0.0});
        status = jobs == TA_TINYSCRIPT_OK ? converse(mover, session) : jobs;
    }
    return TA_TINYSCRIPT_INVALID;
}

/* A module start that waits on an async request (NOTIFY, then WAITING) and a call that leaves
 * promise jobs queued between runs, moved at every stop, settle as they do unmoved. */
static int offload_moving_waits(regions memory)
{
    static mover still, moving;
    memset(&still, 0, sizeof still);
    memset(&moving, 0, sizeof moving);
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("waiting.js"), ta_text(waiting_source)});
    still.program = moving.program = program;
    still.fuel = moving.fuel = 61;
    moving.moving = true;
    if (!check(program && movers_open(&moving, memory), "open the waiting engines")) {
        movers_close(&moving);
        return 0;
    }
    still.engines[0] = moving.engines[0];
    ta_tinyscript_session *reference = mover_session(&still), *session = mover_session(&moving);
    ta_tinyscript_status want = reference ? converse_jobs(&still, &reference) : TA_TINYSCRIPT_INVALID;
    ta_tinyscript_status got = session ? converse_jobs(&moving, &session) : TA_TINYSCRIPT_INVALID;
    bool waited = transcript_has(&moving, "waiting;");
    fprintf(stderr, "embedding: the waiting session moved %u times, its largest offload %zu bytes\n", moving.moves, moving.largest);
    if (reference) ta_tinyscript_session_close(reference);
    if (session) ta_tinyscript_session_close(session);
    movers_close(&moving);
    return check(want == TA_TINYSCRIPT_DONE && got == want && waited && !moving.failed && !still.failed && moving.moves > 10 &&
                 moving.transcript_length == still.transcript_length &&
                 !memcmp(moving.transcript, still.transcript, still.transcript_length) &&
                 moving.counts[0].blocks == 0 && moving.counts[1].blocks == 0,
                 "a waiting module start and queued promise jobs moved at every stop settle as unmoved");
}

/* main(args) reads its input and logs its arguments: a fresh session's, through a reload, are the
 * ones it opened with. */
static const char arguments_source[] =
    "export function main(args: string[]) {\n"
    "  console.log(args.join(\"|\"));\n"
    "  return /^order-[0-9]+$/.test(args[0]) ? 42 : 7;\n"
    "}\n";

/* A fresh session's first call: what it logged and returned, into the mover's transcript. */
static ta_tinyscript_status fresh_call(mover *mover, ta_tinyscript_session_request request)
{
    ta_tinyscript_session *session = NULL;
    request.program = mover->program;
    request.engine = mover->engines[mover->at];
    request.workspace = (ta_buffer){NULL, 1u << 20, 0};
    if (ta_tinyscript_session_open(&request, &session) != TA_TINYSCRIPT_OK) return TA_TINYSCRIPT_INVALID;
    if (mover->moving) session = moved(mover, session);
    ta_tinyscript_status status = session ? converse_call(mover, &session, (export_number){"main", 0.0 / 0.0}) : TA_TINYSCRIPT_INVALID;
    if (session) ta_tinyscript_session_close(session);
    return status;
}

/* A fresh session keeps its input and arguments through a reload: main reads them as the session
 * that never moved does, and another input reads otherwise. */
static int offload_fresh_arguments(regions memory)
{
    static mover still, moving, other;
    memset(&still, 0, sizeof still);
    memset(&moving, 0, sizeof moving);
    memset(&other, 0, sizeof other);
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("arguments.ts"), ta_text(arguments_source)});
    still.program = moving.program = other.program = program;
    still.fuel = moving.fuel = other.fuel = 1000000;
    moving.moving = true;
    if (!check(program && movers_open(&moving, memory), "open the arguments engines")) {
        movers_close(&moving);
        return 0;
    }
    still.engines[0] = other.engines[0] = moving.engines[0];
    static const ta_bytes arguments[] = {{(const uint8_t *)"--dry-run", 9}, {(const uint8_t *)"eu", 2}, {(const uint8_t *)"", 0}};
    ta_tinyscript_session_request request = {.input = ta_text("order-7"), .cli_arguments = arguments, .cli_argument_count = 3};
    ta_tinyscript_status want = fresh_call(&still, request), got = fresh_call(&moving, request);
    request.input = ta_text("refund-7");
    ta_tinyscript_status refund = fresh_call(&other, request);
    movers_close(&moving);
    bool logged = transcript_has(&still, "--dry-run|eu|");
    return check(want == TA_TINYSCRIPT_DONE && got == want && refund == want && logged && moving.moves == 3 &&
                 moving.transcript_length == still.transcript_length &&
                 !memcmp(moving.transcript, still.transcript, still.transcript_length) &&
                 (other.transcript_length != still.transcript_length || memcmp(other.transcript, still.transcript, still.transcript_length)) &&
                 moving.counts[0].blocks == 0 && moving.counts[1].blocks == 0,
                 "a fresh session's input and arguments reach its first call through a reload");
}

/* A thrown result reads the same through a reload; a session whose module start was cancelled
 * mid-run has trapped, and does not offload. */
static int offload_thrown_and_trapped(regions memory)
{
    static const char source[] =
        "let warmed = 0;\n"
        "for (let i = 0; i < 100000; ++i) warmed += i;\n"
        "export function decline(code) { throw \"declined:\" + code; }\n"
        "export function total() { return warmed; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("payment.ts"), ta_text(source)});
    heap_count count = {0};
    ta_tinyscript_engine *engine = program ? counted_engine(memory.other_frames, &count) : NULL;
    ta_tinyscript_session *session = NULL, *again = NULL, *cancelled = NULL;
    if (!check(engine && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}}, &session) == TA_TINYSCRIPT_OK, "open a payment session")) return 0;
    static uint8_t blob[1 << 16];
    ta_tinyscript_step step;
    uint8_t want[64], got[64];
    ta_tinyscript_buffer want_output = {want, sizeof want, 0}, got_output = {got, sizeof got, 0};
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    ta_tinyscript_status status;
    bool thrown = call_export(session, (export_number){"decline", 51}, &step) == TA_TINYSCRIPT_THROWN &&
        ta_tinyscript_read_result_cbor(session, &want_output) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    again = thrown ? reloaded(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 1u << 20, 0}, .image = {blob, output.length}}, &status) : NULL;
    thrown = again && ta_tinyscript_read_result_cbor(again, &got_output) == TA_TINYSCRIPT_OK &&
        got_output.length == want_output.length && !memcmp(want, got, got_output.length) &&
        call_export(again, (export_number){"total", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE && step.number == 4999950000.0;
    /* A trap ends a session for good: there is nothing to reload. */
    bool trapped = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}}, &cancelled) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_call(cancelled, &(ta_tinyscript_call_request){.name = ta_text("total")}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(cancelled, 50, &step) == TA_TINYSCRIPT_YIELD && ta_tinyscript_cancel(cancelled) == TA_TINYSCRIPT_OK;
    output = (ta_tinyscript_buffer){blob, sizeof blob, 0};
    trapped = trapped && ta_tinyscript_session_offload(cancelled, NULL, &output) == TA_TINYSCRIPT_INVALID && output.length == 0;
    if (cancelled) ta_tinyscript_session_close(cancelled);
    if (again) ta_tinyscript_session_close(again);
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    return check(thrown && trapped && count.blocks == 0, "a thrown result reads the same, a trapped session does not offload");
}

static const char compact_edges_source[] =
    "let bag = null;\n"
    "export function setup() {\n"
    "  let last = '';\n"
    "  for (let i = 0; i < 400; ++i) last = 'scratch-' + i + '-' + (i * 7);\n"
    "  const odd = new Uint8Array([1, 2, 3, 4, 5]);\n"
    "  const even_hi = new Uint8Array([1, 2, 3, 4]);\n"
    "  const even_lo = new Uint8Array([65, 0, 66, 0]);\n"
    "  const null_proto = Object.create(null);\n"
    "  null_proto.k = 42;\n"
    "  bag = {\n"
    "    last, odd, even_hi, even_lo, null_proto,\n"
    "    neg_zero: -0,\n"
    "    pos_zero: 0,\n"
    "    nan_val: NaN,\n"
    "    inf: Infinity,\n"
    "    neg_inf: -Infinity,\n"
    "    tiny_max: 127,\n"
    "    above_tiny: 128,\n"
    "    neg_one: -1,\n"
    "    i32_min: -2147483648,\n"
    "    i32_max: 2147483647,\n"
    "    big_num: 2147483648,\n"
    "    frac: 3.14159,\n"
    "    u: undefined,\n"
    "    n: null,\n"
    "    t: true,\n"
    "    f: false,\n"
    "    empty: '',\n"
    "    latin1: 'order-1000-\\u00ff',\n"
    "    bmp: '\\u0100\\u2603',\n"
    "    astral: '\\uD83D\\uDE00',\n"
    "  };\n"
    "  return 1;\n"
    "}\n"
    "export function verify() {\n"
    "  if (!Object.is(bag.neg_zero, -0)) return 101;\n"
    "  if (!Object.is(bag.pos_zero, 0)) return 102;\n"
    "  if (!Number.isNaN(bag.nan_val)) return 103;\n"
    "  if (bag.inf !== Infinity || bag.neg_inf !== -Infinity) return 104;\n"
    "  if (bag.tiny_max !== 127 || bag.above_tiny !== 128 || bag.neg_one !== -1) return 105;\n"
    "  if (bag.i32_min !== -2147483648 || bag.i32_max !== 2147483647 || bag.big_num !== 2147483648) return 106;\n"
    "  if (bag.frac !== 3.14159 || bag.u !== undefined || bag.n !== null || bag.t !== true || bag.f !== false) return 107;\n"
    "  if (bag.empty !== '' || bag.latin1 !== 'order-1000-\\u00ff') return 108;\n"
    "  if (bag.bmp !== '\\u0100\\u2603' || bag.astral !== '\\uD83D\\uDE00') return 109;\n"
    "  if (bag.odd.length !== 5 || bag.odd[0] !== 1 || bag.odd[4] !== 5) return 110;\n"
    "  if (bag.even_hi.length !== 4 || bag.even_hi[1] !== 2 || bag.even_hi[3] !== 4) return 111;\n"
    "  if (bag.even_lo.length !== 4 || bag.even_lo[0] !== 65 || bag.even_lo[2] !== 66) return 112;\n"
    "  if (Object.getPrototypeOf(bag.null_proto) !== null || bag.null_proto.k !== 42) return 113;\n"
    "  if (bag.last !== 'scratch-399-2793') return 114;\n"
    "  let fresh = [];\n"
    "  for (let i = 0; i < 50; ++i) fresh.push('reuse-' + i);\n"
    "  return fresh[49] === 'reuse-49' ? 1 : 115;\n"
    "}\n";

/* TSOF v4 compact encoding edges: sparse heaps (free slots omitted and rebuilt), odd/even Uint8Array
 * stores, Latin-1 vs non-Latin-1 strings, -0.0 and int32/double boundaries, and re-signed truncated
 * or malformed bodies refused as INVALID without leaks or UB. */
static int offload_v4_compact_edges(regions memory)
{
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("edges.js"), ta_text(compact_edges_source)});
    heap_count count = {0};
    ta_tinyscript_engine *engine = program ? counted_engine(memory.other_frames, &count) : NULL;
    ta_tinyscript_session *session = NULL;
    if (!check(engine && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}}, &session) == TA_TINYSCRIPT_OK, "open compact edges session")) return 0;
    ta_tinyscript_step step;
    static uint8_t blob[1 << 16], damaged[1 << 16];
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    bool ok = call_export(session, (export_number){"setup", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE && step.number == 1 &&
        ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    /* Sparse heap: 400 dead strings created, so object_count > 400 while the compact offload stays small. */
    ta_tinyscript_status status = TA_TINYSCRIPT_INVALID;
    ta_tinyscript_session *again = ok ? reloaded(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 1u << 20, 0}, .image = {blob, output.length}}, &status) : NULL;
    ok = again != NULL && status == TA_TINYSCRIPT_OK &&
        call_export(again, (export_number){"verify", 0.0 / 0.0}, &step) == TA_TINYSCRIPT_DONE && step.number == 1;
    if (again) ta_tinyscript_session_close(again);
    ta_tinyscript_session_close(session);
    /* Every truncated body (re-signed so it reaches the decoder) is refused cleanly as INVALID. */
    size_t body = output.length - TA_DIGEST_BYTES;
    bool refusals = ok && body > 92;
    for (size_t cut = 92; cut < body && refusals; cut += 17) {
        size_t truncated = cut + TA_DIGEST_BYTES;
        memcpy(damaged, blob, cut);
        sign(damaged, truncated);
        ta_tinyscript_session *bad = NULL;
        refusals = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}, .image = {damaged, truncated}}, &bad, NULL) == TA_TINYSCRIPT_INVALID && !bad;
    }
    /* A 10-byte overflowing varint inside a re-signed body is refused cleanly as INVALID. */
    if (refusals && body > 110) {
        memcpy(damaged, blob, output.length);
        for (size_t at = body - 16; at < body; ++at) damaged[at] = 0xff;
        sign(damaged, output.length);
        ta_tinyscript_session *bad = NULL;
        ta_tinyscript_status s = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}, .image = {damaged, output.length}}, &bad, NULL);
        refusals = (s == TA_TINYSCRIPT_INVALID || s == TA_TINYSCRIPT_LIMIT) && !bad;
    }
    ta_tinyscript_engine_close(engine);
    return check(ok && refusals && count.blocks == 0,
                 "TSOF v4 preserves sparse heaps, odd stores, Unicode, -0.0, and refuses truncated or malformed re-signed blobs");
}

/* An offload is data: without a scope key its trailer is a plain SHA-256, which whoever writes the
 * bytes can make again. A frame whose position is past its function's code, signed again, is
 * refused as INVALID; it would be run as code. */
static int resigned_forged_frame_position(regions memory)
{
    static const char source[] =
        "export function settle(invoices: number): number {\n"
        "  let paid = 0;\n"
        "  for (let invoice = 0; invoice < invoices; ++invoice) paid += invoice;\n"
        "  return paid;\n"
        "}\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("settlement.ts"), ta_text(source)});
    heap_count count = {0};
    ta_tinyscript_engine *engine = program ? counted_engine(memory.other_frames, &count) : NULL;
    ta_tinyscript_session *session = NULL;
    if (!check(engine && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {NULL, 1u << 20, 0}}, &session) == TA_TINYSCRIPT_OK, "open the settlement session")) return 0;
    ta_tinyscript_step step;
    ta_tinyscript_value invoices = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 100000};
    static uint8_t blob[1 << 16], forged[1 << 16];
    ta_tinyscript_buffer output = {blob, sizeof blob, 0};
    bool parked = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("settle"), .argument_count = 1, .values = &invoices}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 500, &step) == TA_TINYSCRIPT_YIELD;
    /* The running frame as the offload writes it: its position, its generator and its value base. */
    uint8_t written[12] = {0};
    if (parked) {
        ta_tinyscript_executor *state = session->executor;
        const ta_frame *frame = ta_frame_top(state);
        uint32_t fields[3] = {frame->position, frame->generator, frame->value_base};
        for (unsigned i = 0; i < 12; ++i) written[i] = (uint8_t)(fields[i / 4] >> (8 * (i % 4)));
    }
    parked = parked && ta_tinyscript_session_offload(session, NULL, &output) == TA_TINYSCRIPT_OK;
    ta_tinyscript_session_close(session);
    size_t at = parked ? image_pattern((ta_buffer){blob, output.length, output.length}, (ta_bytes){written, sizeof written}) : 0;
    if (!check(parked && at < output.length, "the running frame is in the offload")) return 0;
    ta_tinyscript_status status = TA_TINYSCRIPT_INVALID;
    ta_tinyscript_session *again = reloaded(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 1u << 20, 0}, .image = {blob, output.length}}, &status);
    bool resumed = again != NULL && status == TA_TINYSCRIPT_OK;
    while (resumed && (status = ta_tinyscript_run(again, 1000000, &step)) == TA_TINYSCRIPT_YIELD) {}
    resumed = resumed && status == TA_TINYSCRIPT_DONE && step.number == 4999950000.0;
    if (again) ta_tinyscript_session_close(again);
    memcpy(forged, blob, output.length);
    forged[at + 2] = 0x40; /* Position four million and more: past any function's code. */
    sign(forged, output.length);
    ta_tinyscript_session *bad = NULL;
    bool refused = ta_tinyscript_session_reload(&(ta_tinyscript_reload_request){.program = program, .engine = engine,
        .workspace = {NULL, 1u << 20, 0}, .image = {forged, output.length}}, &bad, NULL) == TA_TINYSCRIPT_INVALID && !bad;
    if (bad) ta_tinyscript_session_close(bad);
    ta_tinyscript_engine_close(engine);
    return check(resumed && refused && count.blocks == 0, "a signed-again offload with a frame position past its code is refused");
}

#include "embedding/offload.inc"
