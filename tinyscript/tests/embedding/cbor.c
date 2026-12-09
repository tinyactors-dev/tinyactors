/* The public CBOR codec: writing, reading, decoding, and host protocol frames. */
#include "support.h"

/* Hexadecimal digits as bytes, into a buffer of the caller's. */
static ta_bytes hex_bytes(const char *hex, uint8_t *bytes)
{
    size_t length = strlen(hex) / 2;
    for (size_t i = 0; i < length; ++i) {
        unsigned byte;
        sscanf(hex + 2 * i, "%2x", &byte);
        bytes[i] = (uint8_t)byte;
    }
    return (ta_bytes){bytes, length};
}

static bool written_is(const ta_tinyscript_cbor_writer *writer, const char *hex)
{
    uint8_t bytes[256];
    return ta_tinyscript_cbor_writer_end(writer) == TA_TINYSCRIPT_OK &&
        ta_equal((ta_bytes){writer->output->data, writer->output->length}, hex_bytes(hex, bytes));
}

/* Numbers as the engine writes them: safe integers as integers, -0, 2^53 and fractions as binary64,
 * every NaN as the quiet NaN; a record's keys in the order written. */
static int cbor_writes(regions memory)
{
    (void)memory;
    uint8_t room[256];
    ta_tinyscript_buffer output = {room, sizeof room, 0};
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_map(&writer, 2);
    ta_tinyscript_cbor_write_text(&writer, ta_text("sku"));
    ta_tinyscript_cbor_write_text(&writer, ta_text("sku-1"));
    ta_tinyscript_cbor_write_text(&writer, ta_text("quantity"));
    ta_tinyscript_cbor_write_number(&writer, 2);
    bool record = written_is(&writer, "A263736B7565736B752D31687175616E7469747902");
    union { uint64_t bits; double value; } signaling = {UINT64_C(0x7ff4000000000001)};
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_array(&writer, 8);
    ta_tinyscript_cbor_write_number(&writer, -0.0);
    ta_tinyscript_cbor_write_number(&writer, signaling.value);
    ta_tinyscript_cbor_write_number(&writer, 9007199254740992.0);
    ta_tinyscript_cbor_write_number(&writer, -9007199254740991.0);
    ta_tinyscript_cbor_write_number(&writer, 1.5);
    ta_tinyscript_cbor_write_number(&writer, -5);
    ta_tinyscript_cbor_write_tag(&writer, 2);
    ta_tinyscript_cbor_write_bytes(&writer, (ta_bytes){(const uint8_t *)"\x01\x00", 2});
    ta_tinyscript_cbor_write_simple(&writer, TA_TINYSCRIPT_CBOR_UNDEFINED);
    bool numbers = written_is(&writer, "88" "FB8000000000000000" "FB7FF8000000000000" "FB4340000000000000"
        "3B001FFFFFFFFFFFFE" "FB3FF8000000000000" "24" "C2420100" "F7");
    return check(record && numbers, "the writer writes values as the engine does");
}

/* A short buffer answers LIMIT with the length the item needs, and that length takes it whole;
 * what the protocol refuses is INVALID. */
static int cbor_writer_limits(regions memory)
{
    (void)memory;
    uint8_t room[64], whole[64];
    ta_tinyscript_buffer short_output = {room, 4, 0};
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &short_output);
    ta_tinyscript_cbor_write_array(&writer, 2);
    ta_tinyscript_cbor_write_text(&writer, ta_text("checkout"));
    ta_tinyscript_cbor_write_unsigned(&writer, 1000);
    bool limited = ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_LIMIT && short_output.length == 13;
    ta_tinyscript_buffer exact = {whole, short_output.length, 0};
    ta_tinyscript_cbor_writer_init(&writer, &exact);
    ta_tinyscript_cbor_write_array(&writer, 2);
    ta_tinyscript_cbor_write_text(&writer, ta_text("checkout"));
    ta_tinyscript_cbor_write_unsigned(&writer, 1000);
    bool fits = written_is(&writer, "8268636865636B6F75741903E8");
    ta_tinyscript_buffer output = {room, sizeof room, 0};
    /* Two roots; an array left short; text that is not UTF-8; simple value 19. */
    int refused = 0;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_unsigned(&writer, 1);
    ta_tinyscript_cbor_write_unsigned(&writer, 2);
    refused += ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_array(&writer, 2);
    ta_tinyscript_cbor_write_unsigned(&writer, 1);
    refused += ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_text(&writer, ta_text("\xc3("));
    refused += ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_simple(&writer, 19);
    refused += ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID;
    return check(limited && fits && refused == 4, "a short buffer is LIMIT with the length it needs; the protocol's refusals are INVALID");
}

/* The decoder's items: views into the message, members by key, the index past a nested item, and
 * binary16 and binary32 widened to binary64. */
