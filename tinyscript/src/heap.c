#include "heap.h"

/* IDs past the session's handles name the image heap's objects, which live as long as the module
 * and are never traced: they refer to no session object. */
static void ta_mark_id(ta_heap_trace *trace, double candidate)
{
    if (!(candidate >= 1 && candidate <= trace->heap.count)) return;
    uint32_t id = (uint32_t)candidate;
    if (id != candidate || trace->marked[id - 1] || trace->heap.end[-(ptrdiff_t)id].kind == TA_OBJECT_FREE) return;
    trace->marked[id - 1] = 1;
    trace->live[trace->count++] = id;
}

/* A reference past the program's literals names a literal of code compiled at run time, or of the
 * built-ins' bytecode, which is static and never collected. */
static __attribute__((noinline, cold)) void ta_mark_literal(ta_heap_trace *trace, double reference)
{
    if (!ta_linked_literal_ref(reference)) return;
    ta_heap_literal_range *ranges = trace->heap.literals;
    uint32_t low = 0, high = trace->heap.literal_count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (ranges[middle].base <= reference) low = middle + 1;
        else high = middle;
    }
    if (low && reference - ranges[low - 1].base < ranges[low - 1].length) ranges[low - 1].seen = true;
}

static void ta_mark_typed(ta_heap_trace *trace, uint8_t kind, double scalar)
{
    if (kind == TA_STRING && scalar >= 0) {
        if (trace->heap.literal_count && ta_linked_literal_ref(scalar)) ta_mark_literal(trace, scalar);
    } else if (kind == TA_STRING || kind == TA_FUNCTION) ta_mark_id(trace, -scalar);
    else if (kind == TA_BIGINT || kind == TA_SYMBOL || kind == TA_OBJECT_TAG_TEXT || kind == TA_BOXED_PRIMITIVE_TEXT || kind == TA_ACCESSOR ||
             (ta_object_type(kind) && kind != TA_NATIVE)) ta_mark_id(trace, scalar);
}

static void ta_mark_word(ta_heap_trace *trace, uint64_t bits)
{
    uint8_t kind = ta_tag_kind(bits);
    if (kind != TA_NUMBER) {
        uint32_t payload = (uint32_t)bits;
        double scalar = payload <= INT32_MAX ? (double)payload : (double)payload - 4294967296.0;
        ta_mark_typed(trace, kind, scalar);
    }
}

/* The VM carries both unboxed i32 references and tagged JS values. A raw
 * integer in a live frame lane may conservatively retain a matching slot, and a raw i32 lane the
 * code compiled at run time whose literal it may be (a string lane holds its reference unboxed);
 * a number, whose bits are never that small, retains no code. */
void ta_heap_root(ta_heap_trace *trace, ta_binary64 word)
{
    if (ta_tag_kind(word.bits) == TA_NUMBER) {
        ta_mark_id(trace, word.number < 0 ? -word.number : word.number);
        /* Boxing spans several WASM instructions. A pause after extend_i32_u
         * sees the raw 32-bit handle before its JS tag has been attached. */
        if (word.bits <= UINT32_MAX) {
            uint32_t payload = (uint32_t)word.bits;
            ta_mark_id(trace, payload <= INT32_MAX ? payload : 0u - payload);
            if (trace->heap.literal_count && ta_linked_literal_ref((double)payload)) ta_mark_literal(trace, (double)payload);
        }
    } else ta_mark_word(trace, word.bits);
}

bool ta_heap_begin(ta_heap_trace *trace, ta_heap heap, ta_buffer scratch)
{
    *trace = (ta_heap_trace){.heap = heap, .scratch = {scratch.data, scratch.capacity, 0, NULL}};
    trace->marked = ta_allocate(&trace->scratch, heap.count, 1);
    if (heap.count > scratch.capacity / sizeof *trace->live) return false;
    trace->live = ta_allocate(&trace->scratch, (size_t)heap.count * sizeof *trace->live, _Alignof(uint32_t));
    if (!trace->marked || !trace->live) return false;
    ta_zero(trace->marked, heap.count);
    if (heap.root) ta_mark_id(trace, heap.root->identity);
    return true;
}

void ta_heap_keep_all(ta_heap_trace *trace)
{
    for (uint32_t id = 1; id <= trace->heap.count; ++id) ta_mark_id(trace, id);
}

static void ta_mark_table(ta_heap_trace *trace, const ta_ordered_table *table)
{
    if (!table || (table->dense && !table->mapped)) return;
    for (uint32_t i = 0; i < table->used; ++i) {
        if (!table->dense) {
            const ta_key *key = &table->entries[i].key;
            if (!key->type) continue;
            ta_mark_typed(trace, key->type, key->value);
        }
        if (table == trace->heap.symbols) ta_mark_id(trace, (uint32_t)table->values[i]);
        else if (table->mapped) ta_mark_word(trace, table->values[i]);
    }
}

/* What a branded record holds beyond its properties: a generator's suspended frame, the cache
 * entry of a RegExp made at run time, a Uint8Array's store, a DOMException's name and message. Out of line, so the common record pays one test. */
static __attribute__((noinline)) void ta_trace_brand(ta_heap_trace *trace, const ta_object *object)
{
    /* A Date's time value is a Number; a collection's box traces its primitive as any box does; a
     * TextEncoder and a TextDecoder hold no reference. */
    if (object->value.ordinary.brand == TA_BRAND_DATE || object->value.ordinary.brand == TA_BRAND_COLLECTION ||
        object->value.ordinary.brand == TA_BRAND_TEXTENCODER || object->value.ordinary.brand == TA_BRAND_TEXTDECODER ||
        object->value.ordinary.brand == TA_BRAND_FINALIZATION || object->value.ordinary.brand == TA_BRAND_INTL ||
        object->value.ordinary.brand == TA_BRAND_TEMPORAL || object->value.ordinary.brand == TA_BRAND_DISPOSABLE ||
        object->value.ordinary.brand == TA_BRAND_ASYNC_DISPOSABLE || object->value.ordinary.brand == TA_BRAND_HEADERS ||
        object->value.ordinary.brand == TA_BRAND_ABORTCONTROLLER || object->value.ordinary.brand == TA_BRAND_ABORTSIGNAL ||
        object->value.ordinary.brand == TA_BRAND_PAIRS_ITERATOR || object->value.ordinary.brand == TA_BRAND_REQUEST ||
        object->value.ordinary.brand == TA_BRAND_RESPONSE || object->value.ordinary.brand == TA_BRAND_EVENTTARGET ||
        object->value.ordinary.brand == TA_BRAND_EVENT || object->value.ordinary.brand == TA_BRAND_MESSAGECHANNEL ||
        object->value.ordinary.brand == TA_BRAND_MESSAGEPORT || object->value.ordinary.brand == TA_BRAND_SHADOW_REALM) return;
    if (object->value.ordinary.brand == TA_BRAND_UINT8ARRAY) {
        const ta_byte_box *box = (const ta_byte_box *)object->value.ordinary.record;
        if (box->store) ta_mark_id(trace, box->store);
        if (box->buffer) ta_mark_id(trace, box->buffer);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_DATAVIEW) {
        ta_mark_id(trace, ((const ta_data_view_box *)object->value.ordinary.record)->buffer);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_ARRAYBUFFER) {
        uint32_t store = ((const ta_buffer_box *)object->value.ordinary.record)->store;
        if (store) ta_mark_id(trace, store);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_URL) {
        const ta_url_box *url = (const ta_url_box *)object->value.ordinary.record;
        ta_heap_root(trace, url->href);
        ta_heap_root(trace, url->params);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_URLSEARCHPARAMS) {
        const ta_params_box *params = (const ta_params_box *)object->value.ordinary.record;
        ta_heap_root(trace, params->url);
        ta_heap_root(trace, params->list);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_DOMEXCEPTION) {
        const ta_exception_box *exception = (const ta_exception_box *)object->value.ordinary.record;
        ta_heap_root(trace, exception->name);
        ta_heap_root(trace, exception->message);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_REGEXP) {
        ta_mark_id(trace, object->value.ordinary.regexp & ~TA_REGEXP_RUNTIME);
        return;
    }
    if (object->value.ordinary.brand == TA_BRAND_PROMISE) {
        const ta_promise_record *promise = (const ta_promise_record *)object->value.ordinary.record;
        if (promise->reactions) ta_mark_id(trace, promise->reactions);
        ta_heap_root(trace, promise->result);
        return;
    }
    const ta_generator_record *generator = (const ta_generator_record *)object->value.ordinary.record;
    const ta_async_generator_state *ag = generator->async_state;
    if (ag) {
        ta_mark_word(trace, ag->head_value.bits);
        ta_mark_word(trace, ag->head_promise.bits);
        ta_mark_word(trace, ag->inner.bits);
        if (ag->queue) ta_mark_id(trace, ag->queue);
    }
    const ta_generator_frame *frame = generator->frame;
    if (frame && frame->linked && frame->linked != TA_GENERATOR_BUILTINS) ta_mark_word(trace, ta_pack_value(TA_FUNCTION, frame->linked).bits);
    if (frame) for (uint32_t i = 0; i < frame->local_count + frame->value_count; ++i) ta_heap_root(trace, frame->slots[i]);
}

