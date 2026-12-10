/* Syntax checks, Unicode text and fuel. */
#include "support.h"

static int uri_workspace(regions suite)
{
    (void)suite;
    static const uint8_t space[] = {' ', 0};
    static const uint8_t output[] = {'%', 0, '2', 0, '0', 0};
    static const uint8_t reserved[] = {'%', 0, '2', 0, 'f', 0};
    uint8_t memory[sizeof output];
    for (size_t size = 0; size <= sizeof memory; ++size) {
        ta_buffer result = {memory, size, 0};
        ta_tinyscript_status status = ta_string_uri(TA_URI_ENCODE_COMPONENT, (ta_bytes){space, sizeof space}, &result);
        if (size < sizeof output) {
            if (!check(status == TA_TINYSCRIPT_LIMIT, "URI expansion respects the destination capacity")) return 0;
        } else if (!check(status == TA_TINYSCRIPT_OK && ta_equal((ta_bytes){memory, result.length},
                         (ta_bytes){output, sizeof output}), "URI expansion fits exactly")) return 0;
    }
    ta_buffer empty = {memory, 0, 0};
    return check(ta_string_uri(TA_URI_DECODE, (ta_bytes){reserved, sizeof reserved}, &empty) == TA_TINYSCRIPT_OK &&
                 empty.length == 0, "decoding an unchanged reserved escape needs no destination space");
}

static int unicode_boundary(regions memory)
{
    (void)memory;
    static const uint8_t input[] = {'a',0,0xf0,0x9f,0xaa,0xb2,0x5c,'n'};
    static const uint8_t expected[] = {'a',0,0,0,0x3e,0xd8,0xb2,0xde,0x5c,0,'n',0};
    static const uint8_t invalid[] = {0xed,0xa0,0x80};
    static const uint8_t isolated[] = {0,0xd8,'z',0};
    static const uint8_t replacement[] = {0xef,0xbf,0xbd,'z'};
    uint8_t buffer[32];
    ta_buffer out = {buffer, sizeof buffer, 0};
    if (!check(ta_tinyscript_decode_utf8((ta_bytes){input,sizeof input}, &out) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){expected,sizeof expected}) &&
               ta_tinyscript_encode_utf8((ta_bytes){expected,sizeof expected}, &out) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){input,sizeof input}),
               "literal Unicode round trip preserves embedded NUL and backslash")) return 0;
    out.capacity = 1;
    if (!check(ta_tinyscript_decode_utf8((ta_bytes){input,sizeof input}, &out) == TA_TINYSCRIPT_LIMIT &&
               out.length == sizeof expected, "short UTF-16 destination reports the length it needs")) return 0;
    out.capacity = out.length;
    if (!check(ta_tinyscript_decode_utf8((ta_bytes){input,sizeof input}, &out) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){expected,sizeof expected}),
               "UTF-16 decode fits in the length LIMIT reported")) return 0;
    out.capacity = 1;
    if (!check(ta_tinyscript_encode_utf8((ta_bytes){expected,sizeof expected}, &out) == TA_TINYSCRIPT_LIMIT &&
               out.length == sizeof input, "short UTF-8 destination reports the length it needs")) return 0;
    out.capacity = out.length;
    if (!check(ta_tinyscript_encode_utf8((ta_bytes){expected,sizeof expected}, &out) == TA_TINYSCRIPT_OK &&
               ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){input,sizeof input}),
               "UTF-8 encode fits in the length LIMIT reported")) return 0;
    out.capacity = sizeof buffer;
    return check(ta_tinyscript_decode_utf8((ta_bytes){invalid,sizeof invalid}, &out) == TA_TINYSCRIPT_INVALID &&
                 ta_tinyscript_encode_utf8((ta_bytes){isolated,1}, &out) == TA_TINYSCRIPT_INVALID &&
                 ta_tinyscript_encode_utf8((ta_bytes){isolated,sizeof isolated}, &out) == TA_TINYSCRIPT_OK &&
                 ta_equal((ta_bytes){buffer,out.length}, (ta_bytes){replacement,sizeof replacement}),
                 "reject malformed UTF-8 and replace unpaired UTF-16 on output");
}

