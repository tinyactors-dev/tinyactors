/* The two runtimes build --target wasm-host links with, in the tool itself: tinyscript-runtime.wasm
 * (--runtime full) and tinyscript-runtime-core.wasm (--runtime core). A build that made them links
 * tools/runtimes-embedded.c (make RUNTIMES=embedded: mise run wasm-host:build, the release); one
 * that did not links tools/runtimes-none.c, whose runtimes are empty. */
#ifndef TINYSCRIPT_RUNTIMES_H
#define TINYSCRIPT_RUNTIMES_H

#include "tinyscript.h"

extern const ta_tinyscript_bytes runtime_full, runtime_core;

#endif