static void ta_trace_children(ta_heap_trace *trace, const ta_object *object)
{
    switch (object->kind) {
        case TA_OBJECT_BOUND_FUNCTION: {
            const ta_bound_function *f = object->value.bound;
            ta_mark_word(trace, f->target.bits);
            ta_mark_word(trace, f->receiver.bits);
            ta_mark_id(trace, f->properties);
            for (uint32_t i = 0; i < f->count; ++i) ta_mark_word(trace, f->arguments[i].bits);
            break;
        }
        case TA_OBJECT_ACCESSOR:
            ta_mark_word(trace, object->value.accessor.get.bits);
            ta_mark_word(trace, object->value.accessor.set.bits);
            break;
        case TA_OBJECT_PROXY:
            ta_mark_word(trace, object->value.proxy.target.bits);
            ta_mark_word(trace, object->value.proxy.handler.bits);
            break;
        case TA_OBJECT_CELL: ta_mark_word(trace, object->value.cell); break;
        case TA_OBJECT_CLOSURE: {
            const ta_closure *c = object->value.closure;
            if (c->properties) ta_mark_id(trace, c->properties);
            for (uint32_t i = 0; i < c->count; ++i) ta_mark_id(trace, c->cells[i]);
            break;
        }
        case TA_OBJECT_RECORD: {
            const ta_record *r = object->value.ordinary.record;
            if (object->value.ordinary.boxed) ta_mark_word(trace, ((const ta_boxed_record *)r)->primitive.bits);
            if (__builtin_expect(object->value.ordinary.brand >= TA_BRAND_GENERATOR, 0)) ta_trace_brand(trace, object);
            ta_mark_word(trace, r->prototype.bits);
            if (r->field_count == TA_RECORD_SHAPED) {
                if (r->compact.shape->identity <= INT32_MAX) ta_mark_id(trace, r->compact.shape->identity);
                for (uint32_t i = 0; i < r->compact.shape->count; ++i) ta_mark_word(trace, ta_field_value(r, i));
            } else if (r->field_count == TA_RECORD_TABLE) ta_mark_table(trace, r->table);
            else for (uint32_t i = 0; i < r->field_count; ++i) {
                ta_mark_typed(trace, ta_record_pairs(r)[i].key.type, ta_record_pairs(r)[i].key.value);
                ta_mark_word(trace, ta_record_pairs(r)[i].value);
            }
            break;
        }
        case TA_OBJECT_TABLE:
            if (object->value.table->properties) ta_mark_id(trace, object->value.table->properties);
            if (!object->value.table->weak) ta_mark_table(trace, object->value.table);
            break;
        case TA_OBJECT_ARRAY:
            ta_mark_word(trace, object->value.array->prototype.bits);
            if (object->value.array->sparse) ta_mark_table(trace, object->value.array->sparse);
            else for (uint32_t i = 0; i < object->value.array->count; ++i) ta_mark_word(trace, object->value.array->values[i]);
            break;
        case TA_OBJECT_ITERATOR: {
            const ta_iterator *it = object->value.iterator;
            ta_mark_id(trace, it->properties);
            if (it->source == TA_REGEXPSTRING) {
                ta_mark_typed(trace, TA_STRING, it->receiver);
                ta_mark_word(trace, it->index);
            } else ta_mark_typed(trace, it->source, it->receiver);
            ta_mark_word(trace, it->current);
            break;
        }
        case TA_OBJECT_SYMBOL:
            ta_mark_word(trace, object->value.symbol.description);
            ta_mark_id(trace, object->value.symbol.brand);
            break;
        case TA_OBJECT_LAYOUT: {
            const ta_record_shape *shape = object->value.shape;
            if (shape->parent <= INT32_MAX) ta_mark_id(trace, shape->parent);
            /* Its parent holds the keys before its last; a private name is its last key's symbol. */
            if (shape->keys[shape->count - 1].type == TA_SYMBOL) ta_mark_typed(trace, TA_SYMBOL, shape->keys[shape->count - 1].value);
            /* Its keys borrow their text: one from code compiled at run time keeps that code. */
            if (trace->heap.literal_count)
                for (uint32_t i = 0; i < shape->count; ++i)
                    if (shape->keys[i].type == TA_STRING && ta_linked_literal_ref(shape->keys[i].value))
                        ta_mark_literal(trace, shape->keys[i].value);
            break;
        }
        case TA_OBJECT_WEAK_REF: if (object->value.weak_ref.properties) ta_mark_id(trace, object->value.weak_ref.properties); break;
        case TA_OBJECT_FREE: case TA_OBJECT_BIGINT: case TA_OBJECT_STRING: case TA_OBJECT_NAMESPACE: case TA_OBJECT_SHARED: break;
    }
}

/* Sort and deduplicate the ranges before moving anything, so scratch exhaustion leaves the
 * invocation untouched. Payloads lie in the main block's used prefix or in an overflow block. */
static bool ta_plan_holds(const ta_move_plan *plan, uintptr_t at, size_t bytes)
{
    if (at >= plan->begin && at <= plan->end && bytes <= plan->end - at) return true;
    for (uint32_t i = 0; i < plan->block_count; ++i) {
        uintptr_t begin = (uintptr_t)plan->blocks[i].data, end = begin + plan->blocks[i].bytes;
        if (at >= begin && at <= end && bytes <= end - at) return true;
    }
    return false;
}

/* Whether a pointer points into a payload that moves (one past a block's end does not). */
static bool ta_plan_moves(const ta_move_plan *plan, uintptr_t at)
{
    if (at >= plan->moving && at < plan->end) return true;
    for (uint32_t i = 0; i < plan->block_count; ++i) {
        uintptr_t begin = (uintptr_t)plan->blocks[i].data;
        if (at >= begin && at - begin < plan->blocks[i].bytes) return i != plan->pinned_block;
    }
    return false;
}

