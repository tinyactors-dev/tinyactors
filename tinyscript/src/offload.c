/* Session offloading (ADR 0026): what binds an offload to the program and the runtime it came from.
 * The program's fingerprints are made once, when it opens; the runtime ABI hash from them, the
 * built-ins' build-time digest and the runtime's numbered tables. No struct's size or layout goes in:
 * an offload is pointer-free, so it reloads on another architecture of the same build. */
#include "runtime.h"
#include "regexp.h"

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
                (uint64_t)object->value.ordinary.error << 17 | (uint64_t)object->value.ordinary.record->indices << 24;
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
 * differently reads a blob as stale. A driver's frame and a brand's width, and the RegExp bytecode a
 * paused match resumes in, too. */
static const uint64_t ta_runtime_tables[] = {
    TA_OBJECT_SHARED + 1, TA_BRAND_SHADOW_REALM + 1, TA_NATIVE_COUNT, TA_ALL_INTRINSICS, TA_WELL_KNOWN_COUNT,
    TA_DRIVER_KINDS, TA_BUILTIN_BC_COUNT, TA_ELEMENT_COUNT, TA_IMAGE_BASE, TA_LINKED_BASE, TA_BUILTINS_LITERAL_BASE,
    TA_FRAME_DEFAULT_LIMIT, TA_VALUE_DEPTH, TA_DRIVER_SLOTS, TA_DRIVER_INPUT_THREW + 1,
    8 * sizeof(((ta_object *)0)->value.ordinary.brand), TA_INDICES_BIGINT + 1,
    TA_REGEXP_OP_LOOK_END + 1, TA_REGEXP_BACKWARD, TA_REGEXP_HEADER_BYTES, TA_REGEXP_FRAME_WORDS,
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

/* The offload format (TSOF): little-endian, pointer-free. A header (magic, format version, flags,
 * the runtime ABI hash, the program's hash, a check of the scope key), the session, its handles,
 * and a trailer: HMAC-SHA-256 under the scope key, or SHA-256, of everything before it. Handles
 * keep their ids, so a value word is written as it is; a payload's pointers are rebuilt on reload
 * (a key's text from its value, a record's layout from its identity, a view from its store). */
enum {
    TA_OFFLOAD_MAGIC = 0x464f5354, /* "TSOF" */
    TA_OFFLOAD_VERSION = 4, /* 4: compact encoding (omit free handles, Latin-1 strings, ULEB128, tagged values). */
    TA_OFFLOAD_KEYED = 1,
    TA_OFFLOAD_KEY_CHECK = 16,
    TA_OFFLOAD_HEADER = 12 + 2 * TA_DIGEST_BYTES + TA_OFFLOAD_KEY_CHECK,
    TA_OFFLOAD_SCOPE_KEY = 32,
    TA_OFFLOAD_UNSET = 0xff, /* A handle's kind until the reload reads it. */
};
/* Handle header byte: low 5 bits hold kind (TA_OBJECT_*), high 3 bits hold flags. */
enum {
    TA_OH_KIND_MASK = 0x1fu,
    TA_OH_NONEXTENSIBLE = 0x20u,
    TA_OH_KEPT = 0x40u,
    TA_OH_COMPACT = 0x80u, /* STRING: Latin-1 (1 B/char); RECORD: plain shaped with default prototype. */
};
_Static_assert(TA_OBJECT_SHARED <= TA_OH_KIND_MASK, "object kind fits in 5 header bits");
/* Compact value tags: 0x80..0xff encode non-negative integers 0..127 inline in one byte. */
enum {
    TA_OV_UNDEFINED = 0,
    TA_OV_NULL = 1,
    TA_OV_FALSE = 2,
    TA_OV_TRUE = 3,
    TA_OV_DOUBLE = 4,
    TA_OV_INT = 5,
    TA_OV_STRING_HEAP = 6,
    TA_OV_STRING_LITERAL = 7,
    TA_OV_RECORD = 8,
    TA_OV_TAGGED = 9,
    TA_OV_TINY_INT = 0x80u,
};
/* Where a record's layout is: a layout handle of the session, the image heap's (TA_IMAGE_BASE + k),
 * or the program's literal layouts, by index. */
enum { TA_SHAPE_SESSION, TA_SHAPE_IMAGE, TA_SHAPE_LITERAL };
/* The code a frame runs, or a module runs in: the program, the built-ins' bytecode, or the n-th
 * linked image the offload bundles (TA_MODULE_LINKED + n); a driver's or a bridge's frame. */
enum { TA_MODULE_PROGRAM, TA_MODULE_BUILTINS, TA_MODULE_LINKED };
enum { TA_CODE_DRIVER, TA_CODE_BRIDGE, TA_CODE_MODULE };
static const char ta_offload_scope_label[] = "tinyscript offload scope";

/* An offload under way: output's length counts what it takes, also past capacity, where nothing
 * is written; status turns UNSUPPORTED at what this format cannot hold. */
typedef struct {
    ta_buffer *output;
    ta_tinyscript_executor *state;
    uint64_t default_prototype;
    ta_tinyscript_status status;
} ta_offload;

static void ta_put(ta_offload *offload, ta_bytes bytes)
{
    ta_buffer *output = offload->output;
    if (output->length <= output->capacity && bytes.length <= output->capacity - output->length && bytes.length)
        ta_copy(output->data + output->length, bytes.data, bytes.length);
    output->length += bytes.length;
}

static void ta_put_word(ta_offload *offload, uint64_t word, unsigned bytes)
{
    uint8_t little[8];
    for (unsigned i = 0; i < bytes; ++i) little[i] = (uint8_t)(word >> (8 * i));
    ta_put(offload, (ta_bytes){little, bytes});
}

static void ta_put_u8(ta_offload *offload, uint64_t value) { ta_put_word(offload, value, 1); }
static void ta_put_u32(ta_offload *offload, uint64_t value) { ta_put_word(offload, value, 4); }
static void ta_put_u64(ta_offload *offload, uint64_t value) { ta_put_word(offload, value, 8); }

static void ta_put_vu64(ta_offload *offload, uint64_t value)
{
    uint8_t bytes[10];
    unsigned count = 0;
    do {
        uint8_t byte = (uint8_t)(value & 0x7fu);
        value >>= 7;
        if (value) byte |= 0x80u;
        bytes[count++] = byte;
    } while (value);
    ta_put(offload, (ta_bytes){bytes, count});
}

static void ta_put_vu32(ta_offload *offload, uint32_t value) { ta_put_vu64(offload, value); }

static uint32_t ta_zigzag_encode32(int32_t value)
{
    uint32_t bits = (uint32_t)value;
    return (bits << 1) ^ (value < 0 ? ~UINT32_C(0) : UINT32_C(0));
}

static int32_t ta_zigzag_decode32(uint32_t value)
{
    return (int32_t)((value >> 1) ^ (UINT32_C(0) - (value & 1u)));
}

/* A structural invariant an offload or a reload relies on: a debug build stops at the first broken
 * one, so an encoder and a decoder that drift apart fail at once. */
static inline void ta_invariant(bool holds)
{
#ifndef NDEBUG
    if (!holds) __builtin_trap();
#else
    (void)holds;
#endif
}

/* A value word, compactly tagged: NaN canonicalized, -0.0 preserved verbatim, small integers and
 * common tagged values (undefined, null, booleans, strings, records) encoded in 1-3 bytes. */
static void ta_put_value(ta_offload *offload, uint64_t word)
{
    if ((word >> 40) == UINT64_C(0xfff900)) {
        uint8_t raw_kind = (uint8_t)(word >> 32);
        uint32_t payload = (uint32_t)word;
        if (raw_kind == TA_VOID && payload == 0) { ta_put_u8(offload, TA_OV_UNDEFINED); return; }
        if (raw_kind == TA_NULL && payload == 0) { ta_put_u8(offload, TA_OV_NULL); return; }
        if (raw_kind == TA_BOOLEAN && payload <= 1u) {
            ta_put_u8(offload, payload ? TA_OV_TRUE : TA_OV_FALSE);
            return;
        }
        if (raw_kind == TA_STRING) {
            int32_t signed_payload = (int32_t)payload;
            if (signed_payload < 0) {
                ta_put_u8(offload, TA_OV_STRING_HEAP);
                ta_put_vu32(offload, UINT32_C(0) - payload);
            } else {
                ta_put_u8(offload, TA_OV_STRING_LITERAL);
                ta_put_vu32(offload, payload);
            }
            return;
        }
        if (raw_kind == TA_RECORD && (int32_t)payload >= 0) {
            ta_put_u8(offload, TA_OV_RECORD);
            ta_put_vu32(offload, payload);
            return;
        }
        ta_put_u8(offload, TA_OV_TAGGED);
        ta_put_u8(offload, raw_kind);
        ta_put_vu32(offload, ta_zigzag_encode32((int32_t)payload));
        return;
    }
    ta_binary64 value = {.bits = word};
    if (value.number != value.number) {
        ta_put_u8(offload, TA_OV_DOUBLE);
        ta_put_u64(offload, UINT64_C(0x7ff8000000000000));
        return;
    }
    if (word != UINT64_C(0x8000000000000000) &&
        value.number >= (double)INT32_MIN && value.number <= (double)INT32_MAX) {
        int32_t integer = (int32_t)value.number;
        if ((double)integer == value.number) {
            if (integer >= 0 && integer < 128) {
                ta_put_u8(offload, (uint64_t)(TA_OV_TINY_INT | (uint8_t)integer));
            } else {
                ta_put_u8(offload, TA_OV_INT);
                ta_put_vu32(offload, ta_zigzag_encode32(integer));
            }
            return;
        }
    }
    ta_put_u8(offload, TA_OV_DOUBLE);
    ta_put_u64(offload, word);
}

/* A double as its bits, every NaN as the quiet one. */
static void ta_put_double(ta_offload *offload, double value)
{
    union { double value; uint64_t bits; } pun = {value};
    ta_put_u64(offload, value != value ? UINT64_C(0x7ff8000000000000) : pun.bits);
}

/* A scalar of a value of kind kind (a key's value, an iterator's receiver), as a value word is. */
static void ta_put_scalar(ta_offload *offload, uint8_t kind, double scalar)
{
    ta_put_double(offload, scalar);
    (void)kind;
}

/* A key's bits, text and hash made from its type and value, as ta_make_key makes them; a key of a
 * type it does not name (an internal tag) has its value's 32 bits. False for a value naming nothing. */
static bool ta_canonical_key(const ta_tinyscript_executor *state, ta_key *key)
{
    ta_key made = {.type = key->type, .value = key->value};
    if (!ta_make_key(state, &made)) {
        if (!(key->value >= INT32_MIN && key->value <= UINT32_MAX) || (double)(int64_t)key->value != key->value) return false;
        made.bits = (uint32_t)(int64_t)key->value;
        made.hash = ta_key_hash_scalar(key->type, made.bits);
    }
    if (!made.hash) made.hash = ta_key_hash_compute(&made);
    key->bits = made.bits;
    key->tail = made.tail;
    key->hash = made.hash;
    key->value = made.value;
    return true;
}

/* A key: its type, its value and its attributes; its bits, text and hash are made again from them. */
static void ta_put_key(ta_offload *offload, const ta_key *key)
{
    ta_put_u8(offload, key->type);
    if (!key->type) return;
#ifndef NDEBUG
    ta_key made = *key;
    ta_invariant(ta_canonical_key(offload->state, &made) && made.bits == key->bits &&
        made.tail.length == key->tail.length && made.hash == ta_key_hash(key));
#endif
    ta_put_scalar(offload, key->type, key->value);
    ta_put_u8(offload, (uint64_t)key->immutable_binding | (uint64_t)key->read_only << 1 | (uint64_t)key->permanent << 2 |
        (uint64_t)key->host_owned << 3 | (uint64_t)key->hidden << 4 | (uint64_t)key->private_name << 5);
}

/* A table: its flags and counts, then its slots in order, deleted ones included, so an iterator's
 * cursor finds its place; buckets are made again. */
static void ta_put_table(ta_offload *offload, const ta_ordered_table *table)
{
    ta_put_u8(offload, (uint64_t)table->mapped | (uint64_t)table->weak << 1 | (uint64_t)table->dense << 2 |
        (uint64_t)(table->ordinals != NULL) << 3);
    ta_put_vu32(offload, table->properties);
    ta_put_vu32(offload, table->capacity);
    ta_put_vu32(offload, table->used);
    ta_put_vu32(offload, table->size);
    ta_put_vu64(offload, table->last_ordinal);
    if (table->dense) {
        for (uint32_t i = 0; table->mapped && i < table->size; ++i) ta_put_value(offload, table->values[i]);
        return;
    }
    for (uint32_t i = 0; i < table->used; ++i) {
        ta_put_key(offload, &table->entries[i].key);
        if (table->mapped) ta_put_value(offload, table->values[i]);
        if (table->ordinals) ta_put_vu64(offload, table->ordinals[i]);
    }
}

static void ta_put_pair(ta_offload *offload, const ta_map_pair *pair)
{
    ta_put_key(offload, &pair->key);
    ta_put_value(offload, pair->value);
}

static void ta_put_generator(ta_offload *offload, const ta_generator_record *generator)
{
    ta_put_u8(offload, generator->state);
    ta_put_u8(offload, generator->flags);
    ta_put_word(offload, generator->depth, 2);
    const ta_generator_frame *frame = generator->frame;
    ta_put_u8(offload, frame != NULL);
    if (frame) {
        ta_put_u32(offload, frame->function);
        ta_put_u32(offload, frame->position);
        ta_put_u32(offload, frame->local_count);
        ta_put_u32(offload, frame->value_count);
        ta_put_u32(offload, frame->capacity);
        ta_put_u32(offload, (uint32_t)frame->linked);
        for (uint32_t i = 0; i < frame->local_count + frame->value_count; ++i) ta_put_value(offload, frame->slots[i].bits);
    }
    const ta_async_generator_state *async = generator->async_state;
    ta_put_u8(offload, async != NULL);
    if (async) {
        ta_put_value(offload, async->head_value.bits);
        ta_put_value(offload, async->head_promise.bits);
        ta_put_value(offload, async->inner.bits);
        ta_put_u32(offload, async->queue);
        ta_put_u32(offload, async->queue_head);
        ta_put_u8(offload, async->head_kind);
        ta_put_u8(offload, async->purpose);
        ta_put_u8(offload, async->flags);
    }
}

/* What a record's box holds past its properties, by the kind ta_record_size names. */
static void ta_put_box(ta_offload *offload, const ta_object *object)
{
    const ta_record *record = object->value.ordinary.record;
    if (record->indices == TA_INDICES_STRING) {
        const ta_string_box *box = (const ta_string_box *)(const void *)record;
        ta_put_value(offload, box->boxed.primitive.bits);
        ta_put_u8(offload, box->units.data == box->immediate);
        ta_put_u32(offload, box->units.length);
        ta_put(offload, (ta_bytes){box->immediate, sizeof box->immediate});
        return;
    }
    if (record->indices) {
        const ta_byte_box *box = (const ta_byte_box *)(const void *)record;
        ta_put_u32(offload, box->bytes.length);
        ta_put_u32(offload, box->store);
        ta_put_u32(offload, box->offset);
        ta_put_u32(offload, box->buffer);
        ta_put_u32(offload, box->declared);
        ta_put_u8(offload, box->type);
        ta_put_u8(offload, (uint64_t)box->detached | (uint64_t)box->tracking << 1 | (uint64_t)box->out_of_bounds << 2 |
            (uint64_t)box->immutable << 3);
        return;
    }
    if (object->value.ordinary.boxed) {
        ta_put_value(offload, ((const ta_boxed_record *)(const void *)record)->primitive.bits);
        return;
    }
    switch (object->value.ordinary.brand) {
        case TA_BRAND_GENERATOR: ta_put_generator(offload, (const ta_generator_record *)(const void *)record); break;
        case TA_BRAND_DOMEXCEPTION: {
            const ta_exception_box *box = (const ta_exception_box *)(const void *)record;
            ta_put_value(offload, box->name.bits);
            ta_put_value(offload, box->message.bits);
            break;
        }
        case TA_BRAND_TEXTDECODER: {
            const ta_decoder_box *box = (const ta_decoder_box *)(const void *)record;
            ta_put_u32(offload, box->decoder.code_point);
            ta_put_u8(offload, box->decoder.needed);
            ta_put_u8(offload, box->decoder.seen);
            ta_put_u8(offload, box->decoder.lower);
            ta_put_u8(offload, box->decoder.upper);
            ta_put_word(offload, (uint16_t)box->decoder.lead_byte, 2);
            ta_put_u8(offload, box->encoding);
            ta_put_u8(offload, (uint64_t)box->fatal | (uint64_t)box->ignore_bom << 1 | (uint64_t)box->bom_seen << 2 |
                (uint64_t)box->do_not_flush << 3);
            break;
        }
        case TA_BRAND_ARRAYBUFFER: {
            const ta_buffer_box *box = (const ta_buffer_box *)(const void *)record;
            ta_put_u32(offload, box->store);
            ta_put_u32(offload, box->length);
            ta_put_u32(offload, box->max_length);
            ta_put_u8(offload, (uint64_t)box->detached | (uint64_t)box->resizable << 1 | (uint64_t)box->immutable << 2 |
                (uint64_t)box->shared << 3);
            break;
        }
        case TA_BRAND_DATAVIEW: {
            const ta_data_view_box *box = (const ta_data_view_box *)(const void *)record;
            ta_put_u32(offload, box->buffer);
            ta_put_u32(offload, box->offset);
            ta_put_u32(offload, box->length);
            ta_put_u8(offload, box->tracking);
            break;
        }
        case TA_BRAND_URL: {
            const ta_url_box *box = (const ta_url_box *)(const void *)record;
            ta_put_value(offload, box->href.bits);
            ta_put_value(offload, box->params.bits);
            break;
        }
        case TA_BRAND_URLSEARCHPARAMS: {
            const ta_params_box *box = (const ta_params_box *)(const void *)record;
            ta_put_value(offload, box->url.bits);
            ta_put_value(offload, box->list.bits);
            break;
        }
        case TA_BRAND_TEMPORAL: {
            const ta_temporal_box *box = (const ta_temporal_box *)(const void *)record;
            for (unsigned i = 0; i < sizeof box->slots / sizeof box->slots[0]; ++i) ta_put_u64(offload, box->slots[i]);
            break;
        }
        case TA_BRAND_PROMISE: {
            const ta_promise_record *promise = (const ta_promise_record *)(const void *)record;
            ta_put_value(offload, promise->result.bits);
            ta_put_u32(offload, promise->reactions);
            ta_put_u8(offload, promise->state);
            ta_put_u8(offload, promise->handled);
            ta_put_u8(offload, promise->rejection_state);
            break;
        }
        default: break;
    }
}

static void ta_put_shape(ta_offload *offload, const ta_record_shape *shape)
{
    const ta_tinyscript_executor *state = offload->state;
    const ta_tinyscript_module *program = state->session.program;
    uint32_t identity = shape->identity, literal = identity & ~TA_LITERAL_LAYOUT_FLAG;
    const ta_object *slot = NULL;
    if (ta_literal_layout(identity)) {
        if (literal < program->layout_count && program->literal_layouts[literal] == shape) {
            ta_put_vu64(offload, ((uint64_t)literal << 2) | TA_SHAPE_LITERAL);
            return;
        }
    } else if (identity >= 1 && identity <= state->hot.object_count) {
        slot = ta_handle_slot(state, identity);
        if (slot->kind == TA_OBJECT_LAYOUT && slot->value.shape == shape) {
            ta_put_vu64(offload, ((uint64_t)identity << 2) | TA_SHAPE_SESSION);
            return;
        }
    } else if (identity > TA_IMAGE_BASE && identity - TA_IMAGE_BASE <= program->image.count) {
        slot = program->image.top - (identity - TA_IMAGE_BASE);
        if (slot->kind == TA_OBJECT_LAYOUT && slot->value.shape == shape) {
            ta_put_vu64(offload, ((uint64_t)(identity - TA_IMAGE_BASE) << 2) | TA_SHAPE_IMAGE);
            return;
        }
    }
    offload->status = TA_TINYSCRIPT_UNSUPPORTED; /* A layout of code compiled at run time. */
}

static bool ta_string_is_latin1(ta_bytes units)
{
    if (!units.length || (units.length & 1u) != 0) return false;
    for (size_t i = 1; i < units.length; i += 2)
        if (units.data[i] != 0) return false;
    return true;
}

static bool ta_record_is_compact(const ta_offload *offload, const ta_object *object, uint32_t id)
{
    const ta_record *record = object->value.ordinary.record;
    return offload->default_prototype != 0 &&
        object->value.ordinary.regexp == 0 &&
        !object->value.ordinary.error && !object->value.ordinary.boxed && !object->value.ordinary.raw_json &&
        object->value.ordinary.brand == 0 &&
        record->indices == 0 &&
        record->prototype.bits == offload->default_prototype &&
        record->identity == id &&
        !record->nonextensible && !record->has_own_accessors &&
        !record->builtin_namespace && !record->is_prototype &&
        record->field_count == TA_RECORD_SHAPED;
}

static void ta_put_record(ta_offload *offload, const ta_object *object)
{
    const ta_record *record = object->value.ordinary.record;
    ta_put_vu32(offload, object->value.ordinary.regexp);
    ta_put_u8(offload, (uint64_t)object->value.ordinary.error | (uint64_t)object->value.ordinary.boxed << 1 |
        (uint64_t)object->value.ordinary.raw_json << 2);
    ta_put_u8(offload, object->value.ordinary.brand);
    ta_put_u8(offload, record->indices);
    ta_put_value(offload, record->prototype.bits);
    ta_put_vu32(offload, record->identity);
    ta_put_u8(offload, (uint64_t)record->nonextensible | (uint64_t)record->has_own_accessors << 1 |
        (uint64_t)record->builtin_namespace << 2 | (uint64_t)record->is_prototype << 3);
    ta_put_u8(offload, record->field_count);
    if (record->field_count == TA_RECORD_TABLE) ta_put_table(offload, record->table);
    else if (record->field_count == TA_RECORD_SHAPED) {
        ta_put_shape(offload, record->compact.shape);
        for (uint32_t i = 0; i < record->compact.shape->count; ++i) ta_put_value(offload, ta_field_value(record, i));
    } else for (uint32_t i = 0; i < record->field_count; ++i) ta_put_pair(offload, &ta_record_pairs(record)[i]);
    ta_put_box(offload, object);
}

static void ta_put_module(ta_offload *offload, const ta_tinyscript_module *module);

static void ta_put_object(ta_offload *offload, uint32_t id, uint32_t delta)
{
    const ta_object *object = ta_handle_slot(offload->state, id);
    bool compact = false;
    if (object->kind == TA_OBJECT_STRING)
        compact = ta_string_is_latin1((ta_bytes){ta_string_bytes(object), object->value.string.length});
    else if (object->kind == TA_OBJECT_RECORD)
        compact = ta_record_is_compact(offload, object, id);
    uint8_t header = (uint8_t)(object->kind |
        (object->nonextensible ? TA_OH_NONEXTENSIBLE : 0u) |
        (object->kept_next ? TA_OH_KEPT : 0u) |
        (compact ? TA_OH_COMPACT : 0u));
    ta_put_vu32(offload, delta);
    ta_put_u8(offload, header);
    if (object->kept_next) ta_put_vu32(offload, object->kept_next);
    switch (object->kind) {
        case TA_OBJECT_BIGINT: {
            const ta_bigint *integer = object->value.bigint;
            ta_put_u8(offload, integer->negative);
            ta_put_vu32(offload, integer->count);
            for (uint32_t i = 0; i < integer->count; ++i) ta_put_u32(offload, integer->limbs[i]);
            break;
        }
        case TA_OBJECT_STRING:
            if (compact) {
                uint32_t chars = object->value.string.length / 2u;
                const uint8_t *units = ta_string_bytes(object);
                ta_put_vu32(offload, chars);
                uint8_t chunk[64];
                for (uint32_t at = 0; at < chars; at += (uint32_t)sizeof chunk) {
                    uint32_t count = chars - at < sizeof chunk ? chars - at : (uint32_t)sizeof chunk;
                    for (uint32_t i = 0; i < count; ++i) chunk[i] = units[2u * (at + i)];
                    ta_put(offload, (ta_bytes){chunk, count});
                }
            } else {
                ta_put_vu32(offload, object->value.string.length);
                ta_put(offload, (ta_bytes){ta_string_bytes(object), object->value.string.length});
            }
            break;
        case TA_OBJECT_SYMBOL:
            ta_put_value(offload, object->value.symbol.description);
            ta_put_u8(offload, object->value.symbol.registered);
            ta_put_u8(offload, object->value.symbol.private_kind);
            ta_put_vu32(offload, object->value.symbol.brand);
            break;
        case TA_OBJECT_LAYOUT: {
            const ta_record_shape *shape = object->value.shape;
            ta_put_vu32(offload, shape->identity);
            ta_put_vu32(offload, shape->parent);
            ta_put_vu32(offload, shape->count);
            ta_put_vu32(offload, shape->bucket_next);
            ta_put_vu32(offload, shape->list_next);
            for (uint32_t i = 0; i < shape->count; ++i) ta_put_key(offload, &shape->keys[i]);
            break;
        }
        case TA_OBJECT_TABLE: ta_put_table(offload, object->value.table); break;
        case TA_OBJECT_ARRAY: {
            const ta_array *array = object->value.array;
            ta_put_value(offload, array->prototype.bits);
            ta_put_vu32(offload, array->length);
            ta_put_u8(offload, (uint64_t)array->nonextensible | (uint64_t)array->length_read_only << 1 |
                (uint64_t)array->has_own_accessors << 2 | (uint64_t)array->descriptor_log << 3);
            ta_put_vu32(offload, array->concat_high);
            /* A dense array as the dense mapped table it is (ta_put_table's encoding). */
            if (array->sparse) ta_put_table(offload, array->sparse);
            else {
                ta_put_u8(offload, 1 | 1 << 2);
                ta_put_vu32(offload, 0);
                ta_put_vu32(offload, array->capacity);
                ta_put_vu32(offload, array->count);
                ta_put_vu32(offload, array->count);
                ta_put_vu64(offload, 0);
                for (uint32_t i = 0; i < array->count; ++i) ta_put_value(offload, array->values[i]);
            }
            break;
        }
        case TA_OBJECT_ITERATOR: {
            const ta_iterator *iterator = object->value.iterator;
            ta_put_vu64(offload, iterator->table.after);
            ta_put_vu32(offload, iterator->table.hint);
            ta_put_value(offload, iterator->current);
            ta_put_scalar(offload, iterator->source == TA_REGEXPSTRING ? TA_STRING : iterator->source, iterator->receiver);
            ta_put_value(offload, iterator->index);
            ta_put_u8(offload, iterator->source);
            ta_put_u8(offload, iterator->mode);
            ta_put_u8(offload, (uint64_t)iterator->done | (uint64_t)iterator->array_like << 1);
            ta_put_vu32(offload, iterator->properties);
            break;
        }
        case TA_OBJECT_RECORD:
            if (compact) {
                const ta_record *record = object->value.ordinary.record;
                ta_put_shape(offload, record->compact.shape);
                for (uint32_t i = 0; i < record->compact.shape->count; ++i) ta_put_value(offload, ta_field_value(record, i));
            } else ta_put_record(offload, object);
            break;
        case TA_OBJECT_CELL: ta_put_value(offload, object->value.cell); break;
        case TA_OBJECT_CLOSURE: {
            const ta_closure *closure = object->value.closure;
            bool linked = (closure->function & TA_LINKED_FLAG) && closure->capacity >= 2;
            ta_put_u32(offload, closure->function);
            ta_put_vu32(offload, closure->capacity);
            ta_put_vu32(offload, closure->count);
            ta_put_vu32(offload, closure->properties);
            for (uint32_t i = 0; i < closure->capacity - (linked ? 2u : 0u); ++i) ta_put_vu32(offload, closure->cells[i]);
            /* A linked closure's last two cells point at its instance: its bundle instead. */
            if (linked) {
                uint64_t bits = closure->cells[closure->capacity - 2] | (uint64_t)closure->cells[closure->capacity - 1] << 32;
                ta_put_module(offload, (const ta_tinyscript_module *)(uintptr_t)bits);
            }
            break;
        }
        case TA_OBJECT_WEAK_REF:
            ta_put_value(offload, object->value.weak_ref.target);
            ta_put_vu32(offload, object->value.weak_ref.properties);
            break;
        case TA_OBJECT_BOUND_FUNCTION: {
            const ta_bound_function *bound = object->value.bound;
            ta_put_value(offload, bound->target.bits);
            ta_put_value(offload, bound->receiver.bits);
            ta_put_vu32(offload, bound->properties);
            ta_put_vu32(offload, bound->count);
            for (uint32_t i = 0; i < bound->count; ++i) ta_put_value(offload, bound->arguments[i].bits);
            break;
        }
        case TA_OBJECT_ACCESSOR:
            ta_put_value(offload, object->value.accessor.get.bits);
            ta_put_value(offload, object->value.accessor.set.bits);
            break;
        case TA_OBJECT_NAMESPACE: ta_put_vu32(offload, object->value.namespace_index); break;
        case TA_OBJECT_PROXY:
            ta_put_value(offload, object->value.proxy.target.bits);
            ta_put_value(offload, object->value.proxy.handler.bits);
            break;
        default: offload->status = TA_TINYSCRIPT_UNSUPPORTED; break; /* Shared memory. */
    }
}

/* The order handles are written in: what keys and layouts name (strings, BigInts, symbols), then
 * layouts, then the rest, so the reload resolves a layout's keys and a record's layout as it reads them. */
static unsigned ta_object_rank(uint8_t kind)
{
    if (kind == TA_OBJECT_LAYOUT) return 1;
    return kind == TA_OBJECT_STRING || kind == TA_OBJECT_BIGINT || kind == TA_OBJECT_SYMBOL ? 0 : 2;
}

static const ta_tinyscript_module *ta_linked_module(const ta_offload *offload, uint32_t index)
{
    ta_linked_bundle bundle;
    return ta_linked_bundle_at(offload->state, index, &bundle) ? bundle.module : NULL;
}

/* Code compiled at run time the session links: each image, its key and where its literals start, so
 * the reload makes it again and moves its literal references where its entry's start there. */
static void ta_put_bundles(ta_offload *offload)
{
    ta_linked_bundle bundle;
    uint32_t count = 0;
    while (ta_linked_bundle_at(offload->state, count, &bundle)) ++count;
    ta_put_u32(offload, count);
    for (uint32_t i = 0; i < count && ta_linked_bundle_at(offload->state, i, &bundle); ++i) {
        ta_put_u32(offload, bundle.key.length);
        ta_put(offload, bundle.key);
        ta_put_u32(offload, bundle.image.length);
        ta_put(offload, bundle.image);
        ta_put_u32(offload, bundle.literal_base);
        ta_put_u32(offload, bundle.data_length);
        ta_put_u32(offload, bundle.first_line_shift);
        ta_put_u32(offload, bundle.function_count);
        ta_put_word(offload, bundle.guest_realm, 2);
    }
}

static void ta_put_module(ta_offload *offload, const ta_tinyscript_module *module)
{
    if (module == offload->state->session.program) ta_put_u32(offload, TA_MODULE_PROGRAM);
    else if (module == &ta_builtins_module) ta_put_u32(offload, TA_MODULE_BUILTINS);
    else {
        for (uint32_t i = 0; ta_linked_module(offload, i); ++i)
            if (ta_linked_module(offload, i) == module) {
                ta_put_u32(offload, TA_MODULE_LINKED + i);
                return;
            }
        ta_invariant(false);
        offload->status = TA_TINYSCRIPT_INVALID;
    }
}

/* A frame's function: the driver's, a bridge's, or one of a module's by its index. */
static void ta_put_code(ta_offload *offload, const ta_prepared_function *function)
{
    if (function->continuation == TA_CONTINUATION_DRIVER || function->continuation == TA_CONTINUATION_BRIDGE) {
        ta_put_u8(offload, function->continuation == TA_CONTINUATION_DRIVER ? TA_CODE_DRIVER : TA_CODE_BRIDGE);
        return;
    }
    const ta_tinyscript_module *modules[2] = {offload->state->session.program, &ta_builtins_module};
    for (uint32_t i = 0; i < 2 || ta_linked_module(offload, i - 2); ++i) {
        const ta_tinyscript_module *module = i < 2 ? modules[i] : ta_linked_module(offload, i - 2);
        if (function >= module->functions && function < module->functions + module->function_count) {
            ta_put_u8(offload, TA_CODE_MODULE);
            ta_put_module(offload, module);
            ta_put_u32(offload, (uint32_t)(function - module->functions));
            return;
        }
    }
    ta_invariant(false);
    offload->status = TA_TINYSCRIPT_INVALID;
}

/* What a run left: its values, its frames and their locals, and the executor's state of the run
 * (ta_park's), the module it runs in and the realm it is in. */
static void ta_put_run(ta_offload *offload)
{
    const ta_tinyscript_executor *state = offload->state;
    const ta_hot_state *hot = &state->hot;
    /* A pending error past a run's end is a pause or a job's take: a language error's message is
     * read in the step that raised it (ta_dispatch_error). */
    ta_invariant(!hot->pending_error || hot->pending_error == TA_ERROR_PAUSED || hot->pending_error == TA_ERROR_JOB_TAKE ||
        hot->pending_error == TA_ERROR_THROW_VALUE);
    ta_invariant(state->external_call == NULL && state->host_root_count == 0 && !state->replay);
    ta_put_u32(offload, hot->pending_error);
    ta_put_u32(offload, hot->pending);
    ta_put_u8(offload, hot->importing_data);
    ta_put_u32(offload, hot->value_count);
    for (uint32_t i = 0; i < hot->value_count; ++i) ta_put_value(offload, hot->values[i].bits);
    ta_put_module(offload, state->session.module);
    ta_put_u64(offload, state->session.effect.request);
    ta_put_u64(offload, state->session.effect.instructions);
    ta_put_u32(offload, state->session.pending_intrinsic);
    ta_put_u32(offload, state->session.linked_import);
    ta_put_u32(offload, state->session.call_overflow);
    ta_put_u8(offload, state->session.effect_truth_result);
    ta_put_value(offload, state->session.effect_result);
    ta_put_u8(offload, state->session.effect_date_result);
    ta_put_u8(offload, state->session.effect_intl_result);
    ta_put_u8(offload, state->session.effect_atomics);
    ta_put_u32(offload, state->session.resume_kind);
    ta_put_u32(offload, state->session.promise_jobs);
    ta_put_u32(offload, state->session.promise_head);
    ta_put_u32(offload, state->session.pending_requests);
    ta_put_u8(offload, state->session.promise_draining);
    ta_put_u8(offload, state->session.rejections_queued);
    ta_put_u8(offload, state->session.compile_vet);
    ta_put_u32(offload, state->session.compile_vet_failed);
    ta_put_u32(offload, state->session.fuel_credit);
    ta_put_u32(offload, state->session.frame_count);
    for (uint32_t i = 0; i < state->session.frame_count; ++i) {
        const ta_frame *frame = ta_frame_at((ta_tinyscript_executor *)(uintptr_t)state, i);
        ta_put_code(offload, frame->function);
        ta_put_u32(offload, frame->position);
        ta_put_u32(offload, frame->generator);
        ta_put_u32(offload, frame->value_base);
        ta_put_u8(offload, frame->truth_result);
        ta_put_u8(offload, frame->return_mode);
        ta_put_word(offload, frame->guest_realm, 2);
        const ta_prepared_function *function = frame->function;
        for (uint32_t j = 0; j < function->frame_width; ++j) {
            /* A bridge's first local is the module its exit returns to; register code's constants are
             * its function's, which the reload loads again. */
            if (function->continuation == TA_CONTINUATION_BRIDGE && j == 0)
                ta_put_module(offload, (const ta_tinyscript_module *)(uintptr_t)frame->locals[0].bits);
            else if (j - function->const_base >= function->constant_count) ta_put_value(offload, frame->locals[j].bits);
        }
    }
}

static void ta_put_session(ta_offload *offload, uint16_t guest_realm)
{
    ta_tinyscript_executor *state = offload->state;
    const ta_tinyscript_module *program = state->session.program;
    ta_put_u32(offload, state->session.slot_count);
    bool input = !ta_input_is_default(state);
    ta_put_u8(offload, input);
    if (input) {
        ta_put_u32(offload, state->session.input.length);
        ta_put(offload, state->session.input);
    }
    ta_put_u32(offload, state->session.cli_arguments.count);
    for (uint32_t i = 0; i < state->session.cli_arguments.count; ++i) {
        ta_put_u32(offload, state->session.cli_arguments.parts[i].length);
        ta_put(offload, state->session.cli_arguments.parts[i]);
    }
    /* Before every value word, so that the reload knows where each bundle's literals moved. */
    ta_put_bundles(offload);
    const ta_hot_state *hot = &state->hot;
    ta_put_u8(offload, hot->status);
    ta_put_u8(offload, state->session.result_type);
    ta_put_u8(offload, state->session.effect.has_result);
    ta_put_value(offload, state->session.result_bits);
    ta_put_double(offload, state->session.effect.number);
    ta_put_u64(offload, state->session.next_request);
    ta_put_u32(offload, (uint64_t)hot->has_read_only_fields | (uint64_t)hot->has_read_only_index << 1 |
        (uint64_t)hot->has_guest_accessors << 2 | (uint64_t)hot->builtins_patched << 3 | (uint64_t)hot->has_proxies << 4 |
        (uint64_t)hot->has_prototype_proxies << 5 | (uint64_t)state->session.host_globals << 6 | (uint64_t)state->session.started << 7 |
        (uint64_t)state->session.fresh << 8);
    ta_put_u32(offload, hot->read_only_mask);
    ta_put_u32(offload, state->session.initializing);
    ta_put_u32(offload, state->session.nonextensible_natives);
    ta_put_u32(offload, state->session.overrides);
    ta_put_u32(offload, state->session.layout_head);
    ta_put_u32(offload, state->session.kept_head);
    ta_put_word(offload, guest_realm, 2);
    /* Object.prototype: the image's (0), or the session's copy of it, by its handle. */
    uint32_t root = 0;
    for (uint32_t id = 1; hot->root != program->image.root && id <= hot->object_count && !root; ++id) {
        const ta_object *object = ta_handle_slot(state, id);
        if (object->kind == TA_OBJECT_RECORD && object->value.ordinary.record == hot->root) root = id;
    }
    if (hot->root != program->image.root && !root) offload->status = TA_TINYSCRIPT_UNSUPPORTED;
    offload->default_prototype = hot->root && (!root || hot->root->identity == root) ? ta_record_ref(hot->root).bits : 0;
    ta_put_vu32(offload, root);
    const ta_image_heap *image = &program->image;
    ta_put_vu32(offload, image->session_well_known_count);
    for (uint32_t i = 0; i < image->session_well_known_count; ++i) ta_put_vu32(offload, hot->well_known[image->session_well_known[i]]);
    for (uint32_t i = 0; i < state->session.slot_count; ++i) ta_put_value(offload, state->session.slots[i].bits);
    ta_put_vu32(offload, program->mutable_globals);
    for (uint32_t i = 0; i < program->mutable_globals; ++i) ta_put_value(offload, state->session.globals[i].bits);
    /* Linear memory, page by page in address order; a page of zeros as one byte. */
    uint32_t pages = program->memory_writable ? state->session.pages : 0;
    ta_put_vu32(offload, pages);
    for (uint32_t page = 0; page < pages; ++page) {
        const uint8_t *bytes = state->session.workspace_end - (size_t)(page + 1) * TA_PAGE_BYTES;
        size_t at = 0;
        while (at < TA_PAGE_BYTES && !bytes[at]) ++at;
        ta_put_u8(offload, at < TA_PAGE_BYTES);
        if (at < TA_PAGE_BYTES) ta_put(offload, (ta_bytes){bytes, TA_PAGE_BYTES});
    }
    ta_put_vu32(offload, hot->object_count);
    for (unsigned rank = 0; rank < 3; ++rank) {
        uint32_t rank_count = 0;
        for (uint32_t id = 1; id <= hot->object_count; ++id) {
            uint8_t kind = ta_handle_slot(state, id)->kind;
            if (kind != TA_OBJECT_FREE && ta_object_rank(kind) == rank) ++rank_count;
        }
        ta_put_vu32(offload, rank_count);
        uint32_t previous = 0;
        for (uint32_t id = 1; id <= hot->object_count; ++id) {
            uint8_t kind = ta_handle_slot(state, id)->kind;
            if (kind != TA_OBJECT_FREE && ta_object_rank(kind) == rank) {
                ta_put_object(offload, id, id - previous);
                previous = id;
            }
        }
    }
    ta_put_u8(offload, state->session.symbols != NULL);
    if (state->session.symbols) ta_put_table(offload, state->session.symbols);
    ta_put_run(offload);
}

/* The first bytes of the scope key's HMAC of a fixed label: a reload under another key, or none,
 * is told apart from damage without the key showing. */
static void ta_scope_check(const uint8_t *scope_key, uint8_t check[TA_OFFLOAD_KEY_CHECK])
{
    ta_zero(check, TA_OFFLOAD_KEY_CHECK);
    if (!scope_key) return;
    ta_hmac hmac;
    ta_digest digest;
    ta_hmac_begin(&hmac, (ta_bytes){scope_key, TA_OFFLOAD_SCOPE_KEY});
    ta_hmac_add(&hmac, (ta_bytes){(const uint8_t *)ta_offload_scope_label, sizeof ta_offload_scope_label - 1});
    ta_hmac_end(&hmac, &digest);
    ta_copy(check, digest.bytes, TA_OFFLOAD_KEY_CHECK);
}

static void ta_offload_trailer(const uint8_t *scope_key, ta_bytes body, ta_digest *digest)
{
    if (scope_key) {
        ta_hmac hmac;
        ta_hmac_begin(&hmac, (ta_bytes){scope_key, TA_OFFLOAD_SCOPE_KEY});
        ta_hmac_add(&hmac, body);
        ta_hmac_end(&hmac, digest);
        return;
    }
    ta_sha256 hash;
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, body);
    ta_sha256_end(&hash, digest);
}

