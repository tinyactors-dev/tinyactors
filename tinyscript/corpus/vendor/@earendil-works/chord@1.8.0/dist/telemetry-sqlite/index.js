// The SQLite telemetry store (`@earendil-works/chord/telemetry-sqlite`, decision "Telemetry store", §29): a recorder
// (`TelemetryRecorder`) whose batches are written every second, settled spans one row each (events and links inline,
// times in microseconds) and metrics per series per 10 s, with retention; spans and metrics other processes recorded
// join the same batches (`ingest`, never overwriting a stored span); and the `TelemetryStore` reads over it.
import { seriesKey, sortedAttributes, TelemetryRecorder } from "../telemetry-ingest/recorder.js";
import { migrateTelemetryStore } from "./schema.js";
import { findMetrics, findTraces, getTrace } from "./store.js";
/** `ms` in whole microseconds, as the store keeps span times. */
function micros(ms) {
    return Math.round(ms * 1000);
}
class Store {
    #recorder;
    #db;
    #retention;
    #timer;
    #failed = false;
    #failure;
    #writing;
    #closing;
    constructor(db, retention, capacity) {
        this.#db = db;
        this.#retention = retention;
        const scope = crypto.randomUUID();
        this.#recorder = new TelemetryRecorder(() => scope, capacity);
        this.#timer = setInterval(() => {
            if (!this.#writing)
                void this.flush().catch(() => { });
        }, 1000);
        this.#timer.unref?.();
    }
    get metrics() {
        return this.#recorder.metrics;
    }
    get propagation() {
        return this.#recorder;
    }
    get droppedSpans() {
        return this.#recorder.droppedSpans;
    }
    get droppedMeasurements() {
        return this.#recorder.droppedMeasurements;
    }
    startSpan = (options, callback) => this.#recorder.startSpan(options, callback);
    ingest(batch) {
        return this.#recorder.ingest(batch);
    }
    /** Readers use committed rows only; flush first to include newly settled spans. */
    getTrace = (traceId) => getTrace(this.#db, traceId);
    findTraces = (query) => findTraces(this.#db, query);
    findMetrics = (query) => findMetrics(this.#db, query);
    flush() {
        return this.#closing ?? this.#drain(false);
    }
    close() {
        if (!this.#closing) {
            this.#recorder.stop("keep");
            clearInterval(this.#timer);
            this.#closing = this.#drain(true);
        }
        return this.#closing;
    }
    async #drain(partial) {
        while (this.#writing)
            await this.#writing;
        if (this.#failed)
            throw this.#failure;
        const batch = this.#recorder.take(partial);
        this.#writing = Promise.resolve()
            .then(() => this.#db.transaction(async (tx) => {
            for (const span of batch.spans)
                await writeSpan(tx, span);
            for (const metric of batch.metrics)
                await writeMetric(tx, metric);
            const cutoff = Date.now() - this.#retention;
            await tx.run("DELETE FROM telemetry_spans WHERE ended_us < ?", cutoff * 1000);
            await tx.run("DELETE FROM telemetry_metrics WHERE interval_ms < ?", cutoff);
        }))
            .catch((error) => {
            this.#failed = true;
            this.#failure = error;
            this.#recorder.stop("discard");
            clearInterval(this.#timer);
            throw error;
        })
            .finally(() => {
            this.#writing = undefined;
            this.#recorder.release();
        });
        await this.#writing;
    }
}
/** Writes `span`, unless a span of its id is stored already (an ingested span never replaces one). */
function writeSpan(tx, span) {
    return tx.run("INSERT OR IGNORE INTO telemetry_spans VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)", span.id, span.traceId, span.parentId ?? null, span.name, micros(span.startedMs), micros(span.endedMs), JSON.stringify(span.attributes), JSON.stringify(span.events.map(({ name, timeMs, attributes }) => ({ name, time_ms: timeMs, attributes }))), JSON.stringify(span.links.map(({ traceId, spanId, attributes }) => ({ trace_id: traceId, span_id: spanId, attributes }))), JSON.stringify(span.status));
}
/** Adds `metric` to its series' row of its interval. */
function writeMetric(tx, metric) {
    return tx.run(`INSERT INTO telemetry_metrics VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)
		ON CONFLICT(interval_ms, series_key) DO UPDATE SET count = count + excluded.count,
		sum = sum + excluded.sum, min = min(min, excluded.min), max = max(max, excluded.max)`, metric.intervalMs, seriesKey(metric), metric.name, metric.kind, metric.unit ?? null, JSON.stringify(sortedAttributes(metric.attributes)), metric.count, metric.sum, metric.min, metric.max);
}
/** Portable, buffered SQLite recorder. Recording never performs SQL; flush runs every second.
 * Only settled spans are stored, their times in microseconds (`telemetryNow`). Metrics aggregate count/sum/min/max per
 * ten-second interval. A store of an older version in `db` is migrated (version 2: span times from milliseconds to
 * microseconds, rows kept). A write failure permanently stops recording and is reported by flush and close. */
export async function createSqliteTelemetry(db, options = {}) {
    const retention = options.retentionMs ?? 7 * 24 * 60 * 60 * 1000;
    const capacity = options.maxQueuedSpans ?? 10_000;
    await migrateTelemetryStore(db);
    return new Store(db, retention, capacity);
}
//# sourceMappingURL=index.js.map