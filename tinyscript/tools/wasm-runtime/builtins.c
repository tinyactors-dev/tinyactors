/* The engine's built-ins: immutable preparation metadata and compiled WebAssembly, never bytecode.
 * Native libraries keep src/builtins-bc.c and its separately compiled bytecode image. */
#include "runtime.h"

#include "builtins-wasm.inc"