static bool ta_overlaps(ta_buffer output, const void *start, size_t bytes)
{
    uintptr_t from = (uintptr_t)start, to = from + bytes, at = (uintptr_t)output.data;
    return start && bytes && output.capacity && at < to && from < at + output.capacity;
}

ta_tinyscript_status ta_tinyscript_session_offload(ta_tinyscript_session *session,
                                                   const ta_tinyscript_offload_request *request,
                                                   ta_tinyscript_buffer *output)
{
    ta_tinyscript_offload_request defaults = {0};
    if (!request) request = &defaults;
    if (!session || !output || (output->capacity && !output->data) || request->flags & ~(uint32_t)TA_TINYSCRIPT_OFFLOAD_NO_COLLECT)
        return TA_TINYSCRIPT_INVALID;
    ta_tinyscript_executor *state = ta_enter(session);
    if (!state) return TA_TINYSCRIPT_INVALID; /* The session the engine runs could not park. */
    ta_buffer room = *output;
    if (state->hot.status == TA_TINYSCRIPT_TRAP || ta_overlaps(room, state->host_packet.data, state->host_packet.capacity) ||
        ta_overlaps(room, state->host_scratch.data, state->host_scratch.capacity) || ta_overlaps(room, state, sizeof *state) ||
        ta_overlaps(room, state->rest_base, (size_t)(state->rest_end - state->rest_base)) ||
        ta_overlaps(room, state->session.workspace_start, (size_t)(state->session.workspace_end - state->session.workspace_start)))
        return TA_TINYSCRIPT_INVALID;
    output->length = 0;
    if (!(request->flags & TA_TINYSCRIPT_OFFLOAD_NO_COLLECT)) {
        ta_tinyscript_collection collection;
        ta_tinyscript_status collected = ta_tinyscript_collect(session, &collection);
        if (collected != TA_TINYSCRIPT_OK) return collected;
    }
    if (state->hot.status == TA_TINYSCRIPT_TRAP) return TA_TINYSCRIPT_INVALID;
    /* A session in another guest realm is written from the program's, as a park keeps it. */
    uint16_t guest_realm = state->session.guest_realm;
    if (guest_realm && !ta_guest_realm_switch(state, 0)) return TA_TINYSCRIPT_INVALID;
    ta_offload offload = {output, state, 0, TA_TINYSCRIPT_OK};
    ta_digest abi;
    ta_runtime_abi_hash(state->session.program, &abi);
    uint8_t check[TA_OFFLOAD_KEY_CHECK];
    ta_scope_check(request->scope_key, check);
    ta_put_u32(&offload, TA_OFFLOAD_MAGIC);
    ta_put_u32(&offload, TA_OFFLOAD_VERSION);
    ta_put_u32(&offload, request->scope_key ? TA_OFFLOAD_KEYED : 0);
    ta_put(&offload, (ta_bytes){abi.bytes, TA_DIGEST_BYTES});
    ta_put(&offload, (ta_bytes){state->session.program->program_hash.bytes, TA_DIGEST_BYTES});
    ta_put(&offload, (ta_bytes){check, sizeof check});
    ta_put_session(&offload, guest_realm);
    if (guest_realm && !ta_guest_realm_switch(state, guest_realm)) offload.status = TA_TINYSCRIPT_INVALID;
    if (offload.status != TA_TINYSCRIPT_OK) {
        output->length = 0;
        return offload.status;
    }
    size_t body = output->length;
    if (body + TA_DIGEST_BYTES > output->capacity) {
        output->length = body + TA_DIGEST_BYTES;
        return TA_TINYSCRIPT_LIMIT;
    }
    ta_digest trailer;
    ta_offload_trailer(request->scope_key, (ta_bytes){output->data, body}, &trailer);
    ta_put(&offload, (ta_bytes){trailer.bytes, TA_DIGEST_BYTES});
    return TA_TINYSCRIPT_OK;
}