static int cbor_reads(regions memory)
{
    (void)memory;
    uint8_t message[64];
    /* {"order": {"lines": [1, 2]}, "total": 1.0 (binary16), "tax": 2^-24 (binary16), "fee": 1.5 (binary32)} */
    ta_bytes bytes = hex_bytes("A4656F72646572A1656C696E657382010265746F74616CF93C0063746178F9000163666565FA3FC00000", message);
    ta_tinyscript_cbor_item items[16];
    ta_tinyscript_cbor_document document = {.message = bytes, .items = items, .capacity = 2};
    bool limited = ta_tinyscript_cbor_decode(&document) == TA_TINYSCRIPT_LIMIT && document.count == 13;
    document.capacity = 16;
    bool decoded = ta_tinyscript_cbor_decode(&document) == TA_TINYSCRIPT_OK && document.count == 13;
    uint32_t order = ta_tinyscript_cbor_member(&document, 0, ta_text("order"));
    uint32_t total = ta_tinyscript_cbor_member(&document, 0, ta_text("total"));
    uint32_t tax = ta_tinyscript_cbor_member(&document, 0, ta_text("tax"));
    uint32_t fee = ta_tinyscript_cbor_member(&document, 0, ta_text("fee"));
    uint32_t lines = order == UINT32_MAX ? UINT32_MAX : ta_tinyscript_cbor_member(&document, order, ta_text("lines"));
    bool found = decoded && lines != UINT32_MAX && items[lines].kind == TA_TINYSCRIPT_CBOR_ARRAY && items[lines].count == 2 &&
        items[lines].depth == 2 && items[lines + 2].value == 2 && ta_tinyscript_cbor_next(&document, order) == order + 5 &&
        items[1].bytes.data == bytes.data + 2 && ta_tinyscript_cbor_member(&document, 0, ta_text("lines")) == UINT32_MAX &&
        ta_tinyscript_cbor_member(&document, lines, ta_text("order")) == UINT32_MAX;
    bool floats = found && items[total].kind == TA_TINYSCRIPT_CBOR_FLOAT && items[total].value == UINT64_C(0x3ff0000000000000) &&
        items[tax].value == UINT64_C(0x3e70000000000000) && items[fee].value == UINT64_C(0x3ff8000000000000);
    return check(limited && floats, "the decoder's items find members, skip nested items and widen floats");
}

static ta_tinyscript_status read_all(ta_bytes message)
{
    ta_tinyscript_cbor_reader reader;
    ta_tinyscript_cbor_item item;
    ta_tinyscript_cbor_reader_init(&reader, message);
    ta_tinyscript_status status;
    while ((status = ta_tinyscript_cbor_read(&reader, &item)) == TA_TINYSCRIPT_OK) continue;
    return status;
}

/* What the protocol refuses: a head longer than it need be, an indefinite length, a byte after the
 * item, text that is not UTF-8, a simple value it has not, a count past the input, nesting past the
 * limit; and what it takes, nesting at the limit. */
static int cbor_refusals(regions memory)
{
    (void)memory;
    static const char *const refused[] = {"1805", "9F01FF", "0100", "61FF", "F820", "8501", "82010203"};
    uint8_t bytes[128];
    int refusals = 0;
    for (size_t i = 0; i < sizeof refused / sizeof refused[0]; ++i)
        refusals += read_all(hex_bytes(refused[i], bytes)) == TA_TINYSCRIPT_INVALID;
    for (size_t i = 0; i < 64; ++i) bytes[i] = 0x81;
    bytes[64] = 0x01;
    bool deepest = read_all((ta_bytes){bytes, 65}) == TA_TINYSCRIPT_DONE;
    for (size_t i = 0; i < 65; ++i) bytes[i] = 0x81;
    bytes[65] = 0x01;
    bool deeper = read_all((ta_bytes){bytes, 66}) == TA_TINYSCRIPT_INVALID;
    return check(refusals == (int)(sizeof refused / sizeof refused[0]) && deepest && deeper,
                 "the reader refuses what the protocol refuses, and nests to its limit");
}

/* A writer opening `arrays` arrays of one, then `last`: what writer_end answers, with the bytes in
 * output. */
static ta_tinyscript_status nested(ta_tinyscript_buffer *output, uint32_t arrays, void (*last)(ta_tinyscript_cbor_writer *))
{
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, output);
    for (uint32_t i = 0; i < arrays; ++i) ta_tinyscript_cbor_write_array(&writer, 1);
    last(&writer);
    return ta_tinyscript_cbor_writer_end(&writer);
}

