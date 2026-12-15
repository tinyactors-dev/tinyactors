/* Sequentially consistent operations on shared bytes (d-shared-memory): a shared block's length,
 * read and grown, and the Atomics namespace (ECMA-262 25.4). stdatomic.h is a freestanding header;
 * every operation here is lock-free on the targets the library builds for, so none calls a library
 * function. An element of a view over unshared memory, which only its session sees, is read and
 * written plainly. wait, waitAsync and notify on shared memory are host requests (atomics-host.c). */
#include "builtin.h"

#include <stdatomic.h>

_Static_assert(ATOMIC_POINTER_LOCK_FREE == 2, "a shared block's length is read and grown without a lock");
_Static_assert(ATOMIC_CHAR_LOCK_FREE == 2 && ATOMIC_SHORT_LOCK_FREE == 2 && ATOMIC_INT_LOCK_FREE == 2 && ATOMIC_LLONG_LOCK_FREE == 2,
               "Atomics operates on elements of 1, 2, 4 and 8 bytes without a lock (Atomics.isLockFree)");
_Static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__, "an atomic element's bits are its little-endian bytes");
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

/* An element Atomics operates on: its address, its size, and whether another agent may see it. */
typedef struct { uint8_t *at; size_t size; bool shared; } ta_atomic_cell;

static uint64_t ta_atomic_mask(size_t size)
{
    return size == 8 ? UINT64_MAX : (UINT64_C(1) << (8 * size)) - 1;
}

static uint64_t ta_atomic_load(ta_atomic_cell cell)
{
    if (!cell.shared) return ta_element_bits(cell.at, cell.size);
    void *at = cell.at;
    switch (cell.size) {
        case 1: return atomic_load_explicit((_Atomic uint8_t *)at, memory_order_seq_cst);
        case 2: return atomic_load_explicit((_Atomic uint16_t *)at, memory_order_seq_cst);
        case 4: return atomic_load_explicit((_Atomic uint32_t *)at, memory_order_seq_cst);
        default: return atomic_load_explicit((_Atomic uint64_t *)at, memory_order_seq_cst);
    }
}

/* Writes desired when the element holds *expected; otherwise *expected is what it holds. */
static bool ta_atomic_swap(ta_atomic_cell cell, uint64_t *expected, uint64_t desired)
{
    void *at = cell.at;
    bool done;
    if (!cell.shared) {
        uint64_t seen = ta_element_bits(cell.at, cell.size);
        done = seen == *expected;
        if (done) ta_store_bits(cell.at, desired, cell.size);
        *expected = seen;
        return done;
    }
    switch (cell.size) {
        case 1: {
            uint8_t seen = (uint8_t)*expected;
            done = atomic_compare_exchange_strong_explicit((_Atomic uint8_t *)at, &seen, (uint8_t)desired, memory_order_seq_cst, memory_order_seq_cst);
            *expected = seen;
            return done;
        }
        case 2: {
            uint16_t seen = (uint16_t)*expected;
            done = atomic_compare_exchange_strong_explicit((_Atomic uint16_t *)at, &seen, (uint16_t)desired, memory_order_seq_cst, memory_order_seq_cst);
            *expected = seen;
            return done;
        }
        case 4: {
            uint32_t seen = (uint32_t)*expected;
            done = atomic_compare_exchange_strong_explicit((_Atomic uint32_t *)at, &seen, (uint32_t)desired, memory_order_seq_cst, memory_order_seq_cst);
            *expected = seen;
            return done;
        }
        default: return atomic_compare_exchange_strong_explicit((_Atomic uint64_t *)at, expected, desired, memory_order_seq_cst, memory_order_seq_cst);
    }
}