/* A reload under way: the offload's bytes read from at, failed past their end or at a value this
 * format does not hold; the session it fills, swapped in. */
typedef struct {
    ta_bytes input;
    size_t at;
    bool failed;
    bool full; /* The heap had no room: LIMIT, not INVALID. */
    ta_tinyscript_executor *state;
    /* The linked images the offload bundles, made again, and where each one's literals start in the
     * offload (from) and now (to). */
    struct ta_reload_bundle { const ta_tinyscript_module *module; uint32_t from, to, length; } *bundles;
    uint32_t bundle_count;
    /* A lane of no known type held a number among the literals of a bundle that moved: it may be a
     * literal reference or a Number, and the reload cannot tell which. */
    bool ambiguous;
    uint64_t default_prototype;
} ta_reload;

static ta_bytes ta_get(ta_reload *reload, size_t bytes)
{
    if (reload->failed || bytes > reload->input.length - reload->at) {
        reload->failed = true;
        return (ta_bytes){0};
    }
    ta_bytes taken = {reload->input.data + reload->at, bytes};
    reload->at += bytes;
    return taken;
}

static uint64_t ta_get_word(ta_reload *reload, unsigned bytes)
{
    ta_bytes taken = ta_get(reload, bytes);
    uint64_t word = 0;
    for (size_t i = taken.length; i > 0; --i) word = word << 8 | taken.data[i - 1];
    return word;
}

