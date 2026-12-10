/* Tinyscript's SCXML datamodel: tinyactors-core's datamodel interface (tinyactors/datamodel.h) over
 * Tinyscript realms, one realm per session. A chart's expressions compile into one module per chart
 * at chart_attach; sessions and payloads are named by core's ta_table handles, so a snapshot
 * restores them under the same ids; a session is stored as its values, so hibernation, migration
 * and snapshots write it out. It allocates only through the allocator its configuration gives. */
#ifndef TA_TINYSCRIPT_DATAMODEL_H
#define TA_TINYSCRIPT_DATAMODEL_H

#include <tinyactors/allocator.h>
#include <tinyactors/datamodel.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct ta_tinyscript_datamodel ta_tinyscript_datamodel;
struct ta_tinyscript_session;

typedef struct {
    uint32_t size;          /* sizeof(ta_tinyscript_datamodel_config) */
    ta_allocator allocator; /* Every block the datamodel and its realms use; it must outlive the datamodel. */
} ta_tinyscript_datamodel_config;

/* What a test counts: evaluations, uncaught guest exceptions, datamodel errors (a failure that is
 * not the chart's), and payloads still live. */
typedef struct {
    unsigned errors, exceptions, evaluations, live_payloads;
} ta_tinyscript_datamodel_observation;

/* A new datamodel into *out: TA_ERROR_INVALID for a config without an allocator,
 * TA_ERROR_NO_MEMORY when the allocator refused. */
ta_status ta_tinyscript_datamodel_new(const ta_tinyscript_datamodel_config *config, ta_tinyscript_datamodel **out);
/* After the system or host that used it is freed. NULL is nothing. */
void ta_tinyscript_datamodel_free(ta_tinyscript_datamodel *datamodel);
/* The binding a system or host registers: the vtable and this datamodel as its context. */
ta_datamodel_binding ta_tinyscript_datamodel_binding(ta_tinyscript_datamodel *datamodel);
/* The counters, which the caller may reset. */
ta_tinyscript_datamodel_observation *ta_tinyscript_datamodel_observe(ta_tinyscript_datamodel *datamodel);
/* Why the last serialize or snapshot refused a session (the variable's name), or empty; a view
 * valid until the datamodel's next call. */
ta_string_view ta_tinyscript_datamodel_error(const ta_tinyscript_datamodel *datamodel);
/* A payload's data as the value table's CBOR, a view valid until the payload's release. */
ta_bytes ta_tinyscript_datamodel_payload_bytes(const ta_tinyscript_datamodel *datamodel, ta_payload payload);
/* The Tinyscript session of a resident session (create's handle), or NULL: what bench/memory
 * measures. */
struct ta_tinyscript_session *ta_tinyscript_datamodel_session(const ta_tinyscript_datamodel *datamodel,
                                                              uint64_t instance);
/* Every session and payload, for a host snapshot (ta_host_snapshot_pack's datamodel state), into
 * out: TA_ERROR_NO_MEMORY with out->length the room it needs; TA_ERROR_UNSUPPORTED when a session
 * holds a value outside the value table. */
ta_status ta_tinyscript_datamodel_snapshot(ta_tinyscript_datamodel *datamodel, ta_buffer *out);
/* That state back, into a new datamodel whose charts ta_host_restore attached. */
ta_status ta_tinyscript_datamodel_restore(ta_tinyscript_datamodel *datamodel, ta_bytes state);

#ifdef __cplusplus
}
#endif

#endif
