/* A host that runs bytecode built ahead of time, linked with libtinyscript-runtime.a alone:
 *
 *     tinyscript build order-total.ts                  # writes order-total.tsb
 *     cc -Iinclude server.c libtinyscript-runtime.a -o server
 *     printf '3 1999 10\n' | ./server order-total.tsb    # prints 5397
 *
 * It prepares the image once, then answers each line of standard input, an order's quantity, unit
 * price in cents and discount in percent, with total's result, each call in the same workspace. */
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

    /* The prepared module lives in this space for as long as the server runs. */
    size_t prepared_bytes = (size_t)length * 32 + RUN_BYTES;
    ta_tinyscript_prepare_request prepare = {{image, (size_t)length}, {malloc(prepared_bytes), prepared_bytes, 0}};
    ta_tinyscript_prepare_result prepared = {0};
    if (!prepare.workspace.data || ta_tinyscript_prepare(&prepare, &prepared) != TA_TINYSCRIPT_OK)
        return fail("cannot prepare the image");

    uint8_t *workspace = malloc(RUN_BYTES);
    if (!workspace) return fail("out of memory");
    double order[3];
    while (scanf("%lf %lf %lf", &order[0], &order[1], &order[2]) == 3) {
        ta_tinyscript_invoke_request request = {.name = {(const uint8_t *)"total", 5},
            .arguments = order, .argument_count = 3, .workspace = {workspace, RUN_BYTES, 0}};
        ta_tinyscript_invocation *call = NULL;
        ta_tinyscript_outcome outcome = {0};
        if (ta_tinyscript_invoke(prepared.module, &request, &call) != TA_TINYSCRIPT_OK ||
            ta_tinyscript_run(call, FUEL, &outcome) != TA_TINYSCRIPT_DONE || !outcome.has_result)
            return fail("total did not return");
        printf("%.0f\n", outcome.number);
    }
    return 0;
}
