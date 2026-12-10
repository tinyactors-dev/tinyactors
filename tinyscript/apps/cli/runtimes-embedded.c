/* The runtimes, embedded when the tool is linked (C23's #embed): compiled with --embed-dir naming
 * the directory that holds them. */
#include "runtimes.h"

static const uint8_t full[] = {
#embed <tinyscript-runtime.wasm>
};

static const uint8_t core[] = {
#embed <tinyscript-runtime-core.wasm>
};

const ta_tinyscript_bytes runtime_full = {full, sizeof full}, runtime_core = {core, sizeof core};
