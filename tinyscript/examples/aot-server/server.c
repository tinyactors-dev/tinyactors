/* A host that runs bytecode built ahead of time, linked with libtinyscript-runtime.a alone:
 *
 *     tinyscript build order-total.ts                  # writes order-total.tsb
 *     cc -Iinclude server.c libtinyscript-runtime.a -o server
 *     printf '3 1999 10\n' | ./server order-total.tsb    # prints 5397
 *
 * It opens the image once, then answers each line of standard input, an order's quantity, unit
 * price in cents and discount in percent, with total's result, each a call in the same session. */
#include "tinyscript.h"
#include <stdio.h>
#include <stdlib.h>

enum { FUEL = 1000000 };
static const size_t RUN_BYTES = (size_t)1 << 20;

static int fail(const char *what)
{
    fprintf(stderr, "server: %s\n", what);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 2) return fail("usage: server FILE.tsb");
    FILE *file = fopen(argv[1], "rb");
    if (!file) return fail("cannot open the image");
    fseek(file, 0, SEEK_END);
    long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    uint8_t *image = malloc((size_t)length);
    size_t read = image ? fread(image, 1, (size_t)length, file) : 0;
    fclose(file);
    if (read != (size_t)length) return fail("cannot read the image");

    /* The program, the engine and the session live in these spaces for as long as the server runs. */
    size_t program_bytes = (size_t)length * 32 + RUN_BYTES;
    uint8_t *program_memory = malloc(program_bytes), *engine_memory = malloc(RUN_BYTES), *workspace = malloc(RUN_BYTES);
    if (!program_memory || !engine_memory || !workspace) return fail("out of memory");
    ta_tinyscript_program *program;
    if (ta_tinyscript_program_open(&(ta_tinyscript_program_request){.image = {image, (size_t)length},
            .workspace = {program_memory, program_bytes, 0}}, &program, NULL) != TA_TINYSCRIPT_OK)
        return fail("cannot open the image");
    ta_tinyscript_engine *engine;
    ta_tinyscript_session *session;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){.workspace = {engine_memory, RUN_BYTES, 0}},
            &engine) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = engine,
            .workspace = {workspace, RUN_BYTES, 0}}, &session) != TA_TINYSCRIPT_OK)
        return fail("cannot open a session");

    ta_tinyscript_value order[3] = {{.kind = TA_TINYSCRIPT_NUMBER_VALUE}, {.kind = TA_TINYSCRIPT_NUMBER_VALUE},
                                    {.kind = TA_TINYSCRIPT_NUMBER_VALUE}};
    while (scanf("%lf %lf %lf", &order[0].number, &order[1].number, &order[2].number) == 3) {
        ta_tinyscript_step outcome = {0};
        if (ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = {(const uint8_t *)"total", 5},
                .argument_count = 3, .values = order}) != TA_TINYSCRIPT_OK ||
            ta_tinyscript_run(session, FUEL, &outcome) != TA_TINYSCRIPT_DONE || !outcome.has_result)
            return fail("total did not return");
        printf("%.0f\n", outcome.number);
    }
    return 0;
}
