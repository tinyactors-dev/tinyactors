/* tinyscript-runtime.wasm compiles JavaScript at run time (new Function, the tinyscript:compiler
 * import) but not TypeScript: the generated TypeScript parser is one function too large for the
 * WebAssembly backend to compile within a build machine's memory. Its entries refuse here, so a
 * TypeScript source compiled at run time is invalid; the program's own TypeScript is compiled ahead
 * of time by tinyscript compile. */
#include "tinyparse.h"

tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar);
tinyparse_result typescript_run(tinyparse_parser *parser);

tinyparse_result typescript_load(tinyparse_engine *engine, tinyparse_grammar **grammar)
{
    (void)engine;
    *grammar = 0;
    return TINYPARSE_INVALID;
}

tinyparse_result typescript_run(tinyparse_parser *parser)
{
    (void)parser;
    return TINYPARSE_INVALID;
}