static void write_one(ta_tinyscript_cbor_writer *writer) { ta_tinyscript_cbor_write_unsigned(writer, 1); }
static void write_empty(ta_tinyscript_cbor_writer *writer) { ta_tinyscript_cbor_write_array(writer, 0); }
static void write_empty_map(ta_tinyscript_cbor_writer *writer) { ta_tinyscript_cbor_write_map(writer, 0); }
static void write_tagged(ta_tinyscript_cbor_writer *writer)
{
    ta_tinyscript_cbor_write_tag(writer, 2);
    ta_tinyscript_cbor_write_bytes(writer, (ta_bytes){(const uint8_t *)"\x01", 1});
}

/* The writer nests as deep as the reader reads, and no deeper: 64 containers and tags, an empty one
 * counted, write and read back; a 65th is INVALID on both sides. */
static int cbor_nesting(regions memory)
{
    (void)memory;
    uint8_t room[128];
    ta_tinyscript_buffer output = {room, sizeof room, 0};
    bool deepest = nested(&output, 64, write_one) == TA_TINYSCRIPT_OK && output.length == 65 &&
        read_all((ta_bytes){room, output.length}) == TA_TINYSCRIPT_DONE;
    bool empty_deepest = nested(&output, 63, write_empty) == TA_TINYSCRIPT_OK && output.length == 64 &&
        read_all((ta_bytes){room, output.length}) == TA_TINYSCRIPT_DONE;
    bool tag_deepest = nested(&output, 63, write_tagged) == TA_TINYSCRIPT_OK &&
        read_all((ta_bytes){room, output.length}) == TA_TINYSCRIPT_DONE;
    int refused = 0;
    void (*const past[])(ta_tinyscript_cbor_writer *) = {write_empty, write_empty_map, write_tagged};
    for (size_t i = 0; i < sizeof past / sizeof past[0]; ++i) refused += nested(&output, 64, past[i]) == TA_TINYSCRIPT_INVALID;
    refused += nested(&output, 65, write_one) == TA_TINYSCRIPT_INVALID;
    /* What the writer refuses, the reader refuses: 64 arrays of one around an empty one. */
    for (size_t i = 0; i < 64; ++i) room[i] = 0x81;
    room[64] = 0x80;
    bool unread = read_all((ta_bytes){room, 65}) == TA_TINYSCRIPT_INVALID;
    return check(deepest && empty_deepest && tag_deepest && refused == 4 && unread,
                 "the writer nests to the reader's limit, an empty container counted, and no further");
}

static void write_nothing(ta_tinyscript_cbor_writer *writer) { (void)writer; }

/* A tag of 64 bits reads back; an item left unfinished is INVALID also when output is short; and a
 * NULL argument or a span with no data is INVALID, not a crash. */
static int cbor_edges(regions memory)
{
    (void)memory;
    uint8_t room[32];
    ta_tinyscript_buffer output = {room, sizeof room, 0};
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_tag(&writer, UINT64_C(0x100000001));
    ta_tinyscript_cbor_write_unsigned(&writer, 7);
    ta_tinyscript_cbor_item items[2];
    ta_tinyscript_cbor_document document = {.message = {room, output.length}, .items = items, .capacity = 2};
    bool tagged = written_is(&writer, "DB000000010000000107") && ta_tinyscript_cbor_decode(&document) == TA_TINYSCRIPT_OK &&
        document.count == 2 && items[0].kind == TA_TINYSCRIPT_CBOR_TAG && items[0].value == UINT64_C(0x100000001) &&
        items[1].value == 7;
    /* Short and unfinished: an array of two given one; no item at all. */
    ta_tinyscript_buffer short_output = {room, 1, 0};
    ta_tinyscript_cbor_writer_init(&writer, &short_output);
    ta_tinyscript_cbor_write_array(&writer, 2);
    ta_tinyscript_cbor_write_text(&writer, ta_text("checkout"));
    bool unfinished = ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID &&
        nested(&(ta_tinyscript_buffer){room, 0, 0}, 0, write_nothing) == TA_TINYSCRIPT_INVALID &&
        nested(&(ta_tinyscript_buffer){room, 1, 0}, 1, write_one) == TA_TINYSCRIPT_LIMIT;
    ta_bytes unbacked = {NULL, 3};
    ta_tinyscript_cbor_reader reader;
    ta_tinyscript_cbor_item item;
    ta_tinyscript_cbor_reader_init(NULL, ta_text("01"));
    ta_tinyscript_cbor_reader_init(&reader, unbacked);
    int refused = ta_tinyscript_cbor_read(&reader, &item) == TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_reader_init(&reader, hex_bytes("01", room));
    refused += ta_tinyscript_cbor_read(NULL, &item) == TA_TINYSCRIPT_INVALID;
    refused += ta_tinyscript_cbor_read(&reader, NULL) == TA_TINYSCRIPT_INVALID;
    refused += ta_tinyscript_cbor_decode(NULL) == TA_TINYSCRIPT_INVALID;
    document = (ta_tinyscript_cbor_document){.message = unbacked, .items = items, .capacity = 2, .count = 7};
    refused += ta_tinyscript_cbor_decode(&document) == TA_TINYSCRIPT_INVALID && document.count == 0;
    refused += ta_tinyscript_cbor_next(NULL, 0) == UINT32_MAX;
    refused += ta_tinyscript_cbor_member(NULL, 0, ta_text("order")) == UINT32_MAX;
    ta_tinyscript_cbor_writer_init(NULL, &output);
    ta_tinyscript_cbor_write_array(NULL, 1);
    ta_tinyscript_cbor_write_text(NULL, ta_text("\xc3("));
    ta_tinyscript_cbor_write_simple(NULL, 19);
    ta_tinyscript_cbor_write_number(NULL, 1.5);
    ta_tinyscript_cbor_write_frame(NULL, NULL);
    refused += ta_tinyscript_cbor_writer_end(NULL) == TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_text(&writer, unbacked);
    refused += ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_frame frame;
    refused += ta_tinyscript_cbor_read_frame(unbacked, &frame) == TA_TINYSCRIPT_INVALID;
    return check(tagged && unfinished && refused == 10, "a 64-bit tag reads back; unfinished items and NULL arguments are INVALID");
}