static uint8_t ta_get_u8(ta_reload *reload) { return (uint8_t)ta_get_word(reload, 1); }
static uint32_t ta_get_u32(ta_reload *reload) { return (uint32_t)ta_get_word(reload, 4); }
static uint64_t ta_get_u64(ta_reload *reload) { return ta_get_word(reload, 8); }

static uint64_t ta_get_vu64(ta_reload *reload)
{
    uint64_t value = 0;
    unsigned shift = 0;
    for (unsigned i = 0; i < 10; ++i) {
        uint8_t byte = ta_get_u8(reload);
        if (reload->failed) return 0;
        if (i == 9 && byte > 1u) {
            reload->failed = true;
            return 0;
        }
        value |= (uint64_t)(byte & 0x7fu) << shift;
        if (!(byte & 0x80u)) return value;
        shift += 7;
    }
    reload->failed = true;
    return 0;
}

static uint32_t ta_get_vu32(ta_reload *reload)
{
    uint64_t value = ta_get_vu64(reload);
    if (value > UINT32_MAX) {
        reload->failed = true;
        return 0;
    }
    return (uint32_t)value;
}

static double ta_get_double(ta_reload *reload)
{
    union { uint64_t bits; double value; } pun = {ta_get_u64(reload)};
    return pun.value;
}

/* A literal reference of a bundled image, moved to where its entry's literals start now. */
static double ta_moved(const ta_reload *reload, double reference)
{
    if (!ta_linked_literal_ref(reference)) return reference;
    uint32_t at = (uint32_t)reference;
    if ((double)at != reference) return reference;
    for (uint32_t i = 0; i < reload->bundle_count; ++i) {
        const struct ta_reload_bundle *bundle = &reload->bundles[i];
        if (at >= bundle->from && at - bundle->from < bundle->length) return (double)(at - bundle->from + bundle->to);
    }
    return reference;
}

/* A value word: a string reference into a bundled image's literals moved with them. */
static uint64_t ta_get_value(ta_reload *reload)
{
    uint8_t tag = ta_get_u8(reload);
    if (reload->failed) return 0;
    uint64_t word = 0;
    if (tag >= TA_OV_TINY_INT) {
        word = (ta_binary64){.number = (double)(tag & 0x7fu)}.bits;
    } else {
        switch (tag) {
            case TA_OV_UNDEFINED: word = ta_tag_prefix(TA_VOID); break;
            case TA_OV_NULL: word = ta_tag_prefix(TA_NULL); break;
            case TA_OV_FALSE: word = ta_tag_prefix(TA_BOOLEAN); break;
            case TA_OV_TRUE: word = ta_tag_prefix(TA_BOOLEAN) | UINT64_C(1); break;
            case TA_OV_DOUBLE: word = ta_get_u64(reload); break;
            case TA_OV_INT: word = (ta_binary64){.number = (double)ta_zigzag_decode32(ta_get_vu32(reload))}.bits; break;
            case TA_OV_STRING_HEAP: {
                uint32_t handle = ta_get_vu32(reload);
                if (!handle || handle > UINT32_C(0x80000000)) { reload->failed = true; return 0; }
                word = ta_tag_prefix(TA_STRING) | (UINT32_C(0) - handle);
                break;
            }
            case TA_OV_STRING_LITERAL: {
                uint32_t offset = ta_get_vu32(reload);
                if (offset > (uint32_t)INT32_MAX) { reload->failed = true; return 0; }
                word = ta_tag_prefix(TA_STRING) | offset;
                break;
            }
            case TA_OV_RECORD: {
                uint32_t handle = ta_get_vu32(reload);
                if (handle > (uint32_t)INT32_MAX) { reload->failed = true; return 0; }
                word = ta_tag_prefix(TA_RECORD) | handle;
                break;
            }
            case TA_OV_TAGGED: {
                uint8_t raw_kind = ta_get_u8(reload);
                uint32_t payload = (uint32_t)ta_zigzag_decode32(ta_get_vu32(reload));
                word = ta_tag_prefix(raw_kind) | payload;
                break;
            }
            default: reload->failed = true; return 0;
        }
    }
    if (!reload->bundle_count || ta_tag_kind(word) != TA_STRING) return word;
    return ta_pack_value(TA_STRING, ta_moved(reload, ta_unpack_scalar((ta_binary64){.bits = word}))).bits;
}

