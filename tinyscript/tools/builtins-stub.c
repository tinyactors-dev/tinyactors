/* The built-ins' module tools/compile-builtins.c links with in place of src/builtins-bc.c, which
 * includes the module it writes: one without code or data, which no compile calls. */
#include "runtime.h"

const uint32_t ta_builtins_entries[TA_BUILTIN_BC_COUNT] = {0};
const ta_tinyscript_program ta_builtins_module = {.length_offset = -1};