/* A session's request read with the frame reader, its arguments decoded, and the reply written with
 * the frame writer: the session takes it and finishes with the value. A notification's head has no
 * id. */
static int cbor_frames(regions memory)
{
    static const char source[] =
        "import { request } from \"tinyscript:host\";\n"
        "export function main() { return request(\"catalog.price\", [\"sku-1\"]).amount * 3; }\n";
    const ta_tinyscript_program *program = prepare_source(memory, (ta_tinyscript_source){ta_text("frames.ts"), ta_text(source)});
    ta_tinyscript_session *session = NULL;
    if (!check(program && ta_tinyscript_session_open(&(ta_tinyscript_session_request){.engine = executor(), .program = program,
                   .workspace = {memory.frames, RUN_BYTES, 0}}, &session) == TA_TINYSCRIPT_OK, "open the frames session")) return 0;
    ta_tinyscript_step step;
    ta_tinyscript_cbor_frame frame;
    bool asked = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = ta_text("main")}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 1000000, &step) == TA_TINYSCRIPT_EFFECT &&
        ta_tinyscript_cbor_read_frame(step.message, &frame) == TA_TINYSCRIPT_OK && frame.kind == TA_TINYSCRIPT_FRAME_REQUEST &&
        frame.id == step.request && ta_equal(frame.method, ta_text("catalog.price"));
    ta_tinyscript_cbor_item items[4];
    ta_tinyscript_cbor_document arguments = {.message = frame.arguments, .items = items, .capacity = 4};
    asked = asked && ta_tinyscript_cbor_decode(&arguments) == TA_TINYSCRIPT_OK && arguments.count == 2 &&
        ta_equal(items[1].bytes, ta_text("sku-1"));
    uint8_t room[64];
    ta_tinyscript_buffer output = {room, sizeof room, 0};
    ta_tinyscript_cbor_writer writer;
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){.kind = TA_TINYSCRIPT_FRAME_REPLY, .id = frame.id});
    ta_tinyscript_cbor_write_map(&writer, 1);
    ta_tinyscript_cbor_write_text(&writer, ta_text("amount"));
    ta_tinyscript_cbor_write_number(&writer, 14);
    bool replied = asked && ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_reply(session, (ta_bytes){room, output.length}) == TA_TINYSCRIPT_OK &&
        ta_tinyscript_run(session, 1000000, &step) == TA_TINYSCRIPT_DONE && step.number == 42;
    ta_tinyscript_session_close(session);
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){.kind = TA_TINYSCRIPT_FRAME_NOTIFICATION, .method = ta_text("audit.paid")});
    ta_tinyscript_cbor_write_array(&writer, 0);
    bool notified = written_is(&writer, "83046A61756469742E7061696480");
    ta_tinyscript_cbor_writer_init(&writer, &output);
    ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){.kind = TA_TINYSCRIPT_FRAME_REPLY, .id = 0});
    ta_tinyscript_cbor_write_simple(&writer, TA_TINYSCRIPT_CBOR_NULL);
    bool unnumbered = ta_tinyscript_cbor_writer_end(&writer) == TA_TINYSCRIPT_INVALID;
    uint8_t bytes[16];
    bool unread = ta_tinyscript_cbor_read_frame(hex_bytes("830201", bytes), &frame) == TA_TINYSCRIPT_INVALID;
    return check(replied && notified && unnumbered && unread, "frames read from a session and written to it");
}

#include "embedding/cbor.inc"
