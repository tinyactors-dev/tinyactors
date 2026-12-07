/* Sequentially consistent operations on shared bytes (d-shared-memory): a shared block's length,
 * read and grown. stdatomic.h is a freestanding header; every operation here is lock-free on the
 * targets the library builds for, so none calls a library function. */
#include "builtin.h"

#include <stdatomic.h>

_Static_assert(ATOMIC_POINTER_LOCK_FREE == 2, "a shared block's length is read and grown without a lock");
_Static_assert(sizeof(_Atomic size_t) == sizeof(size_t) && _Alignof(_Atomic size_t) == _Alignof(size_t),
               "a shared block's length is accessed in place as an atomic");

static _Atomic size_t *ta_shared_length_at(const ta_tinyscript_shared_block *block)
{
    return (_Atomic size_t *)(void *)(uintptr_t)&block->length;
}

size_t ta_shared_length(const ta_tinyscript_shared_block *block)
{
    return atomic_load_explicit(ta_shared_length_at(block), memory_order_seq_cst);
}

bool ta_shared_grow(ta_tinyscript_shared_block *block, size_t length)
{
    _Atomic size_t *at = ta_shared_length_at(block);
    size_t current = atomic_load_explicit(at, memory_order_seq_cst);
    for (;;) {
        if (length == current) return true;
        if (length < current) return false;
        if (atomic_compare_exchange_strong_explicit(at, &current, length, memory_order_seq_cst, memory_order_seq_cst)) return true;
    }
}