/* An allocation the collection may move: where it is, its size and alignment, and whether it is a
 * string's buffer. */
typedef struct {
    const void *data;
    size_t bytes;
    unsigned align;
    bool buffer;
} ta_heap_span;

static bool ta_span(ta_move_plan *plan, ta_heap_span span)
{
    if (!span.bytes || !span.data) return true;
    uintptr_t at = (uintptr_t)span.data;
    if (!ta_plan_holds(plan, at, span.bytes) || plan->count == plan->capacity) return false;
    plan->ranges[plan->count++] = (ta_heap_range){at, 0, span.bytes, span.align, span.buffer};
    return true;
}

static bool ta_table_spans(ta_move_plan *p, const ta_ordered_table *t)
{
    size_t n = t->capacity;
    return ta_span(p, (ta_heap_span){.data = t->values, .bytes = n * sizeof *t->values, .align = _Alignof(uint64_t)}) &&
        ta_span(p, (ta_heap_span){.data = t->entries, .bytes = n * sizeof *t->entries, .align = _Alignof(ta_key_entry)}) &&
        ta_span(p, (ta_heap_span){.data = t->buckets, .bytes = n * sizeof *t->buckets, .align = _Alignof(uint32_t)}) &&
        ta_span(p, (ta_heap_span){.data = t->ordinals, .bytes = n * sizeof *t->ordinals, .align = _Alignof(uint64_t)});
}

static bool ta_generator_spans(ta_move_plan *p, const ta_generator_record *generator)
{
    const ta_generator_frame *frame = generator->frame;
    const ta_async_generator_state *ag = generator->async_state;
    return (!ag || ta_span(p, (ta_heap_span){.data = ag, .bytes = sizeof *ag, .align = _Alignof(ta_async_generator_state)})) &&
        (!frame || ta_span(p, (ta_heap_span){.data = frame, .bytes = sizeof *frame + frame->capacity * sizeof *frame->slots, .align = _Alignof(ta_generator_frame)}));
}

static bool ta_object_spans(ta_move_plan *p, const ta_object *obj)
{
    switch (obj->kind) {
        case TA_OBJECT_BIGINT: {
            const ta_bigint *b = obj->value.bigint;
            return ta_span(p, (ta_heap_span){.data = b, .bytes = sizeof *b + b->count * sizeof *b->limbs, .align = _Alignof(ta_bigint)});
        }
        case TA_OBJECT_STRING: {
            if (obj->flags & TA_OBJECT_FLAT)
                return ta_span(p, (ta_heap_span){.data = obj->value.string.data, .bytes = obj->value.string.length, .align = 1});
            /* Only the bytes written move: the room past them was for appending, and the collection
             * gives it back (ta_heap_apply leaves the buffer's capacity at its length). */
            const ta_buffer *b = obj->value.string.storage;
            return ta_span(p, (ta_heap_span){.data = b, .bytes = sizeof *b, .align = _Alignof(ta_buffer), .buffer = true}) && ta_span(p, (ta_heap_span){.data = b->data, .bytes = b->length, .align = 1});
        }
        case TA_OBJECT_LAYOUT: {
            const ta_record_shape *shape = obj->value.shape;
            return ta_span(p, (ta_heap_span){.data = shape, .bytes = sizeof *shape + shape->count * sizeof *shape->keys, .align = _Alignof(ta_record_shape)});
        }
        case TA_OBJECT_RECORD: return ta_span(p, (ta_heap_span){.data = obj->value.ordinary.record, .bytes = ta_record_size(obj), .align = obj->value.ordinary.boxed ? _Alignof(ta_boxed_record) :
                obj->value.ordinary.brand == TA_BRAND_GENERATOR ? _Alignof(ta_generator_record) : _Alignof(ta_record)}) &&
            (obj->value.ordinary.brand != TA_BRAND_GENERATOR || ta_generator_spans(p, (const ta_generator_record *)obj->value.ordinary.record)) &&
            (obj->value.ordinary.record->field_count != TA_RECORD_TABLE ||
             (ta_span(p, (ta_heap_span){.data = obj->value.ordinary.record->table, .bytes = sizeof(ta_ordered_table), .align = _Alignof(ta_ordered_table)}) &&
              ta_table_spans(p, obj->value.ordinary.record->table))) &&
            (obj->value.ordinary.record->field_count != TA_INLINE_FIELDS ||
             ta_span(p, (ta_heap_span){.data = obj->value.ordinary.record->pairs, .bytes = TA_INLINE_FIELDS * sizeof(ta_map_pair), .align = _Alignof(ta_map_pair)})) &&
            (obj->value.ordinary.record->field_count != TA_RECORD_SHAPED ||
             obj->value.ordinary.record->compact.shape->count <= TA_SHAPE_INLINE ||
             ta_span(p, (ta_heap_span){.data = obj->value.ordinary.record->compact.overflow, .bytes = ta_overflow_capacity(obj->value.ordinary.record->compact.shape->count) * sizeof(uint64_t), .align = _Alignof(uint64_t)}));
        case TA_OBJECT_ARRAY: return ta_span(p, (ta_heap_span){.data = obj->value.array, .bytes = sizeof(ta_array), .align = _Alignof(ta_array)}) &&
            ta_span(p, (ta_heap_span){.data = obj->value.array->values, .bytes = obj->value.array->capacity * sizeof(uint64_t), .align = _Alignof(uint64_t)}) &&
            (!obj->value.array->sparse ||
             (ta_span(p, (ta_heap_span){.data = obj->value.array->sparse, .bytes = sizeof(ta_ordered_table), .align = _Alignof(ta_ordered_table)}) &&
              ta_table_spans(p, obj->value.array->sparse)));
        case TA_OBJECT_TABLE: return ta_span(p, (ta_heap_span){.data = obj->value.table, .bytes = sizeof(ta_ordered_table), .align = _Alignof(ta_ordered_table)}) &&
            ta_table_spans(p, obj->value.table);
        case TA_OBJECT_BOUND_FUNCTION: {
            const ta_bound_function *f = obj->value.bound;
            return ta_span(p, (ta_heap_span){.data = f, .bytes = sizeof *f + f->count * sizeof *f->arguments, .align = _Alignof(ta_bound_function)});
        }
        case TA_OBJECT_CLOSURE: {
            const ta_closure *c = obj->value.closure;
            return ta_span(p, (ta_heap_span){.data = c, .bytes = sizeof *c + c->capacity * sizeof *c->cells, .align = _Alignof(ta_closure)});
        }
        case TA_OBJECT_ITERATOR: return ta_span(p, (ta_heap_span){.data = obj->value.iterator, .bytes = sizeof(ta_iterator), .align = _Alignof(ta_iterator)});
        case TA_OBJECT_SYMBOL: case TA_OBJECT_ACCESSOR: case TA_OBJECT_CELL: case TA_OBJECT_WEAK_REF: case TA_OBJECT_FREE:
        case TA_OBJECT_NAMESPACE: case TA_OBJECT_PROXY: case TA_OBJECT_SHARED: return true;
    }
    return false;
}

static void ta_sift_range(ta_heap_range *ranges, size_t count, size_t root)
{
    ta_heap_range value = ranges[root];
    while (root < count / 2) {
        size_t child = root * 2 + 1;
        if (child + 1 < count && ranges[child].old < ranges[child + 1].old) ++child;
        if (value.old >= ranges[child].old) break;
        ranges[root] = ranges[child];
        root = child;
    }
    ranges[root] = value;
}