/* What a frame's lane holds: a value word (an i64 lane's, or an f64 lane's Number), an i32 lane's
 * reference or integer as a Number, or no known type (a register temporary, the value stack, a
 * driver's operands). */
enum { TA_LANE_VALUE, TA_LANE_I32, TA_LANE_UNTYPED };

/* A frame slot's local, in the function's locals (its type's lanes, then its declared locals), and its
 * lane. Register code's frame differs from those: a generic entry keeps the lanes before its last
 * dropped_lanes, then the callee, new.target and the count; its temporaries follow its locals; a wide
 * frame ends its window with its constants and has the rest of its locals past it, the frame's tail. */
static uint8_t ta_lane_of(const ta_prepared_function *function, uint32_t slot)
{
    if (function->continuation == TA_CONTINUATION_DRIVER || function->continuation == TA_CONTINUATION_BRIDGE ||
        function->continuation == TA_CONTINUATION_COMPILED) return TA_LANE_UNTYPED;
    uint32_t index = slot;
    if (function->bc != NULL) {
        uint32_t window = function->const_base + function->constant_count, tail = function->root_count - window;
        if (function->root_count > window) /* Wide: its window's locals, temporaries and constants, then the tail's locals. */
            index = slot >= window ? function->local_count - (function->root_count - slot) : slot < function->local_count - tail ? slot : UINT32_MAX;
        else if (slot >= function->local_count - function->dropped_lanes) index = UINT32_MAX; /* A temporary. */
        else if (slot + 3u >= function->type->count - function->dropped_lanes) index = slot + function->dropped_lanes;
    }
    if (index >= function->local_count) return TA_LANE_UNTYPED;
    return function->local_types[index] == TA_BOOLEAN ? TA_LANE_I32 : TA_LANE_VALUE;
}

/* A lane moved with the bundle whose literal it names: a tagged string, a raw reference not boxed yet
 * (ta_heap_root), or an i32 lane's reference; a Number of an untyped lane among the literals of a
 * bundle that moved is ambiguous. */
static uint64_t ta_lane(ta_reload *reload, uint64_t word, uint8_t lane)
{
    if (!reload->bundle_count || ta_tag_kind(word) != TA_NUMBER) return word;
    if (word <= UINT32_MAX && ta_linked_literal_ref((double)word)) return (uint64_t)ta_moved(reload, (double)word);
    ta_binary64 value = {.bits = word};
    double moved = ta_moved(reload, value.number);
    if (lane == TA_LANE_VALUE || moved == value.number) return word;
    if (lane == TA_LANE_I32) return (ta_binary64){.number = moved}.bits;
    reload->ambiguous = true;
    return word;
}

static uint64_t ta_get_lane(ta_reload *reload, uint8_t lane)
{
    return ta_lane(reload, ta_get_value(reload), lane);
}

/* A module the offload names: the program, the built-ins or a bundle's instance. */
static const ta_tinyscript_module *ta_get_module(ta_reload *reload)
{
    uint32_t id = ta_get_u32(reload);
    if (id == TA_MODULE_PROGRAM) return reload->state->session.program;
    if (id == TA_MODULE_BUILTINS) return &ta_builtins_module;
    if (id - TA_MODULE_LINKED < reload->bundle_count && id >= TA_MODULE_LINKED) return reload->bundles[id - TA_MODULE_LINKED].module;
    reload->failed = true;
    return NULL;
}

/* A frame's function, as ta_put_code wrote it. */
static const ta_prepared_function *ta_get_code(ta_reload *reload)
{
    uint8_t kind = ta_get_u8(reload);
    if (kind == TA_CODE_DRIVER) return &ta_driver_function;
    if (kind == TA_CODE_BRIDGE) return &ta_bridge_function;
    const ta_tinyscript_module *module = kind == TA_CODE_MODULE ? ta_get_module(reload) : NULL;
    uint32_t index = ta_get_u32(reload);
    if (module && index < module->function_count && !reload->failed) return &module->functions[index];
    reload->failed = true;
    return NULL;
}

typedef struct { size_t bytes, align; } ta_room_span;

/* count elements of size bytes from the session's heap, zeroed; failed when count is more than
 * the offload's bytes left could describe (each element takes one at least) or the heap is full. */
static void *ta_get_room(ta_reload *reload, ta_room_span span)
{
    if (reload->failed) return NULL;
    void *room = span.bytes ? ta_allocate(&reload->state->hot.managed, span.bytes, span.align) : NULL;
    if (span.bytes && !room) reload->failed = reload->full = true;
    else if (room) ta_zero(room, span.bytes);
    return room;
}

static void *ta_get_array(ta_reload *reload, uint64_t count, size_t size)
{
    if (count > (reload->input.length - reload->at) + 64 || count > SIZE_MAX / 2 / size) {
        reload->failed = true;
        return NULL;
    }
    return ta_get_room(reload, (ta_room_span){(size_t)count * size, 8});
}

static ta_key ta_get_key(ta_reload *reload)
{
    ta_key key = {.type = ta_get_u8(reload)};
    if (!key.type) return key;
    key.value = ta_get_double(reload);
    if (key.type == TA_STRING) key.value = ta_moved(reload, key.value);
    uint8_t flags = ta_get_u8(reload);
    key.immutable_binding = flags & 1;
    key.read_only = flags >> 1 & 1;
    key.permanent = flags >> 2 & 1;
    key.host_owned = flags >> 3 & 1;
    key.hidden = flags >> 4 & 1;
    key.private_name = flags >> 5 & 1;
    /* Bits, text and hash are made again from the value: text and digits view a string's or a
     * BigInt's payload. */
    if (!reload->failed && !ta_canonical_key(reload->state, &key)) reload->failed = true;
    return key;
}

static void ta_get_table(ta_reload *reload, ta_ordered_table *table)
{
    uint8_t flags = ta_get_u8(reload);
    *table = (ta_ordered_table){.mapped = flags & 1, .weak = flags >> 1 & 1, .dense = flags >> 2 & 1};
    bool ordinals = flags >> 3 & 1;
    table->properties = ta_get_vu32(reload);
    uint32_t capacity = ta_get_vu32(reload);
    table->used = ta_get_vu32(reload);
    table->size = ta_get_vu32(reload);
    table->last_ordinal = ta_get_vu64(reload);
    if (table->dense) {
        table->used = table->size;
        if (!table->mapped) return;
        table->capacity = table->size;
        table->values = ta_get_array(reload, table->size, sizeof *table->values);
        for (uint32_t i = 0; i < table->size && !reload->failed; ++i) table->values[i] = ta_get_value(reload);
        return;
    }
    if (capacity & (capacity - 1) || table->used > capacity || table->size > table->used ||
        (size_t)capacity > SIZE_MAX / sizeof *table->entries) {
        reload->failed = true;
        return;
    }
    table->capacity = capacity;
    if (!capacity) return;
    table->entries = ta_get_room(reload, (ta_room_span){(size_t)capacity * sizeof *table->entries, _Alignof(ta_key_entry)});
    table->buckets = ta_get_room(reload, (ta_room_span){(size_t)capacity * sizeof *table->buckets, _Alignof(uint32_t)});
    if (table->mapped) table->values = ta_get_room(reload, (ta_room_span){(size_t)capacity * sizeof *table->values, 8});
    if (ordinals) table->ordinals = ta_get_room(reload, (ta_room_span){(size_t)capacity * sizeof *table->ordinals, 8});
    for (uint32_t i = 0; i < table->used && !reload->failed; ++i) {
        ta_key key = ta_get_key(reload);
        if (table->mapped) table->values[i] = ta_get_value(reload);
        if (ordinals) table->ordinals[i] = ta_get_vu64(reload);
        if (reload->failed || !key.type) continue;
        /* Each slot back in its bucket: lookups find it, and iteration keeps the slots' order. */
        uint32_t bucket = key.hash & (capacity - 1);
        table->entries[i] = (ta_key_entry){.key = key, .hash = key.hash, .next = table->buckets[bucket]};
        table->buckets[bucket] = i + 1;
    }
}

static void ta_get_generator(ta_reload *reload, ta_generator_record *generator)
{
    generator->state = ta_get_u8(reload);
    generator->flags = ta_get_u8(reload);
    generator->depth = (uint16_t)ta_get_word(reload, 2);
    if (ta_get_u8(reload)) {
        uint32_t function = ta_get_u32(reload), position = ta_get_u32(reload), locals = ta_get_u32(reload);
        uint32_t values = ta_get_u32(reload), capacity = ta_get_u32(reload);
        int32_t linked = (int32_t)ta_get_u32(reload);
        if (locals > capacity || values > capacity - locals || capacity > reload->input.length) reload->failed = true;
        ta_generator_frame *frame = ta_get_room(reload, (ta_room_span){sizeof *frame + (size_t)capacity * sizeof *frame->slots,
            _Alignof(ta_generator_frame)});
        if (!frame) return;
        *frame = (ta_generator_frame){function, position, locals, values, capacity, linked};
        for (uint32_t i = 0; i < locals + values; ++i) frame->slots[i].bits = ta_get_lane(reload, TA_LANE_UNTYPED);
        generator->frame = frame;
    }
    if (ta_get_u8(reload)) {
        ta_async_generator_state *async = ta_get_room(reload, (ta_room_span){sizeof *async, _Alignof(ta_async_generator_state)});
        if (!async) return;
        async->head_value.bits = ta_get_value(reload);
        async->head_promise.bits = ta_get_value(reload);
        async->inner.bits = ta_get_value(reload);
        async->queue = ta_get_u32(reload);
        async->queue_head = ta_get_u32(reload);
        async->head_kind = ta_get_u8(reload);
        async->purpose = ta_get_u8(reload);
        async->flags = ta_get_u8(reload);
        generator->async_state = async;
    }
}

/* A string handle's units, which a String object and a typed array view. */
static ta_bytes ta_reloaded_units(ta_reload *reload, ta_binary64 string)
{
    ta_string_view view;
    if (ta_tag_kind(string.bits) == TA_STRING && ta_string_view_at(reload->state, ta_unpack_scalar(string), &view)) return view.units;
    reload->failed = true;
    return (ta_bytes){0};
}

