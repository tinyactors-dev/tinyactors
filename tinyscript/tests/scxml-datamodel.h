/* The SCXML adapter: tinyactors-core's datamodel interface over Tinyscript realms, one realm per
 * session, the "ecmascript" datamodel of the integration tests (scxml-test, the W3C suite) and of
 * the conformance driver (scxml-conform, the scenarios of tinyactors-test). Sessions and payloads
 * are named by core ta_table handles, so a snapshot restores them under the same ids; a session is
 * stored as its values (d-session-values). */
#ifndef TA_SCXML_DATAMODEL_H
#define TA_SCXML_DATAMODEL_H

#include <tinyactors/datamodel.h>

typedef struct ta_scxml_datamodel ta_scxml_datamodel;

/* What the tests count: evaluations, uncaught guest exceptions, adapter errors (a failure that
 * is not the chart's), and payloads still live. */
typedef struct {
    unsigned errors, exceptions, evaluations, live_payloads;
} ta_scxml_observation;

/* NULL when the heap refused. */
ta_scxml_datamodel *ta_scxml_datamodel_new(void);
/* After the system or host that used it is freed. */
void ta_scxml_datamodel_free(ta_scxml_datamodel *datamodel);
ta_datamodel_binding ta_scxml_datamodel_binding(ta_scxml_datamodel *datamodel);
ta_scxml_observation *ta_scxml_datamodel_observation(ta_scxml_datamodel *datamodel);
/* Why the last serialize or snapshot refused a session (the variable's name), or "". */
const char *ta_scxml_datamodel_error(const ta_scxml_datamodel *datamodel);
/* A payload's data as the value table's CBOR, a view valid until the payload's release. */
ta_bytes ta_scxml_payload_bytes(const ta_scxml_datamodel *datamodel, ta_payload payload);
/* The realm of a resident session (create's handle), or NULL: what bench/memory measures. */
struct ta_tinyscript_invocation *ta_scxml_datamodel_realm(const ta_scxml_datamodel *datamodel, uint64_t instance);
/* Every session and payload, for a host snapshot (ta_host_snapshot_pack's datamodel state), into
 * out: TA_ERROR_NO_MEMORY with out->length the room it needs; TA_ERROR_UNSUPPORTED when a session
 * holds a value outside the value table. */
ta_status ta_scxml_datamodel_snapshot(ta_scxml_datamodel *datamodel, ta_buffer *out);
/* That state back, into a new datamodel whose charts ta_host_restore attached. */
ta_status ta_scxml_datamodel_restore(ta_scxml_datamodel *datamodel, ta_bytes state);

#endif