/* Destinations are laid out from the main block's start. In place, no payload may move up. */
static bool ta_finish_plan(ta_move_plan *p, size_t *used, bool in_place)
{
    for (size_t i = p->count / 2; i > 0; --i) ta_sift_range(p->ranges, p->count, i - 1);
    for (size_t i = p->count; i > 1; --i) {
        ta_heap_range swap = p->ranges[0];
        p->ranges[0] = p->ranges[i - 1];
        p->ranges[i - 1] = swap;
        ta_sift_range(p->ranges, i - 1, 0);
    }
    uintptr_t next = p->begin;
    size_t unique = 0;
    for (size_t i = 0; i < p->count; ++i) {
        ta_heap_range range = p->ranges[i];
        if (unique && range.old == p->ranges[unique - 1].old) continue;
        if (unique && range.old < p->ranges[unique - 1].old + p->ranges[unique - 1].bytes) return false;
        range.dest = next + ((0u - next) & (range.align - 1u));
        if (in_place && range.dest > range.old) return false;
        next = range.dest + range.bytes;
        p->ranges[unique++] = range;
    }
    p->count = unique;
    *used = next - p->begin;
    return true;
}

/* Static image strings keep their addresses. A table key can also point
 * inside a managed string backing buffer or BigInt's limbs. */
static void *ta_moved(const ta_move_plan *p, const void *ptr)
{
    uintptr_t at = (uintptr_t)ptr;
    if (!ta_plan_moves(p, at)) return (void *)ptr;
    size_t lo = 0, hi = p->count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const ta_heap_range *r = &p->ranges[mid];
        if (at < r->old) hi = mid;
        else if (at - r->old >= r->bytes) lo = mid + 1;
        else return (void *)(r->dest - p->begin + p->base + (at - r->old));
    }
    return NULL;
}

static void ta_fix_table(const ta_move_plan *p, ta_ordered_table *t)
{
    t->values = ta_moved(p, t->values);
    t->entries = ta_moved(p, t->entries);
    t->buckets = ta_moved(p, t->buckets);
    t->ordinals = ta_moved(p, t->ordinals);
    if (!t->dense) for (uint32_t i = 0; i < t->used; ++i) {
        ta_key *key = &t->entries[i].key;
        if (key->type && key->tail.length) key->tail.data = ta_moved(p, key->tail.data);
    }
}

static void ta_fix_object(const ta_move_plan *p, ta_object *o)
{
    switch (o->kind) {
        case TA_OBJECT_BIGINT: o->value.bigint = ta_moved(p, o->value.bigint); break;
        case TA_OBJECT_STRING:
            if (o->flags & TA_OBJECT_FLAT) o->value.string.data = ta_moved(p, o->value.string.data);
            else o->value.string.storage = ta_moved(p, o->value.string.storage);
            break;
        case TA_OBJECT_BOUND_FUNCTION: o->value.bound = ta_moved(p, o->value.bound); break;
        case TA_OBJECT_CLOSURE: o->value.closure = ta_moved(p, o->value.closure); break;
        case TA_OBJECT_ITERATOR: o->value.iterator = ta_moved(p, o->value.iterator); break;
        case TA_OBJECT_ARRAY:
            o->value.array = ta_moved(p, o->value.array);
            o->value.array->values = ta_moved(p, o->value.array->values);
            if (o->value.array->sparse) {
                o->value.array->sparse = ta_moved(p, o->value.array->sparse);
                ta_fix_table(p, o->value.array->sparse);
            }
            break;
        case TA_OBJECT_TABLE:
            o->value.table = ta_moved(p, o->value.table);
            ta_fix_table(p, o->value.table);
            break;
        case TA_OBJECT_LAYOUT: o->value.shape = ta_moved(p, o->value.shape); break;
        case TA_OBJECT_RECORD:
            o->value.ordinary.record = ta_moved(p, o->value.ordinary.record);
            if (o->value.ordinary.brand == TA_BRAND_GENERATOR) {
                ta_generator_record *generator = (ta_generator_record *)o->value.ordinary.record;
                if (generator->frame) generator->frame = ta_moved(p, generator->frame);
                if (generator->async_state) generator->async_state = ta_moved(p, generator->async_state);
            }
            if (o->value.ordinary.record->indices == TA_INDICES_STRING) {
                ta_string_box *string = (ta_string_box *)o->value.ordinary.record;
                string->units.data = ta_moved(p, string->units.data);
            } else if (ta_typed_indices(o->value.ordinary.record)) {
                ta_byte_box *bytes = (ta_byte_box *)o->value.ordinary.record;
                if (bytes->bytes.length) bytes->bytes.data = ta_moved(p, bytes->bytes.data); /* Inside its store. */
            }
            if (o->value.ordinary.record->field_count == TA_RECORD_SHAPED) {
                ta_record *record = o->value.ordinary.record;
                record->compact.shape = ta_moved(p, record->compact.shape);
                if (record->compact.shape->count > TA_SHAPE_INLINE)
                    record->compact.overflow = ta_moved(p, record->compact.overflow);
            } else if (o->value.ordinary.record->field_count == TA_RECORD_TABLE) {
                ta_record *record = o->value.ordinary.record;
                record->table = ta_moved(p, record->table);
                ta_fix_table(p, record->table);
            } else {
                if (o->value.ordinary.record->field_count == TA_INLINE_FIELDS)
                    o->value.ordinary.record->pairs = ta_moved(p, o->value.ordinary.record->pairs);
                for (uint32_t i = 0; i < o->value.ordinary.record->field_count; ++i) {
                ta_key *key = &ta_record_pairs(o->value.ordinary.record)[i].key;
                if (key->tail.length) key->tail.data = ta_moved(p, key->tail.data);
            }
            }
            break;
        case TA_OBJECT_SYMBOL: case TA_OBJECT_CELL: case TA_OBJECT_ACCESSOR: case TA_OBJECT_WEAK_REF: case TA_OBJECT_FREE:
        case TA_OBJECT_NAMESPACE: case TA_OBJECT_PROXY: case TA_OBJECT_SHARED: break;
    }
}

typedef struct ta_ephemeron {
    struct ta_ephemeron *next;
    uint64_t value;
} ta_ephemeron;

/* Discover each live weak map once. A value whose key has not yet been
 * marked waits on that key. The regular mark queue drains these waiting
 * values, including chains through other weak maps, without rescanning. */
static bool ta_trace_reachable(ta_heap_trace *trace)
{
    ta_ephemeron **pending = NULL;
    size_t before = trace->scratch.used;
    for (uint32_t i = 0; i < trace->count; ++i) {
        uint32_t id = trace->live[i];
        if (pending) {
            for (const ta_ephemeron *e = pending[id - 1]; e; e = e->next) ta_mark_word(trace, e->value);
        }
        const ta_object *object = trace->heap.end - id;
        ta_trace_children(trace, object);
        if (object->kind != TA_OBJECT_TABLE) continue;
        const ta_ordered_table *table = object->value.table;
        if (!table->weak || !table->mapped) continue;
        for (uint32_t j = 0; j < table->used; ++j) {
            const ta_key *key = &table->entries[j].key;
            if (!key->type) continue;
            uint32_t owner = ta_weak_id(key->type, (int32_t)key->value);
            uint64_t value = table->values[j];
            if (!owner || owner > trace->heap.count || trace->marked[owner - 1]) ta_mark_word(trace, value);
            else if (ta_tag_kind(value) != TA_NUMBER) {
                if (!pending) {
                    if (trace->heap.count > trace->scratch.capacity / sizeof *pending) return false;
                    size_t bytes = trace->heap.count * sizeof *pending;
                    pending = ta_allocate(&trace->scratch, bytes, _Alignof(ta_ephemeron *));
                    if (!pending) return false;
                    ta_zero(pending, bytes);
                }
                ta_ephemeron *e = ta_allocate(&trace->scratch, sizeof *e, _Alignof(ta_ephemeron));
                if (!e) return false;
                *e = (ta_ephemeron){pending[owner - 1], value};
                pending[owner - 1] = e;
            }
        }
    }
    trace->scratch.used = before;
    return true;
}

