/* The shadow stack of roots of a wasm-host module (docs/wasm-host.md, collection): Backend B's pass
 * over each function's code that leaves, at every call that may collect, the function's live
 * references in its frame of the runtime's memory, where the collector finds them. */
#ifndef TA_SHADOW_H
#define TA_SHADOW_H

#include "internal.h"

/* A function's WebAssembly type as lanes (TA_I64, TA_BOOLEAN for i32, TA_NUMBER, TA_F32; result
 * TA_VOID for none). */
typedef struct { const uint8_t *parameters; uint32_t count; uint8_t result; } ta_shadow_signature;

/* What the pass reads of the module: the image, the shadow pointer's global, each callee's type
 * (call_type: by function index, imports first; indirect_type: by type index) and which of the
 * image's functions may reach a collection (may_collect, by image index). */
typedef struct ta_shadow_module ta_shadow_module;
struct ta_shadow_module {
    const ta_image *image;
    uint32_t pointer_global;
    bool (*call_type)(const ta_shadow_module *module, uint32_t function, ta_shadow_signature *signature);
    bool (*indirect_type)(const ta_shadow_module *module, uint32_t type, ta_shadow_signature *signature);
    const bool *may_collect;
    void *context;
};

/* Whether the function calls the runtime (an import) or a table slot itself, and the module
 * functions it calls (image indices, at most callee_capacity; count says how many it found). */
typedef struct { bool calls_runtime; uint32_t *callees; uint32_t callee_capacity, callee_count; } ta_shadow_calls;
bool ta_shadow_calls_of(const ta_shadow_module *module, const ta_function *function, ta_shadow_calls *calls);

/* The function's code with its shadow frame, written to output, or nothing written when no call of
 * it may collect (rewritten false). extra_locals: the locals the frame adds after the function's
 * own (an i32, an i64 and an i32), when rewritten. */
typedef struct { ta_writer *output; ta_arena *arena; bool rewritten; } ta_shadow_output;
bool ta_shadow_rewrite(const ta_shadow_module *module, const ta_function *function, ta_shadow_output *output);

enum { TA_SHADOW_EXTRA_LOCALS = 3 };

/* A module global's lane (a binding's, or a TDZ flag's i32), and whether it is writable (emit.c). */
uint8_t ta_global_lane(const ta_image *image, uint32_t index, bool *writable);

#endif