static void ta_get_box(ta_reload *reload, ta_object *object)
{
    ta_record *record = object->value.ordinary.record;
    if (record->indices == TA_INDICES_STRING) {
        ta_string_box *box = (ta_string_box *)(void *)record;
        box->boxed.primitive.bits = ta_get_value(reload);
        bool immediate = ta_get_u8(reload);
        uint32_t length = ta_get_u32(reload);
        ta_bytes bytes = ta_get(reload, sizeof box->immediate);
        if (reload->failed) return;
        ta_copy(box->immediate, bytes.data, sizeof box->immediate);
        box->units = immediate ? (ta_bytes){box->immediate, length} : ta_reloaded_units(reload, box->boxed.primitive);
        if (box->units.length != length || length > (immediate ? sizeof box->immediate : SIZE_MAX)) reload->failed = true;
        return;
    }
    if (record->indices) {
        ta_byte_box *box = (ta_byte_box *)(void *)record;
        uint32_t length = ta_get_u32(reload);
        box->store = ta_get_u32(reload);
        box->offset = ta_get_u32(reload);
        box->buffer = ta_get_u32(reload);
        box->declared = ta_get_u32(reload);
        box->type = ta_get_u8(reload);
        uint8_t flags = ta_get_u8(reload);
        box->detached = flags & 1;
        box->tracking = flags >> 1 & 1;
        box->out_of_bounds = flags >> 2 & 1;
        box->immutable = flags >> 3 & 1;
        if (!length || reload->failed) return;
        /* The view is a stretch of its store's bytes. */
        ta_bytes store = ta_reloaded_units(reload, ta_pack_value(TA_STRING, -(double)box->store));
        if (box->offset > store.length || length > store.length - box->offset) reload->failed = true;
        else box->bytes = (ta_bytes){store.data + box->offset, length};
        return;
    }
    if (object->value.ordinary.boxed) {
        ((ta_boxed_record *)(void *)record)->primitive.bits = ta_get_value(reload);
        return;
    }
    switch (object->value.ordinary.brand) {
        case TA_BRAND_GENERATOR: ta_get_generator(reload, (ta_generator_record *)(void *)record); break;
        case TA_BRAND_DOMEXCEPTION: {
            ta_exception_box *box = (ta_exception_box *)(void *)record;
            box->name.bits = ta_get_value(reload);
            box->message.bits = ta_get_value(reload);
            break;
        }
        case TA_BRAND_TEXTDECODER: {
            ta_decoder_box *box = (ta_decoder_box *)(void *)record;
            box->decoder.code_point = ta_get_u32(reload);
            box->decoder.needed = ta_get_u8(reload);
            box->decoder.seen = ta_get_u8(reload);
            box->decoder.lower = ta_get_u8(reload);
            box->decoder.upper = ta_get_u8(reload);
            box->decoder.lead_byte = (int16_t)(uint16_t)ta_get_word(reload, 2);
            box->encoding = ta_get_u8(reload);
            uint8_t flags = ta_get_u8(reload);
            box->fatal = flags & 1;
            box->ignore_bom = flags >> 1 & 1;
            box->bom_seen = flags >> 2 & 1;
            box->do_not_flush = flags >> 3 & 1;
            break;
        }
        case TA_BRAND_ARRAYBUFFER: {
            ta_buffer_box *box = (ta_buffer_box *)(void *)record;
            box->store = ta_get_u32(reload);
            box->length = ta_get_u32(reload);
            box->max_length = ta_get_u32(reload);
            uint8_t flags = ta_get_u8(reload);
            box->detached = flags & 1;
            box->resizable = flags >> 1 & 1;
            box->immutable = flags >> 2 & 1;
            box->shared = flags >> 3 & 1;
            break;
        }
        case TA_BRAND_DATAVIEW: {
            ta_data_view_box *box = (ta_data_view_box *)(void *)record;
            box->buffer = ta_get_u32(reload);
            box->offset = ta_get_u32(reload);
            box->length = ta_get_u32(reload);
            box->tracking = ta_get_u8(reload);
            break;
        }
        case TA_BRAND_URL: {
            ta_url_box *box = (ta_url_box *)(void *)record;
            box->href.bits = ta_get_value(reload);
            box->params.bits = ta_get_value(reload);
            break;
        }
        case TA_BRAND_URLSEARCHPARAMS: {
            ta_params_box *box = (ta_params_box *)(void *)record;
            box->url.bits = ta_get_value(reload);
            box->list.bits = ta_get_value(reload);
            break;
        }
        case TA_BRAND_TEMPORAL: {
            ta_temporal_box *box = (ta_temporal_box *)(void *)record;
            for (unsigned i = 0; i < sizeof box->slots / sizeof box->slots[0]; ++i) box->slots[i] = ta_get_u64(reload);
            break;
        }
        case TA_BRAND_PROMISE: {
            ta_promise_record *promise = (ta_promise_record *)(void *)record;
            promise->result.bits = ta_get_value(reload);
            promise->reactions = ta_get_u32(reload);
            promise->state = ta_get_u8(reload);
            promise->handled = ta_get_u8(reload);
            promise->rejection_state = ta_get_u8(reload);
            break;
        }
        default: break;
    }
}

static const ta_record_shape *ta_get_shape(ta_reload *reload)
{
    const ta_tinyscript_executor *state = reload->state;
    const ta_tinyscript_module *program = state->session.program;
    uint64_t code = ta_get_vu64(reload);
    uint8_t domain = (uint8_t)(code & 3u);
    uint64_t raw_index = code >> 2;
    const ta_object *slot = NULL;
    if (reload->failed || raw_index > UINT32_MAX) {
        reload->failed = true;
        return NULL;
    }
    uint32_t index = (uint32_t)raw_index;
    if (domain == TA_SHAPE_LITERAL && index < program->layout_count) return program->literal_layouts[index];
    if (domain == TA_SHAPE_SESSION && index >= 1 && index <= state->hot.object_count) slot = ta_handle_slot(state, index);
    if (domain == TA_SHAPE_IMAGE && index >= 1 && index <= program->image.count) slot = program->image.top - index;
    if (slot && slot->kind == TA_OBJECT_LAYOUT) return slot->value.shape;
    reload->failed = true;
    return NULL;
}

static void ta_get_compact_record(ta_reload *reload, ta_object *object, uint32_t id)
{
    if (!reload->default_prototype) {
        reload->failed = true;
        return;
    }
    ta_record *record = ta_get_room(reload, (ta_room_span){sizeof *record, _Alignof(ta_record)});
    object->value.ordinary.record = record;
    if (!record) return;
    record->prototype.bits = reload->default_prototype;
    record->identity = id;
    record->field_count = TA_RECORD_SHAPED;
    const ta_record_shape *shape = ta_get_shape(reload);
    if (!shape) return;
    record->compact.shape = shape;
    if (shape->count > TA_SHAPE_INLINE)
        record->compact.overflow = ta_get_array(reload, ta_overflow_capacity(shape->count), sizeof(uint64_t));
    for (uint32_t i = 0; i < shape->count && !reload->failed; ++i) *ta_field_address(record, i) = ta_get_value(reload);
}

static void ta_get_record(ta_reload *reload, ta_object *object)
{
    object->value.ordinary.regexp = ta_get_vu32(reload);
    uint8_t flags = ta_get_u8(reload);
    object->value.ordinary.error = flags & 1;
    object->value.ordinary.boxed = flags >> 1 & 1;
    object->value.ordinary.raw_json = flags >> 2 & 1;
    object->value.ordinary.brand = ta_get_u8(reload);
    /* The payload's size and alignment by its kind, as the collector reads them. */
    ta_record probe = {.indices = ta_get_u8(reload)};
    if (probe.indices > TA_INDICES_BIGINT || object->value.ordinary.brand > TA_BRAND_SHADOW_REALM) reload->failed = true;
    object->value.ordinary.record = &probe;
    size_t align = object->value.ordinary.boxed ? _Alignof(ta_boxed_record) :
        object->value.ordinary.brand == TA_BRAND_GENERATOR ? _Alignof(ta_generator_record) : _Alignof(ta_record);
    ta_record *record = ta_get_room(reload, (ta_room_span){ta_record_size(object), align});
    object->value.ordinary.record = record;
    if (!record) return;
    record->indices = probe.indices;
    record->prototype.bits = ta_get_value(reload);
    record->identity = ta_get_vu32(reload);
    flags = ta_get_u8(reload);
    record->nonextensible = flags & 1;
    record->has_own_accessors = flags >> 1 & 1;
    record->builtin_namespace = flags >> 2 & 1;
    record->is_prototype = flags >> 3 & 1;
    record->field_count = ta_get_u8(reload);
    if (record->field_count == TA_RECORD_TABLE) {
        record->table = ta_get_room(reload, (ta_room_span){sizeof *record->table, _Alignof(ta_ordered_table)});
        if (record->table) ta_get_table(reload, record->table);
    } else if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = ta_get_shape(reload);
        if (!shape) return;
        record->compact.shape = shape;
        if (shape->count > TA_SHAPE_INLINE)
            record->compact.overflow = ta_get_array(reload, ta_overflow_capacity(shape->count), sizeof(uint64_t));
        for (uint32_t i = 0; i < shape->count && !reload->failed; ++i) *ta_field_address(record, i) = ta_get_value(reload);
    } else if (record->field_count <= TA_INLINE_FIELDS) {
        if (record->field_count == TA_INLINE_FIELDS)
            record->pairs = ta_get_room(reload, (ta_room_span){TA_INLINE_FIELDS * sizeof(ta_map_pair), _Alignof(ta_map_pair)});
        for (uint32_t i = 0; i < record->field_count && !reload->failed; ++i) {
            ta_map_pair *pair = &ta_record_pairs(record)[i];
            pair->key = ta_get_key(reload);
            pair->value = ta_get_value(reload);
        }
    } else reload->failed = true;
    if (!reload->failed) ta_get_box(reload, object);
}

/* A handle and its payload, into its slot, which the reload reserved. */
/* An array's prototype mark is not in the format: each array a reloaded record or array names as its
 * prototype is marked again, as ta_mark_prototype marked it when the link was made. */
static void ta_mark_reloaded_prototypes(ta_tinyscript_executor *state)
{
    for (uint32_t id = 1; id <= state->hot.object_count; ++id) {
        const ta_object *slot = ta_handle_slot(state, id);
        ta_binary64 parent = slot->kind == TA_OBJECT_RECORD ? slot->value.ordinary.record->prototype :
            slot->kind == TA_OBJECT_ARRAY ? slot->value.array->prototype : ta_pack_value(TA_VOID, 0);
        if (ta_tag_kind(parent.bits) == TA_ARRAY) ta_mark_prototype(state, parent);
    }
    /* Array.prototype and the iterator prototypes are implicit parents, named by no link. */
    uint32_t array_prototype = state->hot.well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE];
    if (array_prototype) ta_mark_prototype(state, ta_pack_value(TA_ARRAY, array_prototype));
    uint32_t base = state->hot.well_known[TA_WELL_KNOWN_ITERATOR_PROTOTYPE];
    if (base) ta_mark_prototype(state, ta_pack_value(TA_RECORD, base));
    for (unsigned family = 0; family < 5; ++family) {
        uint32_t species = state->hot.well_known[TA_WELL_KNOWN_ITERATOR_SPECIES + family];
        if (species) ta_mark_prototype(state, ta_pack_value(TA_RECORD, species));
    }
}

