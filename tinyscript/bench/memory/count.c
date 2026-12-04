/* A counting allocator for the measurement: the program links with
 * -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=free, so every
 * call of those four in the program's own objects and in the static
 * libraries it links (core, its QuickJS datamodel and QuickJS, Tinyscript's
 * adapter) comes here. Each block counts as glibc's chunk holds it: its
 * usable size plus the 8 B header (malloc_usable_size), which is what the
 * heap gives up for it. Calls glibc makes inside itself are not counted. */
#define _GNU_SOURCE
#include <malloc.h>
#include <stddef.h>
#include <stdlib.h>
#include "count.h"

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *pointer, size_t size);
void __real_free(void *pointer);
void *__wrap_malloc(size_t size);
void *__wrap_calloc(size_t count, size_t size);
void *__wrap_realloc(void *pointer, size_t size);
void __wrap_free(void *pointer);

enum { CHUNK_HEADER = sizeof(size_t) };

static ta_memory_heap counted;

static size_t chunk(void *pointer) {
    return pointer ? malloc_usable_size(pointer) + CHUNK_HEADER : 0;
}

static void *add(void *pointer) {
    if (pointer) {
        counted.bytes += chunk(pointer);
        ++counted.blocks;
    }
    return pointer;
}

void *__wrap_malloc(size_t size) { return add(__real_malloc(size)); }

void *__wrap_calloc(size_t count, size_t size) { return add(__real_calloc(count, size)); }

void *__wrap_realloc(void *pointer, size_t size) {
    size_t before = chunk(pointer);
    void *result = __real_realloc(pointer, size);
    if (!result) return size ? NULL : (counted.bytes -= before, --counted.blocks, NULL);
    counted.bytes = counted.bytes - before + chunk(result);
    if (!pointer) ++counted.blocks;
    return result;
}

void __wrap_free(void *pointer) {
    if (!pointer) return;
    counted.bytes -= chunk(pointer);
    --counted.blocks;
    __real_free(pointer);
}

ta_memory_heap ta_memory_heap_now(void) { return counted; }
