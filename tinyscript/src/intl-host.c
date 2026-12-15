/* Intl's host requests (the host protocol): intl.localeData asks the host for a locale's data,
 * intl.timeZone for a time zone's rules and intl.calendarData for a calendar's years, when an Intl
 * or Temporal call needs one it has not cached; the call is parked until the reply, which is cached
 * (a null too) and the call made again (builtin-intl.c). Apart from builtin-intl.c because a
 * request reaches the executor's effect, which built-ins do not see. */
#include "runtime.h"

bool ta_intl_ask_host(ta_tinyscript_executor *state, ta_bytes tag)
{
    if (!state->host_packet.data) return true;
    if (state->session.next_request == UINT64_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* "tz:" and a name asks intl.timeZone for the zone; "tz:" alone, for the host's default zone.
     * "ca:" and a calendar's identifier asks intl.calendarData for its table of years. */
    bool zone = tag.length >= 3 && tag.data[0] == 't' && tag.data[1] == 'z' && tag.data[2] == ':';
    bool calendar = tag.length >= 3 && tag.data[0] == 'c' && tag.data[1] == 'a' && tag.data[2] == ':';
    ta_bytes method = ta_text(zone ? "intl.timeZone" : calendar ? "intl.calendarData" : "intl.localeData");
    if (zone || calendar) tag = (ta_bytes){tag.data + 3, tag.length - 3};
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false, false};
    ta_wire_prefix(&writer, &(ta_wire_head){4, TA_WIRE_REQUEST, state->session.next_request});
    ta_cbor_head(&writer, TA_CBOR_TEXT, method.length);
    ta_write(&writer, method);
    ta_cbor_head(&writer, TA_CBOR_ARRAY, 1);
    if (zone && !tag.length) ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    else {
        ta_cbor_head(&writer, TA_CBOR_TEXT, tag.length);
        ta_write(&writer, tag);
    }
    if (writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->session.pending_intrinsic = TA_INTRINSIC_HOST_REQUEST;
    state->session.effect_intl_result = true;
    state->session.effect = (ta_tinyscript_outcome){.request = state->session.next_request++, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_EFFECT);
}

bool ta_intl_replaying(const ta_tinyscript_executor *state)
{
    return state->replay != NULL && state->replay->journal != 0;
}

/* The parked call on the stack, made again as a native call: its window pushed as a call
 * instruction's, replayed by the replay driver at the top when it was that driver's retry. */
static bool ta_intl_call_again(ta_tinyscript_executor *state)
{
    ta_binary64 parked = state->hot.values[--state->hot.value_count];
    const ta_array *call = ta_array_at(state, ta_unpack_scalar(parked));
    const uint64_t *values = ta_array_slots(call);
    uint32_t count = call->count - 5;
    bool construct = ta_tag_kind(values[2]) == TA_BOOLEAN && (uint32_t)values[2];
    bool replayed = ta_tag_kind(values[4]) == TA_BOOLEAN && (uint32_t)values[4];
    /* Pushing allocates nothing, so the array stays where it is while its values are copied. */
    if ((construct && !ta_push_slot(state, ta_pack_value(TA_VOID, 0))) || !ta_push_slot(state, (ta_binary64){.bits = values[1]}) ||
        !ta_push_slot(state, (ta_binary64){.bits = values[0]})) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (!ta_push_slot(state, (ta_binary64){.bits = values[5 + i]})) return false;
    return ta_push(state, count) &&
        ta_call_native(state, (ta_native_frame){.width = count, .counted = true, .construct = construct, .has_receiver = construct, .replayed = replayed});
}

ta_tinyscript_status ta_intl_reply(ta_tinyscript_executor *invocation, ta_binary64 data)
{
    invocation->session.effect_intl_result = false;
    invocation->session.effect = (ta_tinyscript_outcome){0};
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    if (ta_intl_resume(invocation, data) && ta_intl_call_again(invocation)) return TA_TINYSCRIPT_OK;
    uint32_t status = invocation->hot.status;
    if (status == TA_TINYSCRIPT_EFFECT) return TA_TINYSCRIPT_OK; /* Parked again, for the next locale. */
    unsigned kind = invocation->hot.pending_error;
    if (!kind) return status == TA_TINYSCRIPT_YIELD ? TA_TINYSCRIPT_TRAP : (ta_tinyscript_status)status;
    /* The call threw: as the run loop throws a native's error (ta_dispatch_error). */
    invocation->hot.pending_error = 0;
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    ta_binary64 thrown;
    if (kind == TA_ERROR_THROW_VALUE) thrown = invocation->hot.values[--invocation->hot.value_count];
    else {
        if (!ta_ascii_value(invocation, ta_text(invocation->hot.error_message))) return TA_TINYSCRIPT_LIMIT;
        ta_binary64 message = ta_pop_slot(invocation);
        if (!ta_push(invocation, kind) || !ta_push_slot(invocation, message) || !ta_push_slot(invocation, ta_pack_value(TA_VOID, 0)) ||
            !ta_error_operation(invocation, TA_INTRINSIC_ERROR_NEW)) return (ta_tinyscript_status)invocation->hot.status;
        thrown = ta_pack_value(TA_RECORD, ta_pop(invocation));
        invocation->hot.status = TA_TINYSCRIPT_YIELD;
    }
    if (ta_throw_value(invocation, thrown)) invocation->hot.status = TA_TINYSCRIPT_YIELD;
    return TA_TINYSCRIPT_OK;
}