static void ta_get_object(ta_reload *reload, uint32_t *previous, unsigned rank)
{
    ta_tinyscript_executor *state = reload->state;
    uint32_t delta = ta_get_vu32(reload);
    if (reload->failed || !delta || delta > state->hot.object_count - *previous) {
        reload->failed = true;
        return;
    }
    uint32_t id = *previous + delta;
    *previous = id;
    if (ta_handle_slot(state, id)->kind != TA_OFFLOAD_UNSET) {
        reload->failed = true;
        return;
    }
    uint8_t header = ta_get_u8(reload);
    uint8_t kind = header & TA_OH_KIND_MASK;
    bool compact = (header & TA_OH_COMPACT) != 0;
    if (reload->failed || kind == TA_OBJECT_FREE || kind >= TA_OBJECT_SHARED || ta_object_rank(kind) != rank ||
        (compact && kind != TA_OBJECT_STRING && kind != TA_OBJECT_RECORD)) {
        reload->failed = true;
        return;
    }
    ta_object object = {.kind = kind, .nonextensible = (header & TA_OH_NONEXTENSIBLE) != 0};
    if (header & TA_OH_KEPT) object.kept_next = ta_get_vu32(reload);
    switch (object.kind) {
        case TA_OBJECT_BIGINT: {
            bool negative = ta_get_u8(reload);
            uint32_t count = ta_get_vu32(reload);
            ta_bigint *integer = count <= TA_BIGINT_LIMBS ? ta_get_room(reload, (ta_room_span){sizeof *integer + (size_t)count * 4, _Alignof(ta_bigint)}) : NULL;
            if (!integer) {
                reload->failed = true;
                break;
            }
            integer->negative = negative;
            integer->count = count;
            for (uint32_t i = 0; i < count; ++i) integer->limbs[i] = ta_get_u32(reload); /* Little-endian limbs. */
            object.value.bigint = integer;
            break;
        }
        case TA_OBJECT_STRING: {
            if (compact) {
                uint32_t chars = ta_get_vu32(reload);
                if (reload->failed || chars > UINT32_MAX / 2u) {
                    reload->failed = true;
                    break;
                }
                ta_bytes latin1 = ta_get(reload, chars);
                uint32_t length = chars * 2u;
                uint8_t *data = ta_get_room(reload, (ta_room_span){length, 1});
                if (!data) break;
                for (uint32_t i = 0; i < chars; ++i) {
                    data[2u * i] = latin1.data[i];
                    data[2u * i + 1u] = 0;
                }
                object.flags = TA_OBJECT_FLAT;
                object.value.string = (ta_string_prefix){.data = data, .length = length, .hash = 0};
            } else {
                uint32_t length = ta_get_vu32(reload);
                ta_bytes units = ta_get(reload, length);
                uint8_t *data = ta_get_room(reload, (ta_room_span){length, 1});
                if (!data) break;
                if (length) ta_copy(data, units.data, length);
                object.flags = TA_OBJECT_FLAT;
                object.value.string = (ta_string_prefix){.data = data, .length = length, .hash = 0};
            }
            break;
        }
        case TA_OBJECT_SYMBOL:
            object.value.symbol.description = ta_get_value(reload);
            object.value.symbol.registered = ta_get_u8(reload);
            object.value.symbol.private_kind = ta_get_u8(reload);
            object.value.symbol.brand = ta_get_vu32(reload);
            break;
        case TA_OBJECT_LAYOUT: {
            uint32_t identity = ta_get_vu32(reload), parent = ta_get_vu32(reload), count = ta_get_vu32(reload);
            uint32_t bucket_next = ta_get_vu32(reload), list_next = ta_get_vu32(reload);
            ta_record_shape *shape = count && count <= TA_SHAPE_FIELDS ?
                ta_get_room(reload, (ta_room_span){sizeof *shape + (size_t)count * sizeof(ta_key), _Alignof(ta_record_shape)}) : NULL;
            if (!shape) {
                reload->failed = true;
                break;
            }
            *shape = (ta_record_shape){identity, parent, count, bucket_next, list_next};
            for (uint32_t i = 0; i < count; ++i) shape->keys[i] = ta_get_key(reload);
            object.value.shape = shape;
            break;
        }
        case TA_OBJECT_TABLE:
            object.value.table = ta_get_room(reload, (ta_room_span){sizeof(ta_ordered_table), _Alignof(ta_ordered_table)});
            if (object.value.table) ta_get_table(reload, object.value.table);
            break;
        case TA_OBJECT_ARRAY: {
            ta_array *array = ta_get_room(reload, (ta_room_span){sizeof *array, _Alignof(ta_array)});
            if (!array) break;
            array->prototype.bits = ta_get_value(reload);
            array->length = ta_get_vu32(reload);
            uint8_t flags = ta_get_u8(reload);
            array->nonextensible = flags & 1;
            array->length_read_only = flags >> 1 & 1;
            array->has_own_accessors = flags >> 2 & 1;
            array->descriptor_log = flags >> 3 & 1;
            array->is_prototype = false; /* Marked again from the prototypes reloaded (ta_mark_reloaded_prototypes). */
            array->concat_high = ta_get_vu32(reload);
            ta_ordered_table elements;
            ta_get_table(reload, &elements);
            if (elements.dense) {
                array->values = elements.values;
                array->count = array->capacity = elements.size;
            } else {
                array->sparse = ta_get_room(reload, (ta_room_span){sizeof *array->sparse, _Alignof(ta_ordered_table)});
                if (array->sparse) *array->sparse = elements;
            }
            object.value.array = array;
            break;
        }
        case TA_OBJECT_ITERATOR: {
            ta_iterator *iterator = ta_get_room(reload, (ta_room_span){sizeof *iterator, _Alignof(ta_iterator)});
            if (!iterator) break;
            iterator->table.after = ta_get_vu64(reload);
            iterator->table.hint = ta_get_vu32(reload);
            iterator->current = ta_get_value(reload);
            iterator->receiver = ta_get_double(reload);
            iterator->index = ta_get_value(reload);
            iterator->source = ta_get_u8(reload);
            iterator->mode = ta_get_u8(reload);
            if (iterator->source == TA_STRING || iterator->source == TA_REGEXPSTRING) iterator->receiver = ta_moved(reload, iterator->receiver);
            uint8_t flags = ta_get_u8(reload);
            iterator->done = flags & 1;
            iterator->array_like = flags >> 1 & 1;
            iterator->properties = ta_get_vu32(reload);
            object.value.iterator = iterator;
            break;
        }
        case TA_OBJECT_RECORD:
            if (compact) ta_get_compact_record(reload, &object, id);
            else ta_get_record(reload, &object);
            break;
        case TA_OBJECT_CELL: object.value.cell = ta_get_value(reload); break;
        case TA_OBJECT_CLOSURE: {
            uint32_t function = ta_get_u32(reload), capacity = ta_get_vu32(reload), count = ta_get_vu32(reload);
            uint32_t properties = ta_get_vu32(reload);
            if (count > capacity || capacity > reload->input.length - reload->at) {
                reload->failed = true;
                break;
            }
            ta_closure *closure = ta_get_room(reload, (ta_room_span){sizeof *closure + (size_t)capacity * sizeof(uint32_t),
                _Alignof(ta_closure)});
            if (!closure) {
                reload->failed = true;
                break;
            }
            *closure = (ta_closure){function, capacity, count, properties};
            bool linked = (function & TA_LINKED_FLAG) && capacity >= 2;
            for (uint32_t i = 0; i < capacity - (linked ? 2u : 0u); ++i) closure->cells[i] = ta_get_vu32(reload);
            if (linked) {
                uint64_t bits = (uint64_t)(uintptr_t)ta_get_module(reload);
                closure->cells[capacity - 2] = (uint32_t)bits;
                closure->cells[capacity - 1] = (uint32_t)(bits >> 32);
            }
            object.value.closure = closure;
            break;
        }
        case TA_OBJECT_WEAK_REF:
            object.value.weak_ref.target = ta_get_value(reload);
            object.value.weak_ref.properties = ta_get_vu32(reload);
            break;
        case TA_OBJECT_BOUND_FUNCTION: {
            uint64_t target = ta_get_value(reload), receiver = ta_get_value(reload);
            uint32_t properties = ta_get_vu32(reload), count = ta_get_vu32(reload);
            ta_bound_function *bound = count <= reload->input.length ?
                ta_get_room(reload, (ta_room_span){sizeof *bound + (size_t)count * sizeof(ta_binary64), _Alignof(ta_bound_function)}) : NULL;
            if (!bound) {
                reload->failed = true;
                break;
            }
            *bound = (ta_bound_function){{.bits = target}, {.bits = receiver}, properties, count};
            for (uint32_t i = 0; i < count; ++i) bound->arguments[i].bits = ta_get_value(reload);
            object.value.bound = bound;
            break;
        }
        case TA_OBJECT_ACCESSOR:
            object.value.accessor.get.bits = ta_get_value(reload);
            object.value.accessor.set.bits = ta_get_value(reload);
            break;
        case TA_OBJECT_NAMESPACE: object.value.namespace_index = ta_get_vu32(reload); break;
        case TA_OBJECT_PROXY:
            object.value.proxy.target.bits = ta_get_value(reload);
            object.value.proxy.handler.bits = ta_get_value(reload);
            break;
        default: reload->failed = true; break;
    }
    if (!reload->failed) *ta_handle_slot(state, id) = object;
}

/* The cache of each realm the session has (its own only, without guest realms), index-th. */
static uint32_t ta_reload_regexp_cache(ta_tinyscript_executor *state, uint32_t index)
{
    return ta_guest_realm_well_known(state, (ta_guest_realm_query){index, TA_WELL_KNOWN_REGEXP_CACHE});
}

/* The reloaded RegExps: every program made at run time checked, in each realm's cache and in every
 * RegExp, with scratch only when one was made (the engine's free tail, or a block of its allocator's
 * as large as the largest check needs), then each cache's notes cleared. */
static ta_tinyscript_status ta_reload_regexps(const ta_reload *reload)
{
    ta_tinyscript_executor *state = reload->state;
    uint32_t realms = ta_guest_realm_count(state);
    if (!realms) realms = 1;
    ta_regexp_reload check = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    for (uint32_t pass = 0; pass < 2 && status == TA_TINYSCRIPT_OK; ++pass) {
        uint8_t *block = NULL;
        if (pass) {
            if (!check.room) break;
            uintptr_t aligned = ((uintptr_t)state->rest_top + 7u) & ~(uintptr_t)7u;
            if (state->rest_top && aligned <= (uintptr_t)state->rest_end && (uintptr_t)state->rest_end - aligned >= check.room)
                check.scratch = (ta_buffer){(uint8_t *)aligned, (uintptr_t)state->rest_end - aligned, 0};
            else if (state->allocator.allocate && (block = state->allocator.allocate(state->allocator.context, check.room, 8)) != NULL)
                check.scratch = (ta_buffer){block, check.room, 0};
            else return TA_TINYSCRIPT_LIMIT;
        }
        for (uint32_t realm = 0; realm <= realms && status == TA_TINYSCRIPT_OK; ++realm) {
            /* Realm by realm, then (past the last) every RegExp made at run time. */
            check.cache = realm < realms ? ta_reload_regexp_cache(state, realm) : 0;
            if (realm == realms || check.cache) status = ta_regexp_reload_programs(state, &check);
        }
        if (block) state->allocator.release(state->allocator.context, block, check.room);
    }
    for (uint32_t realm = 0; realm < realms && status == TA_TINYSCRIPT_OK; ++realm) {
        uint32_t cache = ta_reload_regexp_cache(state, realm);
        if (cache) status = ta_regexp_reload_notes(state, cache);
    }
    return status;
}

static ta_tinyscript_status ta_reload_refuse(ta_tinyscript_diagnostic *diagnostic, ta_tinyscript_status status, const char *message)
{
    if (diagnostic) *diagnostic = (ta_tinyscript_diagnostic){.message = message};
    return status;
}

static bool ta_same(ta_bytes left, const uint8_t *right)
{
    uint8_t difference = 0;
    for (size_t i = 0; i < left.length; ++i) difference |= (uint8_t)(left.data[i] ^ right[i]);
    return !difference;
}

/* The bundled linked images, each made again on this engine's compile cache and linked to the
 * session: an engine without one does not fit the offload; one without room is LIMIT. */
static void ta_get_bundles(ta_reload *reload)
{
    ta_tinyscript_executor *state = reload->state;
    uint32_t count = ta_get_u32(reload);
    if (!count || reload->failed) return;
    reload->bundles = ta_get_array(reload, count, sizeof *reload->bundles);
    for (uint32_t i = 0; i < count && !reload->failed; ++i) {
        ta_linked_bundle bundle = {0};
        bundle.key = ta_get(reload, ta_get_u32(reload));
        bundle.image = ta_get(reload, ta_get_u32(reload));
        bundle.literal_base = ta_get_u32(reload);
        bundle.data_length = ta_get_u32(reload);
        bundle.first_line_shift = ta_get_u32(reload);
        bundle.function_count = ta_get_u32(reload);
        bundle.guest_realm = (uint16_t)ta_get_word(reload, 2);
        if (reload->failed) return;
        ta_linked_restored restored = {0};
        ta_tinyscript_status status = ta_linked_restore(state, &bundle, &restored);
        if (status != TA_TINYSCRIPT_OK) {
            reload->failed = true;
            reload->full = status == TA_TINYSCRIPT_LIMIT;
            return;
        }
        reload->bundles[i] = (struct ta_reload_bundle){restored.module, bundle.literal_base, restored.base, bundle.data_length};
        reload->bundle_count = i + 1;
    }
}

/* What a run left, as ta_put_run wrote it: its values, the executor's state of the run, and its
 * frames, pushed again with their locals. */
static void ta_get_run(ta_reload *reload)
{
    ta_tinyscript_executor *state = reload->state;
    ta_hot_state *hot = &state->hot;
    hot->pending_error = ta_get_u32(reload);
    hot->pending = ta_get_u32(reload);
    hot->importing_data = ta_get_u8(reload);
    uint32_t values = ta_get_u32(reload);
    if (values > TA_VALUE_DEPTH) reload->failed = true;
    for (uint32_t i = 0; i < values && !reload->failed; ++i) hot->values[i].bits = ta_get_value(reload);
    hot->value_count = reload->failed ? 0 : values;
    state->session.module = ta_get_module(reload);
    state->session.effect.request = ta_get_u64(reload);
    state->session.effect.instructions = ta_get_u64(reload);
    state->session.pending_intrinsic = ta_get_u32(reload);
    state->session.linked_import = ta_get_u32(reload);
    state->session.call_overflow = ta_get_u32(reload);
    state->session.effect_truth_result = ta_get_u8(reload);
    state->session.effect_result = ta_get_value(reload);
    state->session.effect_date_result = ta_get_u8(reload);
    state->session.effect_intl_result = ta_get_u8(reload);
    state->session.effect_atomics = ta_get_u8(reload);
    state->session.resume_kind = ta_get_u32(reload);
    state->session.promise_jobs = ta_get_u32(reload);
    state->session.promise_head = ta_get_u32(reload);
    state->session.pending_requests = ta_get_u32(reload);
    state->session.promise_draining = ta_get_u8(reload);
    /* On an engine that does not report rejections, none is queued: the tracker stays, unread. */
    state->session.rejections_queued = ta_get_u8(reload) && state->track_rejections;
    state->session.compile_vet = ta_get_u8(reload);
    state->session.compile_vet_failed = ta_get_u32(reload);
    state->session.fuel_credit = ta_get_u32(reload);
    uint32_t frames = ta_get_u32(reload);
    /* An engine that allows fewer frames than the run has does not fit it. */
    uint32_t limit = state->frame_limit ? state->frame_limit : TA_FRAME_DEFAULT_LIMIT;
    if (reload->failed || frames > limit || frames > reload->input.length - reload->at) {
        reload->failed = true;
        return;
    }
    ta_clear_frames(state);
    for (uint32_t i = 0; i < frames && !reload->failed; ++i) {
        const ta_prepared_function *function = ta_get_code(reload);
        if (!function) return;
        ta_frame *frame = ta_push_frame(state, function->frame_width);
        if (!frame) {
            reload->failed = reload->full = true;
            return;
        }
        frame->function = function;
        frame->position = ta_get_u32(reload);
        frame->generator = ta_get_u32(reload);
        frame->value_base = ta_get_u32(reload);
        frame->truth_result = ta_get_u8(reload);
        frame->return_mode = ta_get_u8(reload);
        frame->guest_realm = (uint16_t)ta_get_word(reload, 2);
        if (frame->value_base > hot->value_count) reload->failed = true;
        /* Register code's constants are its function's, here the instance's at its literal base. */
        for (uint32_t j = 0; j < function->frame_width && !reload->failed; ++j) {
            if (function->continuation == TA_CONTINUATION_BRIDGE && j == 0) frame->locals[j].bits = (uint64_t)(uintptr_t)ta_get_module(reload);
            else if (j - function->const_base < function->constant_count) frame->locals[j].number = function->constants[j - function->const_base];
            else frame->locals[j].bits = ta_get_lane(reload, ta_lane_of(function, j));
        }
    }
    /* The value stack has no types: its lanes are read as untyped ones. */
    for (uint32_t at = 0; at < hot->value_count && !reload->failed; ++at) hot->values[at].bits = ta_lane(reload, hot->values[at].bits, TA_LANE_UNTYPED);
    if (reload->ambiguous) reload->failed = reload->full = true;
}