/* This runs only after every allocation and relocation has been validated.
 * Dead keys must disappear before their handle slots can be reused. */
static void ta_sweep_weak(const ta_heap_trace *trace, ta_ordered_table *table)
{
    for (uint32_t i = 0; i < table->used; ++i) {
        const ta_key *key = &table->entries[i].key;
        if (!key->type) continue;
        uint32_t id = ta_weak_id(key->type, (int32_t)key->value);
        if (id && id <= trace->heap.count && !trace->marked[id - 1]) ta_set_delete(table, key);
    }
}

static bool ta_heap_build_ranges(ta_heap_trace *trace)
{
    ta_heap *heap = &trace->heap;
    ta_move_plan p = {.begin = (uintptr_t)heap->payload.data, .end = (uintptr_t)(heap->payload.data + heap->payload.used),
        .blocks = heap->overflow, .block_count = heap->overflow_count, .base = (uintptr_t)heap->payload.data};
    p.ranges = ta_allocate(&trace->scratch, 0, _Alignof(ta_heap_range));
    if (!p.ranges) return false;
    p.capacity = (trace->scratch.capacity - trace->scratch.used) / sizeof *p.ranges;
    if (heap->symbols && (!ta_span(&p, (ta_heap_span){.data = heap->symbols, .bytes = sizeof *heap->symbols, .align = _Alignof(ta_ordered_table)}) ||
        !ta_table_spans(&p, heap->symbols))) return false;
    for (uint32_t i = 0; i < trace->count; ++i)
        if (!ta_object_spans(&p, &heap->end[-(ptrdiff_t)trace->live[i]])) return false;
    p.moving = p.begin;
    p.pinned_block = UINT32_MAX;
    if (!ta_finish_plan(&p, &trace->live_bytes, heap->overflow_count == 0)) return false;
    trace->pinned_live = 0;
    uintptr_t pinned = (uintptr_t)heap->pinned.data;
    if (heap->pinned.bytes)
        for (size_t i = 0; i < p.count; ++i)
            if (p.ranges[i].old - pinned < heap->pinned.bytes) trace->pinned_live += p.ranges[i].bytes;
    trace->plan = p;
    trace->linear = false;
    return true;
}

bool ta_heap_plan(ta_heap_trace *trace)
{
    ta_heap *heap = &trace->heap;
    ta_mark_table(trace, heap->symbols);
    if (!ta_trace_reachable(trace)) return false;
    uint32_t high = heap->count;
    while (high && !trace->marked[high - 1]) --high;
    trace->live_high = high;
    return ta_heap_build_ranges(trace);
}

typedef struct {
    size_t bytes;
    unsigned align;
} ta_copy_span;

static inline size_t ta_align_size(size_t used, ta_copy_span span)
{
    if (!span.bytes) return used;
    size_t aligned = (used + span.align - 1u) & ~(size_t)(span.align - 1u);
    return aligned + span.bytes;
}

static size_t ta_table_bound(size_t used, const ta_ordered_table *table)
{
    size_t n = table->capacity;
    if (table->values) used = ta_align_size(used, (ta_copy_span){n * sizeof *table->values, _Alignof(uint64_t)});
    if (table->entries) used = ta_align_size(used, (ta_copy_span){n * sizeof *table->entries, _Alignof(ta_key_entry)});
    if (table->buckets) used = ta_align_size(used, (ta_copy_span){n * sizeof *table->buckets, _Alignof(uint32_t)});
    if (table->ordinals) used = ta_align_size(used, (ta_copy_span){n * sizeof *table->ordinals, _Alignof(uint64_t)});
    return used;
}

