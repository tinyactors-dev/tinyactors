/* Session offloading (ADR 0026): what binds an offload to the program and the runtime it came from.
 * The program's fingerprints are made once, when it opens; the runtime ABI hash from them, the
 * built-ins' build-time digest and the runtime's numbered tables. No struct's size or layout goes in:
 * an offload is pointer-free, so it reloads on another architecture of the same build. */
#include "runtime.h"

static void ta_hash_word(ta_sha256 *hash, uint64_t word)
{
    uint8_t bytes[8];
    for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(word >> (8 * i));
    ta_sha256_add(hash, (ta_bytes){bytes, sizeof bytes});
}

void ta_program_fingerprint(ta_tinyscript_module *module, ta_bytes image)
{
    ta_sha256 hash;
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, image);
    ta_sha256_end(&hash, &module->program_hash);
    /* The image heap's structure: what a session's references into it (TA_IMAGE_BASE + k, the
     * well-known ids it starts with) mean. */
    const ta_image_heap *heap = &module->image;
    ta_sha256_begin(&hash);
    ta_hash_word(&hash, heap->count);
    for (uint32_t k = 1; k <= heap->count; ++k) {
        const ta_object *object = heap->top - k;
        uint64_t word = object->kind;
        if (object->kind == TA_OBJECT_RECORD)
            word |= (uint64_t)object->value.ordinary.brand << 8 | (uint64_t)object->value.ordinary.boxed << 16 |
                (uint64_t)object->value.ordinary.error << 17;
        ta_hash_word(&hash, word);
    }
    for (uint32_t i = 0; i < TA_WELL_KNOWN_COUNT; ++i) ta_hash_word(&hash, heap->well_known[i]);
    ta_hash_word(&hash, heap->session_well_known_count);
    ta_digest digest;
    ta_sha256_end(&hash, &digest);
    module->image_digest = 0;
    for (unsigned i = 0; i < 8; ++i) module->image_digest |= (uint64_t)digest.bytes[i] << (8 * i);
}

/* The runtime's numbered tables an offload's words name: a library that numbers any of them
 * differently reads a blob as stale. */
static const uint64_t ta_runtime_tables[] = {
    TA_OBJECT_SHARED + 1, TA_BRAND_SHADOW_REALM + 1, TA_NATIVE_COUNT, TA_ALL_INTRINSICS, TA_WELL_KNOWN_COUNT,
    TA_DRIVER_KINDS, TA_BUILTIN_BC_COUNT, TA_ELEMENT_COUNT, TA_IMAGE_BASE, TA_LINKED_BASE, TA_BUILTINS_LITERAL_BASE,
    TA_FRAME_DEFAULT_LIMIT, TA_VALUE_DEPTH,
};

void ta_runtime_abi_hash(const ta_tinyscript_module *program, ta_digest *digest)
{
    ta_sha256 hash;
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, (ta_bytes){ta_builtins_digest, TA_DIGEST_BYTES});
    for (size_t i = 0; i < sizeof ta_runtime_tables / sizeof ta_runtime_tables[0]; ++i) ta_hash_word(&hash, ta_runtime_tables[i]);
    ta_hash_word(&hash, program->image_digest);
    ta_sha256_end(&hash, digest);
}