/* The session's state past its handles, into the executor, which the reload opened it on. */
static void ta_get_state(ta_reload *reload)
{
    ta_tinyscript_executor *state = reload->state;
    const ta_tinyscript_module *program = state->session.program;
    ta_hot_state *hot = &state->hot;
    ta_get_bundles(reload);
    hot->status = ta_get_u8(reload);
    state->session.result_type = ta_get_u8(reload);
    state->session.effect.has_result = ta_get_u8(reload);
    state->session.result_bits = ta_get_value(reload);
    state->session.effect.number = ta_get_double(reload);
    state->session.next_request = ta_get_u64(reload);
    uint32_t flags = ta_get_u32(reload);
    hot->has_read_only_fields = flags & 1;
    hot->has_read_only_index = flags >> 1 & 1;
    hot->has_guest_accessors = flags >> 2 & 1;
    hot->builtins_patched = flags >> 3 & 1;
    hot->has_proxies = flags >> 4 & 1;
    hot->has_prototype_proxies = flags >> 5 & 1;
    hot->has_prototype_accessors = hot->has_guest_accessors; /* Not kept: assumed wherever a guest accessor is. */
    ta_refresh_shared_epoch(state);
    state->session.host_globals = flags >> 6 & 1;
    state->session.started = flags >> 7 & 1;
    state->session.fresh = flags >> 8 & 1;
    hot->read_only_mask = ta_get_u32(reload);
    state->session.initializing = ta_get_u32(reload);
    state->session.nonextensible_natives = ta_get_u32(reload);
    state->session.overrides = ta_get_u32(reload);
    state->session.layout_head = ta_get_u32(reload);
    state->session.kept_head = ta_get_u32(reload);
    uint16_t guest_realm = (uint16_t)ta_get_word(reload, 2);
    uint32_t root = ta_get_vu32(reload);
    const ta_image_heap *image = &program->image;
    reload->default_prototype = root ? ta_pack_value(TA_RECORD, root).bits :
        image->root ? ta_record_ref(image->root).bits : 0;
    if (ta_get_vu32(reload) != image->session_well_known_count) reload->failed = true;
    for (uint32_t i = 0; i < image->session_well_known_count && !reload->failed; ++i)
        hot->well_known[image->session_well_known[i]] = ta_get_vu32(reload);
    for (uint32_t i = 0; i < state->session.slot_count && !reload->failed; ++i) state->session.slots[i].bits = ta_get_value(reload);
    if (ta_get_vu32(reload) != program->mutable_globals) reload->failed = true;
    for (uint32_t i = 0; i < program->mutable_globals && !reload->failed; ++i) state->session.globals[i].bits = ta_get_value(reload);
    uint32_t pages = ta_get_vu32(reload);
    if (reload->failed || (pages && !program->memory_writable) || (program->memory_writable && pages < state->session.pages)) {
        reload->failed = true;
        return;
    }
    if (pages > state->session.pages && !ta_grow_memory(state, pages - state->session.pages)) {
        reload->failed = reload->full = true;
        return;
    }
    for (uint32_t page = 0; page < pages && !reload->failed; ++page) {
        uint8_t *bytes = state->session.workspace_end - (size_t)(page + 1) * TA_PAGE_BYTES;
        if (ta_get_u8(reload)) {
            ta_bytes data = ta_get(reload, TA_PAGE_BYTES);
            if (!reload->failed) ta_copy(bytes, data.data, TA_PAGE_BYTES);
        } else ta_zero(bytes, TA_PAGE_BYTES);
    }
    /* Every handle's slot, reserved at once, then filled: strings, BigInts and symbols, then layouts,
     * then the rest, so keys and layouts resolve as they are read. Free slots are omitted and rebuilt. */
    uint32_t count = ta_get_vu32(reload);
    if (reload->failed || count >= TA_IMAGE_BASE || (size_t)count > SIZE_MAX / sizeof(ta_object)) {
        reload->failed = true;
        return;
    }
    if (!ta_arena_lower_top(&hot->managed, (size_t)count * sizeof(ta_object))) {
        reload->failed = reload->full = true;
        return;
    }
    hot->object_count = count;
    for (uint32_t id = 1; id <= count; ++id) *ta_handle_slot(state, id) = (ta_object){.kind = TA_OFFLOAD_UNSET};
    for (unsigned rank = 0; rank < 3 && !reload->failed; ++rank) {
        uint32_t rank_count = ta_get_vu32(reload);
        if (reload->failed || rank_count > count || rank_count > (reload->input.length - reload->at) / 2u) {
            reload->failed = true;
            return;
        }
        uint32_t previous = 0;
        for (uint32_t i = 0; i < rank_count && !reload->failed; ++i) ta_get_object(reload, &previous, rank);
    }
    if (reload->failed) return;
    /* Rebuild the free list high-to-low from untouched slots, matching ta_heap_apply. */
    hot->free_head = 0;
    for (uint32_t id = count; id > 0; --id) {
        ta_object *slot = ta_handle_slot(state, id);
        if (slot->kind == TA_OFFLOAD_UNSET) {
            *slot = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = hot->free_head};
            hot->free_head = id;
        }
    }
    ta_mark_reloaded_prototypes(state);
    if (ta_get_u8(reload)) {
        state->session.symbols = ta_get_room(reload, (ta_room_span){sizeof *state->session.symbols, _Alignof(ta_ordered_table)});
        if (state->session.symbols) ta_get_table(reload, state->session.symbols);
    }
    if (reload->failed) return;
    if (!root) hot->root = image->root;
    else if (root <= count && ta_handle_slot(state, root)->kind == TA_OBJECT_RECORD) hot->root = ta_handle_slot(state, root)->value.ordinary.record;
    else reload->failed = true;
    ta_get_run(reload);
    /* A session with guest realms finds their functions' realms through the engine's compile cache,
     * which made them (ta_guest_realm_open). */
    if (!reload->failed && ta_guest_realm_count(state)) {
        ta_tinyscript_status ready = ta_linked_ready(state);
        if (ready != TA_TINYSCRIPT_OK) reload->failed = true, reload->full = ready == TA_TINYSCRIPT_LIMIT;
    }
    /* The realm a bridge entered, as ta_swap_in enters it again. */
    if (!reload->failed && guest_realm && !ta_guest_realm_switch(state, guest_realm)) reload->failed = true;
}

ta_tinyscript_status ta_tinyscript_session_reload(const ta_tinyscript_reload_request *request,
                                                  ta_tinyscript_session **session,
                                                  ta_tinyscript_diagnostic *diagnostic)
{
    if (!session) return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "no session to reload into");
    *session = NULL;
    if (!request || !request->program || !request->engine || request->flags || (request->image.length && !request->image.data))
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "a reload request needs a program, an engine and an offload");
    ta_bytes image = request->image;
    const ta_tinyscript_module *program = request->program;
    /* The session is made over the workspace, the engine's memory and its buffers while the offload
     * is read: none may hold the offload's bytes. */
    const ta_tinyscript_executor *engine_state = request->engine;
    ta_buffer offload_bytes = {(uint8_t *)(uintptr_t)image.data, image.length, 0};
    if (ta_overlaps(offload_bytes, request->workspace.data, request->workspace.capacity) ||
        ta_overlaps(offload_bytes, engine_state, sizeof *engine_state) ||
        ta_overlaps(offload_bytes, engine_state->host_packet.data, engine_state->host_packet.capacity) ||
        ta_overlaps(offload_bytes, engine_state->host_scratch.data, engine_state->host_scratch.capacity) ||
        ta_overlaps(offload_bytes, engine_state->rest_base, (size_t)(engine_state->rest_end - engine_state->rest_base)))
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "the offload overlaps the memory the session is made in");
    ta_reload header = {.input = image};
    if (image.length < TA_OFFLOAD_HEADER + TA_DIGEST_BYTES || ta_get_u32(&header) != TA_OFFLOAD_MAGIC)
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "not a session offload");
    if (ta_get_u32(&header) != TA_OFFLOAD_VERSION)
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_STALE, "an offload of another format version");
    bool keyed = ta_get_u32(&header) & TA_OFFLOAD_KEYED;
    ta_bytes abi = ta_get(&header, TA_DIGEST_BYTES), hash = ta_get(&header, TA_DIGEST_BYTES);
    ta_bytes key_check = ta_get(&header, TA_OFFLOAD_KEY_CHECK);
    uint8_t check[TA_OFFLOAD_KEY_CHECK];
    ta_scope_check(request->scope_key, check);
    if (keyed != (request->scope_key != NULL) || !ta_same(key_check, check))
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_STALE, "an offload made under another scope key");
    ta_bytes body = {image.data, image.length - TA_DIGEST_BYTES};
    ta_digest trailer;
    ta_offload_trailer(request->scope_key, body, &trailer);
    if (!ta_same((ta_bytes){image.data + body.length, TA_DIGEST_BYTES}, trailer.bytes))
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "the offload's bytes are damaged");
    /* The program first: the runtime ABI hash covers its image heap, so another program's differs too. */
    if (!ta_same(hash, program->program_hash.bytes))
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_STALE, "an offload of another program");
    ta_digest runtime;
    ta_runtime_abi_hash(program, &runtime);
    if (!ta_same(abi, runtime.bytes))
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_STALE, "an offload made by another build of the runtime");
    /* What the session opens with: its slots, its input and its arguments. */
    ta_reload reload = {.input = body, .at = TA_OFFLOAD_HEADER};
    uint32_t slot_count = ta_get_u32(&reload);
    ta_bytes input = {0};
    if (ta_get_u8(&reload)) input = ta_get(&reload, ta_get_u32(&reload));
    size_t arguments_at = reload.at;
    uint32_t argument_count = ta_get_u32(&reload);
    for (uint32_t i = 0; i < argument_count && !reload.failed; ++i) ta_get(&reload, ta_get_u32(&reload));
    if (reload.failed) return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "the offload's bytes are damaged");
    if (request->slot_count && request->slot_count != slot_count)
        return ta_reload_refuse(diagnostic, TA_TINYSCRIPT_INVALID, "the offload has another slot count");
    ta_tinyscript_executor *engine = request->engine;
    ta_tinyscript_invocation *previous = engine->current;
    ta_linked_mark mark = ta_linked_reload_begin(engine);
    ta_tinyscript_session_request open = {.program = program, .engine = engine, .workspace = request->workspace,
        .slot_count = slot_count, .time_zone = request->time_zone, .input = input};
    ta_tinyscript_status status = ta_session_open_owned(&open,
        (ta_bytes){image.data + arguments_at, reload.at - arguments_at}, session);
    if (status == TA_TINYSCRIPT_OK) {
        reload.state = (*session)->executor;
        ta_get_state(&reload);
        if (!reload.failed && reload.at != reload.input.length) reload.failed = true;
        status = reload.failed ? reload.full ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_INVALID : ta_reload_regexps(&reload);
        if (status == TA_TINYSCRIPT_OK) {
            ta_session_reloaded(reload.state);
            ta_linked_reload_end(engine, mark, true);
            return TA_TINYSCRIPT_OK;
        }
        ta_tinyscript_session_close(*session);
        *session = NULL;
    }
    ta_linked_reload_end(engine, mark, false);
    /* Nothing on the engine changed: the session it ran runs again. */
    if (previous && engine->current != previous) ta_swap_in(previous);
    return ta_reload_refuse(diagnostic, status, reload.ambiguous ?
        "code compiled at run time must move on this engine, and a paused lane without a type holds a number among its literals" :
        status == TA_TINYSCRIPT_LIMIT ? "no room for the reloaded session" : "the offload does not fit this program or request");
}
