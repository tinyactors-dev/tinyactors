// The reads of the SQLite telemetry store (`TelemetryStore`): complete traces by query or id, metric rows by query; span
// times read from microseconds as milliseconds.
import { BOUND_LIMIT } from "../sqlite/index.js";
function storedSpan(row) {
    return {
        id: row.id,
        traceId: row.trace_id,
        ...(row.parent_id === null ? {} : { parentId: row.parent_id }),
        name: row.name,
        startedMs: row.started_us / 1000,
        endedMs: row.ended_us / 1000,
        attributes: JSON.parse(row.attributes),
        events: JSON.parse(row.events).map((event) => ({ name: event.name, timeMs: event.time_ms, attributes: event.attributes })),
        links: JSON.parse(row.links).map((link) => ({
            traceId: link.trace_id,
            spanId: link.span_id,
            ...(link.attributes === undefined ? {} : { attributes: link.attributes }),
        })),
        status: JSON.parse(row.status),
    };
}
// JSON equality must distinguish boolean true from numeric 1. json_each also handles arbitrary attribute keys.
function attributesSql(attributes, column, params) {
    return (Object.entries(attributes ?? {})
        .map(([key, value]) => {
        const type = typeof value === "number"
            ? "entry.type IN ('integer', 'real')"
            : typeof value === "boolean"
                ? `entry.type = '${value ? "true" : "false"}'`
                : "entry.type = 'text'";
        params.push(key, typeof value === "boolean" ? Number(value) : value);
        return `EXISTS (SELECT 1 FROM json_each(${column}) entry WHERE entry.key = ? AND ${type} AND entry.value = ?)`;
    })
        .join(" AND ") || "1");
}
/**
 * Spans in start order: by start time (to the microsecond), then as each recorder started them (an id is its
 * recorder's scope and a counter: by length, then text, the counter compares as a number), so spans of one
 * microsecond keep their order (slice 9).
 */
const SPAN_ORDER = "started_us, length(id), id";
/** The spans of trace `traceId` in start order; `undefined` when none is stored. */
export async function getTrace(db, traceId) {
    const rows = await db.all(`SELECT * FROM telemetry_spans WHERE trace_id = ? ORDER BY ${SPAN_ORDER}`, traceId);
    return rows.length ? { traceId, spans: rows.map(storedSpan) } : undefined;
}
/** Complete traces matching `query`, newest first, paged by an opaque cursor. */
export async function findTraces(db, query = {}) {
    const limit = query.limit ?? 20;
    const conditions = [];
    const params = [];
    if (query.name !== undefined) {
        conditions.push(`(SELECT name FROM telemetry_spans WHERE trace_id = heads.trace_id ORDER BY ${SPAN_ORDER} LIMIT 1) = ?`);
        params.push(query.name);
    }
    if (query.startMin !== undefined) {
        conditions.push("started_us >= ?");
        params.push(query.startMin * 1000);
    }
    if (query.startMax !== undefined) {
        conditions.push("started_us <= ?");
        params.push(query.startMax * 1000);
    }
    if (query.errors)
        conditions.push("EXISTS (SELECT 1 FROM telemetry_spans WHERE trace_id = heads.trace_id AND json_extract(status, '$.status') = 'error')");
    if (query.attributes)
        conditions.push(`EXISTS (SELECT 1 FROM telemetry_spans candidate WHERE candidate.trace_id = heads.trace_id AND ${attributesSql(query.attributes, "candidate.attributes", params)})`);
    if (query.cursor !== undefined) {
        const cursor = JSON.parse(query.cursor);
        conditions.push("(started_us < ? OR (started_us = ? AND trace_id > ?))");
        params.push(cursor[0], cursor[0], cursor[1]);
    }
    return db.transaction(async (tx) => {
        const heads = await tx.all(`WITH heads AS (
			SELECT trace_id, min(started_us) started_us FROM telemetry_spans GROUP BY trace_id
		) SELECT * FROM heads WHERE ${conditions.join(" AND ") || "1"} ORDER BY started_us DESC, trace_id ${BOUND_LIMIT}`, ...params, limit + 1);
        const more = heads.length > limit;
        if (more)
            heads.pop();
        if (!heads.length)
            return { traces: [] };
        const rows = await tx.all(`SELECT * FROM telemetry_spans WHERE trace_id IN (SELECT value FROM json_each(?)) ORDER BY ${SPAN_ORDER}`, JSON.stringify(heads.map((head) => head.trace_id)));
        const grouped = new Map();
        for (const row of rows) {
            const spans = grouped.get(row.trace_id) ?? [];
            spans.push(storedSpan(row));
            grouped.set(row.trace_id, spans);
        }
        const last = heads.at(-1);
        return {
            traces: heads.map((head) => ({ traceId: head.trace_id, spans: grouped.get(head.trace_id) })),
            ...(more ? { cursor: JSON.stringify([last.started_us, last.trace_id]) } : {}),
        };
    });
}
/** The stored metric rows (per series and 10 s interval) matching `query`. */
export async function findMetrics(db, query) {
    const params = [query.name];
    const conditions = ["name = ?"];
    if (query.startMin !== undefined) {
        conditions.push("interval_ms >= ?");
        params.push(query.startMin);
    }
    if (query.startMax !== undefined) {
        conditions.push("interval_ms <= ?");
        params.push(query.startMax);
    }
    conditions.push(attributesSql(query.attributes, "attributes", params));
    const rows = await db.all(`SELECT * FROM telemetry_metrics WHERE ${conditions.join(" AND ")} ORDER BY interval_ms, series_key`, ...params);
    return rows.map((row) => ({
        intervalMs: row.interval_ms,
        name: row.name,
        kind: row.kind,
        ...(row.unit === null ? {} : { unit: row.unit }),
        attributes: JSON.parse(row.attributes),
        count: row.count,
        sum: row.sum,
        min: row.min,
        max: row.max,
    }));
}
//# sourceMappingURL=store.js.map