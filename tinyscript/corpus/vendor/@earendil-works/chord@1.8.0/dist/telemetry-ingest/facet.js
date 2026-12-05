// The server's telemetry ingest (decisions "Telemetry from browser pages", "The server is the one place telemetry is
// stored", "Who a span was for"): a facet serving `PageTelemetry` and `WorkerTelemetry`, whose `ingest(batch)` writes
// what pages and workers recorded to the server's store. A page is untrusted: only principals the app admits may send
// (`admit`), its spans must carry its own ids (`browser:<its incarnation>:...`), are capped per page and minute, marked
// `chord.host: browser` and stamped with the principal of the link they came over; a worker's are written as they are,
// stamped with its host.
import { forbidden } from "../data/index.js";
import { allow, defineFacet } from "../host/index.js";
import { constant } from "../state/index.js";
import { PageTelemetry, WorkerTelemetry } from "./batch.js";
/** How many spans one page may send per minute; past it they are dropped (and counted in its receipts). */
export const PAGE_SPANS_PER_MINUTE = 1200;
/** How many pages' minute counts one principal's object keeps (the earliest goes first). */
const PAGES = 1000;
const MINUTE_MS = 60_000;
/** The ingest facet: `PageTelemetry` and `WorkerTelemetry` on the server, writing to `options.target`. */
export function telemetryIngestFacet(options) {
    return defineFacet((host) => {
        host.serve(PageTelemetry, (_params, principal) => {
            if (!options.admit(principal))
                throw forbidden("chord.telemetry.page: not admitted");
            // Per span, as for every span Chord records with a principal: caching is the hook's own.
            const who = () => options.principalAttributes(principal);
            const budgets = new PageBudgets();
            return {
                ingest: async (batch, ctx) => {
                    const budget = budgets.of(ctx.incarnation, Date.now());
                    const accepted = pageSpans(batch, `browser:${ctx.incarnation}:`, who, budget);
                    const written = options.target.ingest({ spans: accepted, metrics: [] });
                    return { written, dropped: batch.spans.length - written };
                },
            };
        }, 
        // A span per batch would be telemetry about telemetry, written back with the next batch.
        { untraced: true });
        host.serve(WorkerTelemetry, (_params, principal) => {
            // Granted to a worker's principal only (its admission): its host stamps its spans.
            const worker = options.workerHost(principal);
            return {
                ingest: async ({ spans, metrics }, _ctx) => {
                    const stamped = spans.map((span) => ({
                        ...span,
                        attributes: { ...span.attributes, "chord.host": worker },
                    }));
                    const written = options.target.ingest({ spans: stamped, metrics });
                    return { written, dropped: spans.length - written };
                },
            };
        }, {
            untraced: true,
            admit: (_params, principal) => constant(options.workerHost(principal) === undefined ? allow({}) : allow({ granted: ["worker"] })),
        });
    });
}
/** The minute budgets of one principal's pages, by incarnation, bounded (the earliest page goes first). */
class PageBudgets {
    #budgets = new Map();
    /** The budget of the page `incarnation` at `now`: a new minute starts a new one. */
    of(incarnation, now) {
        let budget = this.#budgets.get(incarnation);
        if (budget === undefined || now - budget.start >= MINUTE_MS) {
            this.#budgets.delete(incarnation);
            if (this.#budgets.size >= PAGES)
                this.#budgets.delete(this.#budgets.keys().next().value);
            budget = { start: now, spans: 0 };
            this.#budgets.set(incarnation, budget);
        }
        return budget;
    }
}
/**
 * The spans of a page's `batch` the store takes: its own (ids, trace and parent under `prefix`, so it never writes
 * into another sender's trace or poses as a server span), ending after they start, within its minute's `budget`; each
 * marked `chord.host: browser` and stamped with `who()` (the link's principal's attributes), which no attribute of the
 * page's may override: the page's own `chord.*` attributes are dropped (a claimed `chord.principal` too, when the hook
 * records none).
 */
function pageSpans(batch, prefix, who, budget) {
    const accepted = [];
    for (const span of batch.spans) {
        if (budget.spans >= PAGE_SPANS_PER_MINUTE)
            break;
        const own = span.id.startsWith(prefix) &&
            span.traceId.startsWith(prefix) &&
            (span.parentId === undefined || span.parentId.startsWith(prefix));
        if (!own || span.endedMs < span.startedMs)
            continue;
        budget.spans++;
        accepted.push({ ...span, attributes: { "chord.host": "browser", ...ownAttributes(span.attributes), ...who() } });
    }
    return accepted;
}
/** A page's attributes without Chord's (`chord.*`): what Chord records about a span, the server stamps itself. */
function ownAttributes(attributes) {
    return Object.fromEntries(Object.entries(attributes).filter(([key]) => !key.startsWith("chord.")));
}
//# sourceMappingURL=facet.js.map