static size_t ta_object_bound(size_t used, const ta_object *obj)
{
    switch (obj->kind) {
        case TA_OBJECT_BIGINT: {
            const ta_bigint *b = obj->value.bigint;
            return ta_align_size(used, (ta_copy_span){sizeof *b + b->count * sizeof *b->limbs, _Alignof(ta_bigint)});
        }
        case TA_OBJECT_STRING:
            /* Linear GC flattens every string into unshared bytes without a ta_buffer wrapper. */
            return ta_align_size(used, (ta_copy_span){obj->value.string.length, 1});
        case TA_OBJECT_LAYOUT: {
            const ta_record_shape *shape = obj->value.shape;
            return ta_align_size(used, (ta_copy_span){sizeof *shape + shape->count * sizeof *shape->keys, _Alignof(ta_record_shape)});
        }
        case TA_OBJECT_RECORD: {
            unsigned align = obj->value.ordinary.boxed ? _Alignof(ta_boxed_record) :
                obj->value.ordinary.brand == TA_BRAND_GENERATOR ? _Alignof(ta_generator_record) : _Alignof(ta_record);
            used = ta_align_size(used, (ta_copy_span){ta_record_size(obj), align});
            const ta_record *rec = obj->value.ordinary.record;
            if (obj->value.ordinary.brand == TA_BRAND_GENERATOR) {
                const ta_generator_record *gen = (const ta_generator_record *)rec;
                if (gen->async_state) used = ta_align_size(used, (ta_copy_span){sizeof *gen->async_state, _Alignof(ta_async_generator_state)});
                if (gen->frame) used = ta_align_size(used, (ta_copy_span){sizeof *gen->frame + gen->frame->capacity * sizeof *gen->frame->slots, _Alignof(ta_generator_frame)});
            }
            if (rec->field_count == TA_RECORD_TABLE) {
                used = ta_align_size(used, (ta_copy_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
                used = ta_table_bound(used, rec->table);
            } else if (rec->field_count == TA_INLINE_FIELDS)
                used = ta_align_size(used, (ta_copy_span){TA_INLINE_FIELDS * sizeof(ta_map_pair), _Alignof(ta_map_pair)});
            else if (rec->field_count == TA_RECORD_SHAPED && rec->compact.shape->count > TA_SHAPE_INLINE)
                used = ta_align_size(used, (ta_copy_span){ta_overflow_capacity(rec->compact.shape->count) * sizeof(uint64_t), _Alignof(uint64_t)});
            return used;
        }
        case TA_OBJECT_ARRAY:
            used = ta_align_size(used, (ta_copy_span){sizeof(ta_array), _Alignof(ta_array)});
            if (obj->value.array->values) used = ta_align_size(used, (ta_copy_span){obj->value.array->capacity * sizeof(uint64_t), _Alignof(uint64_t)});
            if (!obj->value.array->sparse) return used;
            used = ta_align_size(used, (ta_copy_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
            return ta_table_bound(used, obj->value.array->sparse);
        case TA_OBJECT_TABLE:
            used = ta_align_size(used, (ta_copy_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
            return ta_table_bound(used, obj->value.table);
        case TA_OBJECT_BOUND_FUNCTION: {
            const ta_bound_function *f = obj->value.bound;
            return ta_align_size(used, (ta_copy_span){sizeof *f + f->count * sizeof *f->arguments, _Alignof(ta_bound_function)});
        }
        case TA_OBJECT_CLOSURE: {
            const ta_closure *c = obj->value.closure;
            return ta_align_size(used, (ta_copy_span){sizeof *c + c->capacity * sizeof *c->cells, _Alignof(ta_closure)});
        }
        case TA_OBJECT_ITERATOR:
            return ta_align_size(used, (ta_copy_span){sizeof(ta_iterator), _Alignof(ta_iterator)});
        case TA_OBJECT_SYMBOL: case TA_OBJECT_ACCESSOR: case TA_OBJECT_CELL: case TA_OBJECT_WEAK_REF: case TA_OBJECT_FREE:
        case TA_OBJECT_NAMESPACE: case TA_OBJECT_PROXY: case TA_OBJECT_SHARED: return used;
    }
    return used;
}

/* Where an object's payload starts: the allocation that places it in a block. */
static const void *ta_object_payload(const ta_object *obj)
{
    switch (obj->kind) {
        case TA_OBJECT_BIGINT: return obj->value.bigint;
        case TA_OBJECT_STRING: return (obj->flags & TA_OBJECT_FLAT) ? (const void *)obj->value.string.data : (const void *)obj->value.string.storage;
        case TA_OBJECT_LAYOUT: return obj->value.shape;
        case TA_OBJECT_RECORD: return obj->value.ordinary.record;
        case TA_OBJECT_ARRAY: return obj->value.array;
        case TA_OBJECT_TABLE: return obj->value.table;
        case TA_OBJECT_BOUND_FUNCTION: return obj->value.bound;
        case TA_OBJECT_CLOSURE: return obj->value.closure;
        case TA_OBJECT_ITERATOR: return obj->value.iterator;
        case TA_OBJECT_SYMBOL: case TA_OBJECT_ACCESSOR: case TA_OBJECT_CELL: case TA_OBJECT_WEAK_REF: case TA_OBJECT_FREE:
        case TA_OBJECT_NAMESPACE: case TA_OBJECT_PROXY: case TA_OBJECT_SHARED: return NULL;
    }
    return NULL;
}

bool ta_heap_plan_linear(ta_heap_trace *trace)
{
    ta_heap *heap = &trace->heap;
    ta_mark_table(trace, heap->symbols);
    if (!ta_trace_reachable(trace)) return false;
    uintptr_t pinned = (uintptr_t)heap->pinned.data;
    size_t used = 0, pinned_live = 0;
    if (heap->symbols) {
        used = ta_align_size(used, (ta_copy_span){sizeof *heap->symbols, _Alignof(ta_ordered_table)});
        used = ta_table_bound(used, heap->symbols);
        if ((uintptr_t)heap->symbols - pinned < heap->pinned.bytes) pinned_live = used;
    }
    for (uint32_t i = 0; i < trace->count; ++i) {
        const ta_object *object = &heap->end[-(ptrdiff_t)trace->live[i]];
        size_t before = used;
        used = ta_object_bound(used, object);
        /* An object whose payload starts in the pinned block counts there whole: an estimate within
         * the alignment of its parts, which only decides whether a park's collection is young. */
        if ((uintptr_t)ta_object_payload(object) - pinned < heap->pinned.bytes) pinned_live += used - before;
    }
    uint32_t high = heap->count;
    while (high && !trace->marked[high - 1]) --high;
    trace->live_bytes = used;
    trace->live_high = high;
    trace->pinned_live = pinned_live;
    trace->linear = true;
    return true;
}

typedef struct {
    uint8_t *write;
    uint8_t *target;
    size_t used;
} ta_copy_cursor;

typedef struct {
    void *write;
    void *target;
} ta_copy_slot;

static inline ta_copy_slot ta_copy_bump(ta_copy_cursor *cursor, const void *source, ta_copy_span span)
{
    if (!span.bytes || !source) return (ta_copy_slot){NULL, NULL};
    size_t aligned = (cursor->used + span.align - 1u) & ~(size_t)(span.align - 1u);
    void *write = cursor->write + aligned;
    ta_copy(write, source, span.bytes);
    cursor->used = aligned + span.bytes;
    return (ta_copy_slot){write, cursor->target + aligned};
}

static void ta_copy_table_buffers(ta_copy_cursor *cursor, ta_ordered_table *table)
{
    size_t n = table->capacity;
    if (table->values) table->values = ta_copy_bump(cursor, table->values, (ta_copy_span){n * sizeof *table->values, _Alignof(uint64_t)}).target;
    if (table->entries) table->entries = ta_copy_bump(cursor, table->entries, (ta_copy_span){n * sizeof *table->entries, _Alignof(ta_key_entry)}).target;
    if (table->buckets) table->buckets = ta_copy_bump(cursor, table->buckets, (ta_copy_span){n * sizeof *table->buckets, _Alignof(uint32_t)}).target;
    if (table->ordinals) table->ordinals = ta_copy_bump(cursor, table->ordinals, (ta_copy_span){n * sizeof *table->ordinals, _Alignof(uint64_t)}).target;
}

static void ta_copy_live_object(ta_copy_cursor *cursor, ta_object *o)
{
    switch (o->kind) {
        case TA_OBJECT_BIGINT: {
            const ta_bigint *b = o->value.bigint;
            o->value.bigint = ta_copy_bump(cursor, b, (ta_copy_span){sizeof *b + b->count * sizeof *b->limbs, _Alignof(ta_bigint)}).target;
            break;
        }
        case TA_OBJECT_STRING: {
            /* Flatten to unshared bytes (never sharing flat data pointers across handles, so any
             * later range-planned collection never sees overlapping spans). */
            uint32_t length = o->value.string.length;
            const uint8_t *old_data = ta_string_bytes(o);
            o->value.string.data = length
                ? ta_copy_bump(cursor, old_data, (ta_copy_span){length, 1}).target
                : cursor->target + cursor->used;
            o->flags |= TA_OBJECT_FLAT;
            break;
        }
        case TA_OBJECT_LAYOUT: {
            const ta_record_shape *shape = o->value.shape;
            o->value.shape = ta_copy_bump(cursor, shape, (ta_copy_span){sizeof *shape + shape->count * sizeof *shape->keys, _Alignof(ta_record_shape)}).target;
            break;
        }
        case TA_OBJECT_BOUND_FUNCTION: {
            const ta_bound_function *f = o->value.bound;
            o->value.bound = ta_copy_bump(cursor, f, (ta_copy_span){sizeof *f + f->count * sizeof *f->arguments, _Alignof(ta_bound_function)}).target;
            break;
        }
        case TA_OBJECT_CLOSURE: {
            const ta_closure *c = o->value.closure;
            o->value.closure = ta_copy_bump(cursor, c, (ta_copy_span){sizeof *c + c->capacity * sizeof *c->cells, _Alignof(ta_closure)}).target;
            break;
        }
        case TA_OBJECT_ITERATOR:
            o->value.iterator = ta_copy_bump(cursor, o->value.iterator, (ta_copy_span){sizeof(ta_iterator), _Alignof(ta_iterator)}).target;
            break;
        case TA_OBJECT_ARRAY: {
            ta_copy_slot slot = ta_copy_bump(cursor, o->value.array, (ta_copy_span){sizeof(ta_array), _Alignof(ta_array)});
            o->value.array = slot.target;
            ta_array *array = slot.write;
            if (array->values)
                array->values = ta_copy_bump(cursor, array->values, (ta_copy_span){array->capacity * sizeof(uint64_t), _Alignof(uint64_t)}).target;
            if (array->sparse) {
                ta_copy_slot table = ta_copy_bump(cursor, array->sparse, (ta_copy_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
                array->sparse = table.target;
                ta_copy_table_buffers(cursor, table.write);
            }
            break;
        }
        case TA_OBJECT_TABLE: {
            ta_copy_slot slot = ta_copy_bump(cursor, o->value.table, (ta_copy_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
            o->value.table = slot.target;
            ta_copy_table_buffers(cursor, slot.write);
            break;
        }
        case TA_OBJECT_RECORD: {
            ta_record *old_record = o->value.ordinary.record;
            unsigned align = o->value.ordinary.boxed ? _Alignof(ta_boxed_record) :
                o->value.ordinary.brand == TA_BRAND_GENERATOR ? _Alignof(ta_generator_record) : _Alignof(ta_record);
            ta_copy_slot slot = ta_copy_bump(cursor, old_record, (ta_copy_span){ta_record_size(o), align});
            ta_record *staged = slot.write;
            o->value.ordinary.record = slot.target;
            if (o->value.ordinary.brand == TA_BRAND_GENERATOR) {
                ta_generator_record *gen = (ta_generator_record *)staged;
                if (gen->async_state)
                    gen->async_state = ta_copy_bump(cursor, gen->async_state, (ta_copy_span){sizeof *gen->async_state, _Alignof(ta_async_generator_state)}).target;
                if (gen->frame)
                    gen->frame = ta_copy_bump(cursor, gen->frame, (ta_copy_span){sizeof *gen->frame + gen->frame->capacity * sizeof *gen->frame->slots, _Alignof(ta_generator_frame)}).target;
            }
            if (staged->indices == TA_INDICES_STRING) {
                const ta_string_box *old_box = (const ta_string_box *)old_record;
                ta_string_box *staged_box = (ta_string_box *)staged;
                ta_string_box *target_box = (ta_string_box *)slot.target;
                if (old_box->units.data == old_box->immediate) staged_box->units.data = target_box->immediate;
            }
            if (staged->field_count == TA_RECORD_TABLE) {
                ta_copy_slot table = ta_copy_bump(cursor, staged->table, (ta_copy_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
                staged->table = table.target;
                ta_copy_table_buffers(cursor, table.write);
            } else if (staged->field_count == TA_INLINE_FIELDS)
                staged->pairs = ta_copy_bump(cursor, staged->pairs, (ta_copy_span){TA_INLINE_FIELDS * sizeof(ta_map_pair), _Alignof(ta_map_pair)}).target;
            else if (staged->field_count == TA_RECORD_SHAPED && staged->compact.shape->count > TA_SHAPE_INLINE)
                staged->compact.overflow = ta_copy_bump(cursor, staged->compact.overflow,
                    (ta_copy_span){ta_overflow_capacity(staged->compact.shape->count) * sizeof(uint64_t), _Alignof(uint64_t)}).target;
            break;
        }
        case TA_OBJECT_SYMBOL: case TA_OBJECT_ACCESSOR: case TA_OBJECT_CELL: case TA_OBJECT_WEAK_REF: case TA_OBJECT_FREE:
        case TA_OBJECT_NAMESPACE: case TA_OBJECT_PROXY: case TA_OBJECT_SHARED: break;
    }
}

typedef struct {
    const ta_heap *heap;
    ptrdiff_t bias;
} ta_relocate_state;

static inline void *ta_staged_ptr(const ta_relocate_state *state, const void *target)
{
    return (void *)((uint8_t *)(uintptr_t)target + state->bias);
}

static inline const uint8_t *ta_relocated_string_data(const ta_relocate_state *state, uint32_t id)
{
    const ta_object *entry = state->heap->end - id;
    if (entry->kind != TA_OBJECT_STRING) return NULL;
    if (entry->flags & TA_OBJECT_FLAT) return entry->value.string.data;
    return ((const ta_buffer *)ta_staged_ptr(state, entry->value.string.storage))->data;
}

static inline void ta_relocate_key(const ta_relocate_state *state, ta_key *key)
{
    if (!key->type || !key->tail.length) return;
    if (key->type == TA_STRING && key->value < 0 && -key->value <= (double)state->heap->count) {
        const uint8_t *data = ta_relocated_string_data(state, (uint32_t)(-(int32_t)key->value));
        if (data) key->tail.data = data;
    } else if (key->type == TA_BIGINT && key->value >= 1 && key->value <= (double)state->heap->count) {
        const ta_object *entry = state->heap->end - (uint32_t)key->value;
        if (entry->kind == TA_OBJECT_BIGINT)
            key->tail.data = (const uint8_t *)entry->value.bigint + offsetof(ta_bigint, limbs);
    }
}

static void ta_relocate_table(const ta_relocate_state *state, ta_ordered_table *table)
{
    if (table->dense || !table->entries) return;
    ta_key_entry *entries = ta_staged_ptr(state, table->entries);
    for (uint32_t i = 0; i < table->used; ++i) ta_relocate_key(state, &entries[i].key);
}

static void ta_relocate_object(const ta_relocate_state *state, ta_object *o)
{
    const ta_heap *heap = state->heap;
    switch (o->kind) {
        case TA_OBJECT_ARRAY:
        {
            const ta_array *array = ta_staged_ptr(state, o->value.array);
            if (array->sparse) ta_relocate_table(state, ta_staged_ptr(state, array->sparse));
            break;
        }
        case TA_OBJECT_TABLE:
            ta_relocate_table(state, ta_staged_ptr(state, o->value.table));
            break;
        case TA_OBJECT_RECORD: {
            ta_record *record = ta_staged_ptr(state, o->value.ordinary.record);
            if (record->indices == TA_INDICES_STRING) {
                ta_string_box *box = (ta_string_box *)record;
                const ta_string_box *target_box = (const ta_string_box *)o->value.ordinary.record;
                if (box->units.data != target_box->immediate && ta_tag_kind(box->boxed.primitive.bits) == TA_STRING) {
                    int32_t ref = (int32_t)(uint32_t)box->boxed.primitive.bits;
                    if (ref < 0 && 0u - (uint32_t)ref <= heap->count) {
                        const uint8_t *data = ta_relocated_string_data(state, 0u - (uint32_t)ref);
                        if (data) box->units.data = data;
                    }
                }
            } else if (ta_typed_indices(record)) {
                ta_byte_box *bytes = (ta_byte_box *)record;
                if (bytes->bytes.length && bytes->store && bytes->store <= heap->count) {
                    const uint8_t *data = ta_relocated_string_data(state, bytes->store);
                    if (data) bytes->bytes.data = data + bytes->offset;
                }
            }
            if (record->field_count == TA_RECORD_SHAPED) {
                uint32_t shape_id = record->compact.shape->identity;
                if (shape_id && shape_id <= heap->count)
                    record->compact.shape = heap->end[-(ptrdiff_t)shape_id].value.shape;
            } else if (record->field_count == TA_RECORD_TABLE) ta_relocate_table(state, ta_staged_ptr(state, record->table));
            else if (record->field_count == 1) ta_relocate_key(state, &record->pair.key);
            else if (record->field_count == TA_INLINE_FIELDS) {
                ta_map_pair *pairs = ta_staged_ptr(state, record->pairs);
                for (uint32_t i = 0; i < TA_INLINE_FIELDS; ++i) ta_relocate_key(state, &pairs[i].key);
            }
            break;
        }
        default: break;
    }
}

/* Gives each dead TA_OBJECT_SHARED handle's block back to the host, over every handle the heap had
 * (those above live_high too, which the sweep cuts off), before the sweep overwrites them. Reads
 * only handle slots, which never move. A heap that never held shared memory pays one test. */
static void ta_release_dead_shared(const ta_heap_trace *trace)
{
    const ta_tinyscript_shared_memory *shared = trace->heap.shared;
    if (__builtin_expect(!shared, 1)) return;
    for (uint32_t i = trace->heap.count; i > 0; --i) {
        const ta_object *o = trace->heap.end - i;
        if (o->kind == TA_OBJECT_SHARED && !trace->marked[i - 1]) shared->release(shared->context, o->value.shared);
    }
}

static bool ta_heap_copy_out(ta_heap_trace *trace, uint8_t *write, uint8_t *target)
{
    ta_heap *heap = &trace->heap;
    for (uint32_t i = 0; i < trace->count; ++i) {
        ta_object *object = heap->end - trace->live[i];
        if (object->kind == TA_OBJECT_TABLE && object->value.table->weak) ta_sweep_weak(trace, object->value.table);
        if (object->kind == TA_OBJECT_WEAK_REF) {
            uint64_t target_bits = object->value.weak_ref.target;
            uint32_t id = ta_weak_id(ta_tag_kind(target_bits), (int32_t)(uint32_t)target_bits);
            if (id && id <= heap->count && !trace->marked[id - 1]) object->value.weak_ref.target = ta_tag_prefix(TA_VOID);
        }
    }
    /* The root's handle, found before its payload moves: its own, or, for the session's copy of
     * the image's Object.prototype (whose identity stays the image's), the copy's handle. */
    uint32_t root = heap->root && heap->root->identity && heap->root->identity <= heap->count ? heap->root->identity : 0;
    for (uint32_t i = 0; heap->root && !root && i < trace->count; ++i) {
        const ta_object *object = heap->end - trace->live[i];
        if (object->kind == TA_OBJECT_RECORD && object->value.ordinary.record == heap->root) root = trace->live[i];
    }
    ta_copy_cursor cursor = {write, target, 0};
    if (heap->symbols) {
        ta_copy_slot slot = ta_copy_bump(&cursor, heap->symbols, (ta_copy_span){sizeof *heap->symbols, _Alignof(ta_ordered_table)});
        heap->symbols = slot.target;
        ta_copy_table_buffers(&cursor, slot.write);
    }
    for (uint32_t i = 0; i < trace->count; ++i)
        ta_copy_live_object(&cursor, heap->end - trace->live[i]);
    if (root) heap->root = heap->end[-(ptrdiff_t)root].value.ordinary.record;
    ta_relocate_state relocate = {heap, write - target};
    if (heap->symbols) ta_relocate_table(&relocate, ta_staged_ptr(&relocate, heap->symbols));
    uint32_t high = trace->live_high;
    ta_release_dead_shared(trace);
    heap->free_head = 0;
    for (uint32_t i = high; i > 0; --i) {
        ta_object *o = heap->end - i;
        if (trace->marked[i - 1]) ta_relocate_object(&relocate, o);
        else {
            *o = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = heap->free_head};
            heap->free_head = i;
        }
    }
    if (write != target) ta_copy(target, write, cursor.used);
    heap->payload.data = target;
    heap->count = high;
    heap->payload.used = cursor.used;
    trace->live_bytes = cursor.used;
    heap->overflow = NULL;
    heap->overflow_count = 0;
    return true;
}

bool ta_heap_apply(ta_heap_trace *trace, uint8_t *destination)
{
    if (trace->linear) {
        if (destination) return ta_heap_copy_out(trace, destination, destination);
        size_t in_place_room = (size_t)((uint8_t *)(trace->heap.end - trace->live_high) - trace->heap.payload.data);
        uint8_t *staging = trace->staging ? trace->staging
            : trace->live_bytes <= in_place_room
                ? (trace->live_bytes ? ta_allocate(&trace->scratch, trace->live_bytes, 8) : trace->heap.payload.data)
                : NULL;
        if (staging) {
            if (!ta_heap_copy_out(trace, staging, trace->heap.payload.data)) return false;
            trace->heap.payload.capacity = (size_t)((uint8_t *)(trace->heap.end - trace->heap.count) - trace->heap.payload.data);
            return true;
        }
        if (!ta_heap_build_ranges(trace)) return false;
    }
    ta_heap *heap = &trace->heap;
    ta_move_plan *p = &trace->plan;
    if (!destination && p->block_count) return false;
    if (destination) p->base = (uintptr_t)destination;
    for (uint32_t i = 0; i < trace->count; ++i) {
        ta_object *object = heap->end - trace->live[i];
        if (object->kind == TA_OBJECT_TABLE && object->value.table->weak) ta_sweep_weak(trace, object->value.table);
        if (object->kind == TA_OBJECT_WEAK_REF) {
            uint64_t target = object->value.weak_ref.target;
            uint32_t id = ta_weak_id(ta_tag_kind(target), (int32_t)(uint32_t)target);
            if (id && id <= trace->heap.count && !trace->marked[id - 1]) object->value.weak_ref.target = ta_tag_prefix(TA_VOID);
        }
    }
    for (size_t i = 0; i < p->count; ++i) {
        const ta_heap_range *r = &p->ranges[i];
        uintptr_t to = r->dest - p->begin + p->base;
        if (r->old != to) ta_copy((void *)to, (const void *)r->old, r->bytes);
    }
    for (size_t i = 0; i < p->count; ++i) {
        if (!p->ranges[i].string_buffer) continue;
        ta_buffer *buffer = (ta_buffer *)(p->ranges[i].dest - p->begin + p->base);
        buffer->data = ta_moved(p, buffer->data);
        buffer->capacity = buffer->length;
    }
    heap->root = ta_moved(p, heap->root);
    heap->symbols = ta_moved(p, heap->symbols);
    if (heap->symbols) ta_fix_table(p, heap->symbols);
    uint32_t high = trace->live_high;
    ta_release_dead_shared(trace);
    heap->free_head = 0;
    for (uint32_t i = high; i > 0; --i) {
        ta_object *o = heap->end - i;
        if (trace->marked[i - 1]) ta_fix_object(p, o);
        else {
            *o = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = heap->free_head};
            heap->free_head = i;
        }
    }
    if (!destination) heap->payload.capacity += (heap->count - high) * sizeof(ta_object);
    else heap->payload.data = destination;
    heap->count = high;
    heap->payload.used = trace->live_bytes;
    heap->overflow = NULL;
    heap->overflow_count = 0;
    return true;
}

bool ta_heap_keep_pinned(ta_heap_trace *trace)
{
    if (trace->linear && !ta_heap_build_ranges(trace)) return false;
    ta_move_plan *p = &trace->plan;
    uintptr_t pinned = (uintptr_t)trace->heap.pinned.data;
    size_t pinned_bytes = trace->heap.pinned.bytes;
    if (pinned == p->begin) p->moving = pinned + pinned_bytes; /* A prefix of the main block. */
    else /* An overflow block: the plan's other blocks move. */
        for (uint32_t i = 0; i < p->block_count; ++i)
            if ((uintptr_t)p->blocks[i].data == pinned) p->pinned_block = i;
    uintptr_t next = p->begin;
    size_t kept = 0;
    for (size_t i = 0; i < p->count; ++i) {
        ta_heap_range range = p->ranges[i];
        if (range.old - pinned < pinned_bytes) continue;
        range.dest = next + ((0u - next) & (range.align - 1u));
        next = range.dest + range.bytes;
        p->ranges[kept++] = range;
    }
    p->count = kept;
    trace->live_bytes = next - p->begin;
    return true;
}

