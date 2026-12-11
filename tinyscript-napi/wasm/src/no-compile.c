/*
 * Stub compiler bridge for the runtime-only @tinyactors/tinyscript module
 * (tinyscript-runtime.wasm). Refuses compilation with TA_TINYSCRIPT_UNSUPPORTED
 * so precompiled .tsb images run without linking the compiler or parsers.
 */
#include "js.h"

uint32_t ts_js_has_compiler(void) { return 0u; }

TS_JS void ts_js_compile_reset(void) {}

TS_JS uint32_t ts_js_compile_add_file(uint32_t name_length, uint32_t text_length, uint32_t is_source)
{
    (void)name_length;
    (void)text_length;
    (void)is_source;
    return (uint32_t)TA_TINYSCRIPT_UNSUPPORTED;
}

TS_JS uint32_t ts_js_compile_script_entry(uint32_t source_index, uint32_t export_length, uint32_t declare_length)
{
    (void)source_index;
    (void)export_length;
    (void)declare_length;
    return (uint32_t)TA_TINYSCRIPT_UNSUPPORTED;
}

TS_JS uint32_t ts_js_compile_run(uint32_t entry_source, uint32_t target, uint32_t debug)
{
    (void)entry_source;
    (void)target;
    (void)debug;
    ta_tinyscript_diagnostic diagnostic = {
        "compiler is not included in the runtime-only module; compile ahead of time or load tinyscript.wasm",
        0u,
        0u,
        {NULL, 0u},
    };
    ts_js_set_diagnostic(TA_TINYSCRIPT_UNSUPPORTED, &diagnostic);
    return (uint32_t)TA_TINYSCRIPT_UNSUPPORTED;
}