/* A read-modify-write (25.4.3.17 AtomicReadModifyWrite) of the operand: the old bits. */
static uint64_t ta_atomic_modify(ta_atomic_cell cell, uint32_t id, uint64_t operand)
{
    uint64_t old = ta_atomic_load(cell), mask = ta_atomic_mask(cell.size);
    for (;;) {
        uint64_t next = id == TA_NATIVE_STATIC_ATOMICS_ADD ? old + operand : id == TA_NATIVE_STATIC_ATOMICS_SUB ? old - operand :
            id == TA_NATIVE_STATIC_ATOMICS_AND ? old & operand : id == TA_NATIVE_STATIC_ATOMICS_OR ? old | operand :
            id == TA_NATIVE_STATIC_ATOMICS_XOR ? old ^ operand : operand;
        if (ta_atomic_swap(cell, &old, next & mask)) return old;
    }
}

/* A value converted for an element of the type: ToBigInt and its low 64 bits for a BigInt type,
 * ToIntegerOrInfinity and its low bits otherwise; value is what Atomics.store returns. */
typedef struct { ta_binary64 value; uint64_t bits; } ta_atomic_operand;

static bool ta_atomic_convert(ta_tinyscript_executor *state, ta_atomic_cell cell, ta_atomic_operand *operand)
{
    if (cell.size == 8) {
        if (!ta_to_bigint(state, operand->value)) return false;
        double handle = ta_pop(state);
        const ta_bigint *integer = ta_bigint_at(state, handle);
        if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        uint64_t magnitude = (integer->count ? integer->limbs[0] : 0) | (integer->count > 1 ? (uint64_t)integer->limbs[1] << 32 : 0);
        operand->bits = integer->negative ? 0 - magnitude : magnitude;
        operand->value = ta_pack_value(TA_BIGINT, handle);
        return true;
    }
    double number;
    if (!ta_integer_of(state, operand->value, &number)) return false;
    operand->bits = ta_modular(number, cell.size) & ta_atomic_mask(cell.size);
    operand->value = ta_pack_value(TA_NUMBER, number);
    return true;
}

/* An element's bits as the value of its type, pushed. */
static bool ta_atomic_push(ta_tinyscript_executor *state, uint64_t bits, uint8_t type)
{
    if (type >= TA_ELEMENT_BIGINT64) return ta_push_bigint_bits(state, bits, type);
    uint8_t bytes[8];
    ta_store_bits(bytes, bits, ta_element_size(type));
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_element_number(bytes, type)));
}

/* Whether Atomics operates on the element type (ValidateIntegerTypedArray, 25.4.3.1): a waiting
 * operation only on Int32 and BigInt64, the others on every integer type but Uint8Clamped. */
static bool ta_atomic_type(uint8_t type, bool waitable)
{
    if (waitable) return type == TA_ELEMENT_INT32 || type == TA_ELEMENT_BIGINT64;
    return type == TA_ELEMENT_INT8 || type == TA_ELEMENT_UINT8 || type == TA_ELEMENT_INT16 || type == TA_ELEMENT_UINT16 ||
        type == TA_ELEMENT_INT32 || type == TA_ELEMENT_UINT32 || type == TA_ELEMENT_BIGINT64 || type == TA_ELEMENT_BIGUINT64;
}

/* The view an operation names, after the checks of its arguments' conversions (ValidateTypedArray,
 * and RevalidateAtomicAccess, 25.4.3.4): a TypeError out of bounds, a RangeError past the element. */
typedef struct { ta_binary64 view; size_t offset; } ta_atomic_access;