static int lexical_boundaries(ta_tinyscript_compiler *compiler)
{
    static const char *const spaces[] = {
        "\t", "\v", "\f", " ", "\u00a0", "\u1680", "\u2000", "\u200a", "\u202f",
        "\u205f", "\u3000", "\ufeff", "\r", "\n", "\u2028", "\u2029"
    };
    for (size_t i = 0; i < sizeof spaces / sizeof spaces[0]; ++i) {
        char source[80];
        snprintf(source, sizeof source, "const%sélève%s=%s3", spaces[i], spaces[i], spaces[i]);
        ta_tinyscript_source unit = {ta_text("spaces.js"), ta_text(source)};
        ta_tinyscript_diagnostic d;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &unit, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &d) ==
                   TA_TINYSCRIPT_OK, "Unicode trivia at keyword and identifier boundaries")) return 0;
    }
    {
        /* A return outside every function is an early error of a Script (an SCXML <script>). */
        ta_tinyscript_source outside = {ta_text("return.js"), ta_text("if (paid) { return; }")};
        ta_tinyscript_source inside = {ta_text("return.js"), ta_text("const total = () => { return 1; }; class Cart { m() { return 2; } }")};
        ta_tinyscript_diagnostic d;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &outside, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &d) ==
                   TA_TINYSCRIPT_INVALID && d.offset == 12, "a return outside a function is a syntax error")) return 0;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &inside, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &d) ==
                   TA_TINYSCRIPT_OK, "a return inside a function or method is valid")) return 0;
    }
    static const char *const valid[] = {
        "Ω", "𐐀", "e\u0301", "x\u200c\u200d", "\\u{10400}", "x\\u0030", "({\\u0069f:1}).if",
        "({é:1}).\\u00e9", "typeofΩ", "'\u2028'", "'\u2029'", "'\\\r\n'", "`\u200b`",
        "/😀/", "/[\\u{1f600}]/u", "123 // comment\r", "123 // comment\u2028",
        "\U00016ea0" /* Beria Erfe, newly assigned in Unicode 17.0. */
    };
    static const char *const invalid[] = {
        "😀", "x😀", "\u0301", "\u200c", "\\u0030", "x\\u{1f600}", "\\uD800",
        "\\u{110000}", "\\u0069f", "x.\\u200d", "x\u200b", "x\u2060", "x\xc2\x85", "\u00ad",
        "'a\rb'", "/a\u2028b/", "/[a\u2029b]/", "/a\\\rb/", "\xf0\x80\x80\x80", "'\xed\xa0\x80'"
    };
    for (unsigned group = 0; group < 2; ++group) {
        const char *const *rows = group ? invalid : valid;
        size_t count = group ? sizeof invalid / sizeof invalid[0] : sizeof valid / sizeof valid[0];
        for (size_t i = 0; i < count; ++i) {
            ta_tinyscript_source unit = {ta_text("identifier.ts"), ta_text(rows[i])};
            ta_tinyscript_diagnostic d;
            if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &unit, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &d) ==
                       (group ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_OK) && d.offset <= unit.text.length,
                       rows[i])) return 0;
        }
    }
    return 1;
}

