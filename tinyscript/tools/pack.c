#include <stdio.h>
#include <stdlib.h>
#include "tinyparse.h"

int main(int count, char **arguments)
{
    if (count != 2) return 1;
    FILE *source = fopen(arguments[1], "rb");
    if (source == NULL || fseek(source, 0, SEEK_END) != 0) return 1;
    long length = ftell(source);
    if (length <= 0 || (unsigned long)length > UINT32_MAX || fseek(source, 0, SEEK_SET) != 0)
        return 1;
    enum { GRANT_BYTES = 16 * 1024 * 1024 };
    void *grant = malloc(GRANT_BYTES);
    uint8_t *input = malloc((size_t)length);
    if (grant == NULL || input == NULL || fread(input, 1, (size_t)length, source) != (size_t)length)
        return 1;
    fclose(source);
    tinyparse_engine *engine = tinyparse_open((tinyparse_configuration){
        .memory = { .base = grant, .size = GRANT_BYTES },
    });
    const tinyparse_source grammar_source = { .bytes = {input, (uint32_t)length} };
    tinyparse_grammar *grammar = NULL;
    if (engine == NULL || tinyparse_compile_scheme(engine, grammar_source, &grammar) != TINYPARSE_OK)
        return 1;
    tinyparse_string packed;
    if (tinyparse_grammar_serialize(grammar, &packed) != TINYPARSE_OK)
        return 1;
    puts("static const uint8_t packed_grammar[] = {");
    for (uint32_t index = 0; index < packed.length; ++index) {
        printf("%u,%s", (unsigned)packed.pointer[index], (index % 16 == 15) ? "\n" : " ");
    }
    puts("\n};");
    free(input);
    free(grant);
    return ferror(stdout) ? 1 : 0;
}
