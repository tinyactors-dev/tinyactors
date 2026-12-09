#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "tinyscript.h"

static ta_tinyscript_bytes bytes(const char *s) {
    return (ta_tinyscript_bytes){(const uint8_t *)s, strlen(s)};
}

static int bytes_eq(ta_tinyscript_bytes a, const char *b) {
    size_t n = strlen(b);
    return a.length == n && memcmp(a.data, b, n) == 0;
}

int main(void) {
    static uint8_t compile_work[4 * 1024 * 1024], image_buf[128 * 1024];
    static uint8_t program_work[512 * 1024], engine_work[256 * 1024];
    static uint8_t session_work[128 * 1024], packet[4096], scratch[4096];

    const char *src =
        "import { request } from \"tinyscript:host\";\n"
        "export function total(qty: number): number {\n"
        "  const unit = request(\"catalog.price\", [\"sku-1\"]) as number;\n"
        "  return unit * qty;\n"
        "}\n";
    ta_tinyscript_source sources[] = {{bytes("order.ts"), bytes(src)}};
    ta_tinyscript_compile_result compiled = {
        .image = {image_buf, sizeof image_buf, 0},
    };
    ta_tinyscript_compile_request creq = {
        .sources = sources, .source_count = 1,
        .workspace = {compile_work, sizeof compile_work, 0},
    };
    if (ta_tinyscript_compile(&creq, &compiled) != TA_TINYSCRIPT_OK)
        return 1;

    ta_tinyscript_program *program = NULL;
    ta_tinyscript_program_request preq = {
        .image = {compiled.image.data, compiled.image.length},
        .workspace = {program_work, sizeof program_work, 0},
    };
    if (ta_tinyscript_program_open(&preq, &program, NULL) != TA_TINYSCRIPT_OK)
        return 2;

    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
        .workspace = {engine_work, sizeof engine_work, 0},
        .host_packet = {packet, sizeof packet, 0},
        .host_scratch = {scratch, sizeof scratch, 0},
    }, &engine);

    ta_tinyscript_session *session = NULL;
    ta_tinyscript_session_open(&(ta_tinyscript_session_request){
        .program = program, .engine = engine,
        .workspace = {session_work, sizeof session_work, 0},
    }, &session);

    ta_tinyscript_value qty = {
        .kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = 3,
    };
    ta_tinyscript_call(session, &(ta_tinyscript_call_request){
        .name = bytes("total"), .values = &qty, .argument_count = 1,
    });

    ta_tinyscript_step step = {0};
    ta_tinyscript_status st;
    while ((st = ta_tinyscript_run(session, 10000, &step))
           != TA_TINYSCRIPT_DONE) {
        if (st == TA_TINYSCRIPT_EFFECT) {
            ta_tinyscript_cbor_frame frame = {0};
            if (ta_tinyscript_cbor_read_frame(step.message, &frame) != TA_TINYSCRIPT_OK)
                return 3;
            ta_tinyscript_cbor_item items[4];
            ta_tinyscript_cbor_document args = {
                .message = frame.arguments, .items = items, .capacity = 4,
            };
            if (ta_tinyscript_cbor_decode(&args) != TA_TINYSCRIPT_OK || args.count < 2)
                return 3;
            /* items[0] is the outer [arg] array; items[1] is arg 0 */
            double price = bytes_eq(frame.method, "catalog.price") &&
                           bytes_eq(items[1].bytes, "sku-1") ? 12.0 : 0.0;

            uint8_t reply_buf[64];
            ta_tinyscript_buffer out = {reply_buf, sizeof reply_buf, 0};
            ta_tinyscript_cbor_writer writer;
            ta_tinyscript_cbor_writer_init(&writer, &out);
            ta_tinyscript_cbor_write_frame(&writer, &(ta_tinyscript_cbor_frame){
                .kind = TA_TINYSCRIPT_FRAME_REPLY, .id = frame.id,
            });
            ta_tinyscript_cbor_write_number(&writer, price);
            if (ta_tinyscript_cbor_writer_end(&writer) != TA_TINYSCRIPT_OK)
                return 3;
            ta_tinyscript_bytes r = {reply_buf, out.length};
            if (ta_tinyscript_reply(session, r) != TA_TINYSCRIPT_OK)
                return 3;
        } else if (st != TA_TINYSCRIPT_YIELD && st != TA_TINYSCRIPT_NOTIFY) {
            return 4;
        }
    }
    printf("total = %.0f\n", step.number);
    ta_tinyscript_end_job(session);
    ta_tinyscript_session_close(session);
    ta_tinyscript_engine_close(engine);
    ta_tinyscript_program_close(program);
    return 0;
}
