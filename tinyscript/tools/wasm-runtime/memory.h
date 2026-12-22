/* Shared freestanding memory support for the compiled guest and suites interpreter runtimes.
 * Include in exactly one translation unit of each runtime. */
#ifndef TA_WASM_MEMORY_H
#define TA_WASM_MEMORY_H

/* What the compiler may call for a copy or a fill it lowers to a call. */
void *memcpy(void *destination, const void *source, size_t count);
void *memmove(void *destination, const void *source, size_t count);
void *memset(void *destination, int value, size_t count);
int memcmp(const void *left, const void *right, size_t count);

void *memcpy(void *destination, const void *source, size_t count)
{
    __builtin_memmove(destination, source, count); /* bulk memory: overlap-safe. */
    return destination;
}

void *memmove(void *destination, const void *source, size_t count)
{
    __builtin_memmove(destination, source, count);
    return destination;
}

void *memset(void *destination, int value, size_t count)
{
    __builtin_memset(destination, value, count);
    return destination;
}

int memcmp(const void *left, const void *right, size_t count)
{
    const unsigned char *a = left, *b = right;
    for (size_t i = 0; i < count; ++i)
        if (a[i] != b[i]) return a[i] < b[i] ? -1 : 1;
    return 0;
}

enum { TA_HOST_PAGE = 65536, TA_HOST_CLASSES = 32, TA_HOST_SMALLEST = 4 /* 16 bytes */ };

/* Blocks by power-of-two size class, carved from memory the module grows; a released block goes
 * on its class's free list. The executor's allocator gives each release the size it allocated. */
static struct {
    uint8_t *next, *end;
    void *free[TA_HOST_CLASSES];
} ta_host_memory;

static unsigned ta_host_class(size_t size)
{
    unsigned power = TA_HOST_SMALLEST;
    while (power < TA_HOST_CLASSES && ((size_t)1 << power) < size) ++power;
    return power;
}

static void *ta_host_allocate(void *context, size_t size, size_t align)
{
    (void)context;
    (void)align; /* At most 8; every class is a multiple of 16 from a 16-aligned start. */
    unsigned power = ta_host_class(size ? size : 1);
    if (power >= TA_HOST_CLASSES) return NULL;
    void *block = ta_host_memory.free[power];
    if (block) {
        ta_host_memory.free[power] = *(void **)block;
        return block;
    }
    size_t bytes = (size_t)1 << power;
    if ((size_t)(ta_host_memory.end - ta_host_memory.next) < bytes) {
        size_t pages = (bytes + TA_HOST_PAGE - 1) / TA_HOST_PAGE;
        size_t old = __builtin_wasm_memory_grow(0, pages);
        if (old == SIZE_MAX) return NULL;
        uint8_t *start = (uint8_t *)(old * TA_HOST_PAGE);
        if (ta_host_memory.end != start) ta_host_memory.next = start; /* The tail before it stays unused. */
        ta_host_memory.end = start + pages * TA_HOST_PAGE;
    }
    block = ta_host_memory.next;
    ta_host_memory.next += bytes;
    return block;
}

static void ta_host_release(void *context, void *pointer, size_t size)
{
    (void)context;
    if (!pointer) return;
    unsigned power = ta_host_class(size ? size : 1);
    *(void **)pointer = ta_host_memory.free[power];
    ta_host_memory.free[power] = pointer;
}

static const ta_tinyscript_allocator ta_host_allocator = {NULL, ta_host_allocate, ta_host_release};

#endif
