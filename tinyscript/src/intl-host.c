/* Intl's host requests (host protocol version 2): intl.localeData asks the host for a locale's data,
 * and intl.timeZone for a time zone's rules, when an Intl call needs one it has not cached; the call
 * is parked until the reply, which is cached (a null too) and the call made again (builtin-intl.c).
 * Apart from builtin-intl.c because a request reaches the executor's effect, which built-ins do not
 * see. */
#include "runtime.h"

bool ta_intl_ask_host(ta_tinyscript_executor *state, ta_bytes tag)
{
    if (state->protocol != 2 || !state->host_packet.data) return true;
    if (state->next_request == UINT64_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    /* "tz:" and a name asks intl.timeZone for the zone; "tz:" alone, for the host's default zone. */
    bool zone = tag.length >= 3 && tag.data[0] == 't' && tag.data[1] == 'z' && tag.data[2] == ':';
    ta_bytes method = ta_text(zone ? "intl.timeZone" : "intl.localeData");
    if (zone) tag = (ta_bytes){tag.data + 3, tag.length - 3};
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    ta_wire_prefix(&writer, &(ta_wire_head){4, TA_WIRE_REQUEST, state->next_request});
    ta_cbor_head(&writer, TA_CBOR_TEXT, method.length);
    ta_write(&writer, method);
    ta_cbor_head(&writer, TA_CBOR_ARRAY, 1);
    if (zone && !tag.length) ta_write(&writer, (ta_bytes){(const uint8_t[]){TA_CBOR_NULL}, 1});
    else {
        ta_cbor_head(&writer, TA_CBOR_TEXT, tag.length);
        ta_write(&writer, tag);
    }
    if (writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->pending_intrinsic = TA_INTRINSIC_HOST_REQUEST;
    state->effect_intl_result = true;
    state->effect = (ta_tinyscript_outcome){.request = state->next_request++, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_EFFECT);
}

ta_tinyscript_status ta_intl_reply(ta_tinyscript_executor *invocation, ta_binary64 data)
{
    invocation->effect_intl_result = false;
    invocation->effect = (ta_tinyscript_outcome){0};
    invocation->hot.status = TA_TINYSCRIPT_YIELD;
    if (ta_intl_resume(invocation, data)) return TA_TINYSCRIPT_OK;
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