static bool ta_atomic_cell_of(ta_tinyscript_executor *state, ta_atomic_access access, ta_atomic_cell *cell)
{
    const ta_byte_box *box = ta_byte_array_at(state, access.view);
    if (!box || box->detached) return box ? ta_detached_error(state) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (box->out_of_bounds) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform Atomics on an out-of-bounds typed array");
    size_t size = ta_element_size(box->type);
    if (access.offset + size > box->bytes.length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid atomic access index");
    *cell = (ta_atomic_cell){(uint8_t *)(uintptr_t)box->bytes.data + access.offset, size, ta_shared_store(state, box->store) != NULL};
    return true;
}

/* The argument at index, undefined past the call's. */
static ta_binary64 ta_atomic_argument(ta_native_arguments args, uint32_t index)
{
    return index < args.count ? args.values[index] : ta_pack_value(TA_VOID, 0);
}

/* Atomics.wait and waitAsync after their conversions (DoWait, 25.4.3.14). */
typedef struct { ta_atomic_cell cell; uint64_t block; size_t byte; ta_binary64 expected; uint64_t bits; double timeout; } ta_atomic_wait;

static bool ta_atomic_wait_on(ta_tinyscript_executor *state, uint32_t id, const ta_atomic_wait *wait)
{
    const ta_binary64 values[4] = {ta_pack_value(TA_NUMBER, (double)wait->byte), ta_pack_value(TA_NUMBER, (double)wait->cell.size),
        wait->expected, ta_pack_value(TA_NUMBER, wait->timeout)};
    if (id == TA_NATIVE_STATIC_ATOMICS_WAIT)
        return ta_atomics_ask_host(state, &(ta_atomics_request){TA_ATOMICS_WAIT, wait->block, values, 4, ta_pack_value(TA_VOID, 0)});
    /* waitAsync answers at once when the element differs, or for a timeout of 0. */
    bool differs = ta_atomic_load(wait->cell) != wait->bits;
    if (differs || wait->timeout == 0) {
        ta_binary64 value;
        if (!ta_ascii_value(state, ta_text(differs ? "not-equal" : "timed-out"))) return false;
        value = ta_pop_slot(state);
        return ta_atomics_result(state, false, &value) && ta_push_slot(state, value);
    }
    if (!ta_promise_with_settle(state)) return false;
    ta_binary64 settle = ta_pop_slot(state);
    return ta_atomics_ask_host(state, &(ta_atomics_request){TA_ATOMICS_WAITASYNC, wait->block, values, 4, settle});
}

bool ta_atomics_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    uint32_t id = call->id;
    ta_native_arguments args = call->args;
    ta_binary64 first = ta_atomic_argument(args, 0);
    if (id == TA_NATIVE_STATIC_ATOMICS_ISLOCKFREE) {
        double size;
        if (!ta_integer_of(state, first, &size)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, size == 1 || size == 2 || size == 4 || size == 8));
    }
    if (id == TA_NATIVE_STATIC_ATOMICS_PAUSE) {
        /* An iteration count is undefined or an integral Number (25.4.15). */
        uint8_t kind = ta_tag_kind(first.bits);
        if (kind != TA_VOID && (kind != TA_NUMBER || first.number - first.number != 0 ||
                                first.number != ta_round_integral(TA_OP_F64_TRUNC, first.number)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Atomics.pause takes an integral Number");
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    bool waits = id == TA_NATIVE_STATIC_ATOMICS_WAIT || id == TA_NATIVE_STATIC_ATOMICS_WAITASYNC;
    bool waitable = waits || id == TA_NATIVE_STATIC_ATOMICS_NOTIFY;
    const ta_byte_box *box = ta_byte_array_at(state, first);
    if (!box || !ta_atomic_type(box->type, waitable))
        return ta_language_error(state, TA_ERROR_TYPEERROR, waitable ?
            "Atomics.wait, waitAsync and notify operate on an Int32Array or a BigInt64Array" : "Atomics operates on an integer typed array");
    /* A write refuses an immutable buffer before it converts anything (ValidateTypedArray for a write). */
    if (!waitable && id != TA_NATIVE_STATIC_ATOMICS_LOAD && box->immutable) return ta_immutable_error(state);
    uint8_t type = box->type;
    size_t size = ta_element_size(type), view_offset = box->offset;
    /* ValidateTypedArray and ValidateAtomicAccess (25.4.3.2): the length on entry (-1 out of bounds),
     * kept for a retry after a conversion that detached the buffer; then the index by ToIndex. */
    double length = box->detached || box->out_of_bounds ? -1 : (double)(box->bytes.length / size), index;
    if (!ta_replay_snapshot(state, &length)) return false;
    if (length < 0) return box->detached ? ta_detached_error(state) :
        ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform Atomics on an out-of-bounds typed array");
    const ta_tinyscript_shared_block *block = ta_shared_store(state, box->store);
    if (waits && !block) return ta_language_error(state, TA_ERROR_TYPEERROR, "Atomics.wait and waitAsync operate on shared memory");
    if (!ta_index_of(state, ta_atomic_argument(args, 1), &index)) return false;
    if (index >= length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid atomic access index");
    ta_atomic_access access = {first, (size_t)index * size};
    ta_atomic_cell cell = {NULL, size, block != NULL};
    if (id == TA_NATIVE_STATIC_ATOMICS_NOTIFY) {
        ta_binary64 count = ta_atomic_argument(args, 2);
        double wake = ta_binary64_infinity();
        if (ta_tag_kind(count.bits) != TA_VOID && !ta_integer_of(state, count, &wake)) return false;
        if (!block || !(wake > 0)) return ta_push_slot(state, ta_pack_value(TA_NUMBER, 0));
        const ta_binary64 values[2] = {ta_pack_value(TA_NUMBER, (double)(view_offset + access.offset)), ta_pack_value(TA_NUMBER, wake)};
        return ta_atomics_ask_host(state, &(ta_atomics_request){TA_ATOMICS_NOTIFY, block->id, values, 2, ta_pack_value(TA_VOID, 0)});
    }
    if (waits) {
        ta_atomic_operand expected = {ta_atomic_argument(args, 2), 0};
        if (size == 8) {
            if (!ta_atomic_convert(state, cell, &expected) || !ta_push_bigint_bits(state, expected.bits, TA_ELEMENT_BIGINT64)) return false;
            expected.value = ta_pop_slot(state);
        } else {
            double number;
            if (!ta_number_of(state, expected.value, &number)) return false;
            expected.bits = ta_modular(number, 4) & ta_atomic_mask(4);
            expected.value = ta_pack_value(TA_NUMBER, (double)(int32_t)(uint32_t)expected.bits);
        }
        double timeout;
        if (!ta_number_of(state, ta_atomic_argument(args, 3), &timeout)) return false;
        timeout = timeout != timeout ? ta_binary64_infinity() : timeout > 0 ? timeout : 0;
        if (!ta_atomic_cell_of(state, access, &cell)) return false;
        return ta_atomic_wait_on(state, id, &(ta_atomic_wait){cell, block->id, view_offset + access.offset, expected.value, expected.bits, timeout});
    }
    if (id == TA_NATIVE_STATIC_ATOMICS_LOAD)
        return ta_atomic_cell_of(state, access, &cell) && ta_atomic_push(state, ta_atomic_load(cell), type);
    ta_atomic_operand operand = {ta_atomic_argument(args, 2), 0}, replacement = {ta_atomic_argument(args, 3), 0};
    if (!ta_atomic_convert(state, cell, &operand)) return false;
    bool exchange = id == TA_NATIVE_STATIC_ATOMICS_COMPAREEXCHANGE;
    if (exchange && !ta_atomic_convert(state, cell, &replacement)) return false;
    if (!ta_atomic_cell_of(state, access, &cell)) return false;
    if (exchange) {
        uint64_t seen = operand.bits;
        ta_atomic_swap(cell, &seen, replacement.bits);
        return ta_atomic_push(state, seen, type);
    }
    uint64_t old = ta_atomic_modify(cell, id, operand.bits);
    if (id == TA_NATIVE_STATIC_ATOMICS_STORE) return ta_push_slot(state, operand.value);
    return ta_atomic_push(state, old, type);
}

bool ta_atomics_namespace(ta_tinyscript_executor *state, ta_record *global)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    for (uint32_t id = TA_NATIVE_STATIC_ATOMICS_ADD; id <= TA_NATIVE_STATIC_ATOMICS_PAUSE; ++id)
        if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG), name;
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("Atomics")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    ta_new_record_at(state, handle)->builtin_namespace = true;
    if (!ta_ascii_value(state, ta_text("Atomics")) || !ta_property_key(state, ta_pop_slot(state), &name)) return false;
    return ta_hidden_field(state, global, (ta_property_entry){.key = name, .value = ta_pack_value(TA_RECORD, handle)});
}
