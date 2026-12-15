/* Atomics' host requests (the host protocol, d-shared-memory): Atomics.wait, waitAsync and
 * notify on shared memory ask the host, which keeps the waiters and compares an element with the
 * expected value under its waiter table's lock. Apart from atomics.c because a request reaches the
 * executor's effect, which built-ins do not see. */
#include "runtime.h"

static const char *const ta_atomics_methods[] = {"", "atomics.wait", "atomics.waitAsync", "atomics.notify"};

bool ta_atomics_ask_host(ta_tinyscript_executor *state, const ta_atomics_request *request)
{
    if (!state->host_packet.data)
        return ta_unsupported(state, "Atomics.wait, waitAsync and notify on shared memory need host buffers");
    bool queued = request->method == TA_ATOMICS_WAITASYNC;
    /* waitAsync's async request takes the next id, its sync request the one after; an async id past
     * 2^32 - 1 has no key in the pending table. */
    if (state->session.next_request >= (queued ? UINT32_MAX : UINT64_MAX)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t async = state->session.next_request, id = queued ? async + 1 : async;
    ta_bytes method = ta_text(ta_atomics_methods[request->method]);
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false, false};
    ta_wire_prefix(&writer, &(ta_wire_head){4, TA_WIRE_REQUEST, id});
    ta_cbor_head(&writer, TA_CBOR_TEXT, method.length);
    ta_write(&writer, method);
    ta_cbor_head(&writer, TA_CBOR_ARRAY, 1u + request->count + (queued ? 1u : 0u));
    ta_cbor_head(&writer, TA_CBOR_TAG, TA_CBOR_TAG_SHARED);
    ta_cbor_head(&writer, TA_CBOR_ARRAY, 1);
    ta_cbor_head(&writer, TA_CBOR_UNSIGNED, request->block);
    if (writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (uint32_t i = 0; i <= request->count; ++i) {
        if (i == request->count && !queued) break;
        ta_binary64 value = i < request->count ? request->values[i] : ta_pack_value(TA_NUMBER, (double)async);
        ta_tinyscript_status status = ta_export_cbor(state, (ta_cbor_export){value, state->host_scratch, true, false}, &packet);
        if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    }
    if (queued && !ta_pending_add(state, async, request->settle)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->session.next_request = id + 1;
    state->session.pending_intrinsic = TA_INTRINSIC_HOST_REQUEST;
    state->session.effect_atomics = request->method;
    state->session.effect = (ta_tinyscript_outcome){.request = id, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_EFFECT);
}

/* Which of the answers a reply's value is, or -1 for none (or no string). */
static int ta_atomics_answer(const ta_tinyscript_executor *state, ta_binary64 value, const char *const answers[3])
{
    ta_string_view view;
    if (ta_tag_kind(value.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(value), &view)) return -1;
    for (int i = 0; i < 3; ++i)
        if (ta_equals_ascii(view.units, ta_text(answers[i]))) return i;
    return -1;
}

bool ta_atomics_result(ta_tinyscript_executor *state, bool queued, ta_binary64 *value)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    static const char *const names[] = {"async", "value"};
    const ta_binary64 fields[2] = {ta_pack_value(TA_BOOLEAN, queued), *value};
    for (unsigned i = 0; i < 2; ++i) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text(names[i])) || !ta_property_key(state, ta_pop_slot(state), &key) ||
            !ta_put_data_field(state, ta_new_record_at(state, handle), &(ta_map_pair){.key = key, .value = fields[i].bits})) return false;
    }
    *value = ta_pack_value(TA_RECORD, handle);
    return true;
}

ta_tinyscript_status ta_atomics_reply(ta_tinyscript_executor *state, ta_binary64 *value)
{
    static const char *const waited[3] = {"ok", "not-equal", "timed-out"}, *const queued[3] = {"async", "not-equal", "timed-out"};
    uint8_t method = state->session.effect_atomics;
    if (method == TA_ATOMICS_NOTIFY) {
        double woken = value->number;
        return ta_tag_kind(value->bits) == TA_NUMBER && woken >= 0 && woken <= 9007199254740991.0 && woken == (double)(uint64_t)woken ?
            TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
    }
    int answer = ta_atomics_answer(state, *value, method == TA_ATOMICS_WAIT ? waited : queued);
    if (answer < 0) return TA_TINYSCRIPT_INVALID;
    if (method == TA_ATOMICS_WAIT) return TA_TINYSCRIPT_OK;
    /* waitAsync: its async request's id is the one before the parked request's, and its entry in
     * pending_requests holds [resolve, reject, promise]. "async" gives the promise, which the async
     * reply fulfills; the others drop the async request. */
    if (!state->session.pending_requests) return TA_TINYSCRIPT_INVALID;
    ta_ordered_table *pending = ta_handle_slot(state, state->session.pending_requests)->value.table;
    ta_key key = ta_index_key((double)(state->session.effect.request - 1));
    uint64_t settle;
    if (!ta_map_get(pending, &key, &settle)) return TA_TINYSCRIPT_INVALID;
    if (answer == 0) {
        const ta_array *functions = ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = settle}));
        if (!functions || functions->length < 3) return TA_TINYSCRIPT_TRAP;
        value->bits = ta_array_element(state, functions, 2);
    }
    uint32_t parked = state->hot.status;
    if (!ta_atomics_result(state, answer == 0, value)) {
        state->hot.status = parked;
        return TA_TINYSCRIPT_LIMIT;
    }
    if (answer != 0) {
        if (ta_map_delete(pending, &key, &state->hot.managed) < 0) return TA_TINYSCRIPT_LIMIT;
        if (pending->size == 0) state->session.pending_requests = 0;
    }
    return TA_TINYSCRIPT_OK;
}