static int fuel(regions memory)
{
    static const uint8_t filename[] = "loop.js";
    static const uint8_t source[] =
        "function weight(i) { let base = i * (i + 1); if (i < 10) { return base; } return base + 10; } "
        "function low(i) { return i + 2; } function high(i) { return i + 5; } "
        "function rate(i) {switch(i){case -1:return 2;case 0:return 3;case 2:return 4;default:return 6;}} "
        "export function main() { let sum = 0; "
        "for (let i=0; i<10; i++) { const choose=i<5 ? low : high; sum += choose(i); } "
        "for (let i = 0; i < 20; i++) { let term = weight(i); sum = sum + term; } "
        "for (let i=-1;i<4;i++) sum += rate(i); "
        "const records = new Map([[0,1],[1,2]]); "
        "for (const n of records.values()) { if (n === 1) records.set(2,3); sum += Number(n); } return sum; }";
    static const uint8_t name[] = "main";
    const ta_tinyscript_source input = {{filename, sizeof filename - 1}, {source, sizeof source - 1}};
    ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {memory.compilation, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {memory.image, IMAGE_BYTES, 0}};
    ta_tinyscript_compiler *compiler;
    if (!check(ta_tinyscript_compiler_init((ta_tinyscript_buffer){memory.compiler, COMPILE_BYTES, 0},
                                        &compiler) == TA_TINYSCRIPT_OK, "initialize reusable compiler")) return 0;
    request.compiler = compiler;
    if (!lexical_boundaries(compiler)) return 0;
    const char *fragments[] = {"123", "({x:1}).x", "x => x", "1, 2", "/ok/.test('ok') // trailing",
                               "", "return", "1; 2", "a) + (b", "a); (b", "1 +"};
    for (unsigned i = 0; i < sizeof fragments / sizeof fragments[0]; ++i) {
        ta_tinyscript_source fragment = {ta_text("fragment.js"), ta_text(fragments[i])};
        ta_tinyscript_diagnostic diagnostic;
        if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &fragment, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &diagnostic) ==
                   (i < 5 ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID) && diagnostic.offset <= fragment.text.length,
                   fragments[i])) return 0;
    }
    const ta_tinyscript_source assertion = {ta_text("fragment.ts"), ta_text("value as number")};
    const ta_tinyscript_source empty = {ta_text("fragment.js"), {0}};
    const ta_tinyscript_source control = {ta_text("fragment.js"), ta_text("if (true) { let x = 1; }")};
    ta_tinyscript_source js_assertion = {empty.name, assertion.text};
    ta_tinyscript_diagnostic syntax;
    if (!check(ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &assertion, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &syntax) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &js_assertion, .goal = TA_TINYSCRIPT_EXPRESSION_SYNTAX}, &syntax) == TA_TINYSCRIPT_INVALID &&
               ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &empty, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &syntax) == TA_TINYSCRIPT_OK &&
               ta_tinyscript_check_syntax(compiler, &(ta_tinyscript_syntax_request){.source = &control, .goal = TA_TINYSCRIPT_PROGRAM_SYNTAX}, &syntax) == TA_TINYSCRIPT_OK,
               "JS and TS syntax goals")) return 0;
    if (!check(ta_tinyscript_compile(&request, &compiled) == TA_TINYSCRIPT_OK,
               "compile with retained grammar")) return 0;
    ta_tinyscript_compile_result repeated = {.image = {memory.other_frames, IMAGE_BYTES, 0}};
    if (!check(ta_tinyscript_compile(&request, &repeated) == TA_TINYSCRIPT_OK &&
               repeated.image.length == compiled.image.length, "compile again with retained grammar")) return 0;
    /* One check, not one per byte: a count per byte would move with the image's size (the ratchet,
     * tests/counts.txt). */
    bool same = true;
    for (size_t byte = 0; same && byte < compiled.image.length; ++byte) same = compiled.image.data[byte] == repeated.image.data[byte];
    if (!check(same, "deterministic compiler output")) return 0;
    const ta_tinyscript_program_request prepare = {
        .image = {memory.image, compiled.image.length}, .workspace = {memory.module, MODULE_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared;
    if (!check(ta_tinyscript_program_open(&prepare, &prepared.module, &prepared.diagnostic) == TA_TINYSCRIPT_OK, "prepare loop")) return 0;
    call_start invoke = {.name = {name, sizeof name - 1}, .workspace = {memory.frames, RUN_BYTES, 0}};
    ta_tinyscript_session *first;
    ta_tinyscript_session *second;
    if (!check(open_call(prepared.module, &invoke, &first) == TA_TINYSCRIPT_OK, "start whole loop")) return 0;
    invoke.workspace.data = memory.other_frames;
    ta_tinyscript_step whole;
    if (!check(ta_tinyscript_run(first, 2000, &whole) == TA_TINYSCRIPT_DONE && whole.number == 2867,
               "whole loop result")) return 0;
    for (uint64_t budget = 1; budget <= 80; ++budget) {
        if (!check(open_call(prepared.module, &invoke, &second) == TA_TINYSCRIPT_OK, "start stepped loop")) return 0;
        uint64_t remaining = whole.instructions;
        ta_tinyscript_step step;
        /* One check per budget, not per slice: a count that grew with the slices would rise when
         * the engine got slower (the ratchet, tests/counts.txt). */
        bool preserved = true;
        do {
            uint64_t expected = remaining < budget ? remaining : budget;
            remaining -= expected;
            ta_tinyscript_status status = ta_tinyscript_run(second, budget, &step);
            preserved = status == (remaining == 0 ? TA_TINYSCRIPT_DONE : TA_TINYSCRIPT_YIELD) && step.instructions == expected;
        } while (preserved && remaining != 0);
        if (!check(preserved, "stepped runs preserve decoded fuel")) return 0;
        if (!check(step.has_result && step.number == whole.number, "stepped loop result")) return 0;
    }
    return 1;
}

#include "embedding/syntax.inc"
