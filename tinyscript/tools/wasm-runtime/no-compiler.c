/* The compile at run time of tinyscript-runtime-core.wasm, which links this in place of
 * src/compiler.c: refused. Eval, new Function, evaluateScript and tinyscript:compiler end with
 * UNSUPPORTED ("compiling at run time"), and the compiler and parsers they would reach leave the
 * runtime, which halves it (docs/wasm-host.md, the runtime). Code a module was compiled into ahead
 * of time runs as in tinyscript-runtime.wasm. */
#include "internal.h"

ta_tinyscript_status ta_compile_linked(const ta_compile_call *call)
{
    (void)call;
    return TA_TINYSCRIPT_UNSUPPORTED;
}
