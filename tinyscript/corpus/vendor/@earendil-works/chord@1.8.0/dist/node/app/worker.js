// `startWorker` (slice 13 §1): a worker of an app built with the kit, in its entry module. `workerMain` plus the kit's
// part: the worker's directory under its kind and address with its store, the host at the worker's address acting as
// the principal the server gave it, connected to the server first, its plugins loaded with the kit's worker facets
// (`WorkerInfo`, `Files`, `Translations` for a worker that renders final text); when the server has a telemetry store,
// the host records in memory and sends its spans and metrics to the server every second (decision "The server is the
// one place telemetry is stored").
import { join } from "node:path";
import { setTimeout as sleep } from "node:timers/promises";
import { createHost } from "../../host/index.js";
import { openNodeSqliteDatabase } from "../../sqlite/node.js";
import { openStore, sqliteBackend } from "../../store/index.js";
import { translationsFacet } from "../../surfaces/index.js";
import { sendWorkerTelemetry, TelemetryRecorder } from "../../telemetry-ingest/index.js";
import { workerMain } from "../workers/child.js";
import { hostDataFacet } from "./data.js";
import { filesFacet } from "./files.js";
import { workerInfoFacet } from "./info.js";
import { privateDirectory, privateStore } from "./layout.js";
/** How many finished spans a worker keeps while it cannot send (past it new ones are dropped). */
const WORKER_QUEUE = 10_000;
/** How often a worker sends what it recorded. */
const WORKER_SEND_MS = 1000;
/** Runs this process as a worker of the app: once the start message arrived, its host is up and its plugins loaded. */
export function startWorker(options) {
    // The worker's facet kind comes with the start message: every kind's packages are offered, its own are imported.
    const packages = Object.assign({}, ...Object.values(options.kinds).map((kind) => kind.packages ?? {}));
    workerMain(async ({ address, start, parent, plugins, onClose }, context) => {
        // The server's `startServer` sends `{ kit, app }`.
        const { kit, app } = start;
        await privateDirectory(kit.dir);
        await privateStore(join(kit.dir, "store.sqlite"));
        const store = await openStore(sqliteBackend(await openNodeSqliteDatabase(join(kit.dir, "store.sqlite"))), context);
        onClose((ctx) => store.close(ctx));
        const scope = crypto.randomUUID();
        const recorder = kit.telemetry ? new TelemetryRecorder(() => scope, WORKER_QUEUE) : undefined;
        const { principalAttributes } = options;
        // Principals are the app's: the server made these with its `principal` options.
        const host = createHost({
            address,
            principal: kit.principal,
            store,
            telemetry: recorder,
            ...(principalAttributes === undefined ? {} : { principalAttributes }),
            ...kit.timeouts,
            onError: options.onError,
        });
        onClose((ctx) => host.close(ctx));
        // First: the server sees the worker started, then the load runs.
        host.connect(parent, { principal: kit.server, trusted: true }, context);
        const info = {
            address: { kind: address.kind, key: address.key, params: address.params },
            start: app,
        };
        const core = [
            { name: "chord.app.worker-info", facet: workerInfoFacet(info) },
            { name: "chord.app.files", facet: filesFacet(join(kit.dir, "files"), kit.files, kit.uploads) },
            {
                name: "chord.app.data",
                facet: hostDataFacet(store, join(kit.dir, "files"), kit.server),
            },
            { name: "chord.translations", facet: translationsFacet() },
        ];
        await plugins.load(host, { kind: kit.facet, core }, context);
        if (recorder !== undefined) {
            const sender = sendWorkerTelemetry(host, recorder, context);
            const timer = setInterval(() => void sender.send(false), WORKER_SEND_MS);
            timer.unref();
            // Held after the load (a host holds nothing before). Closers run in reverse: this one before the host
            // closes, the last spans and partial metrics sent while the link is up, for at most a second.
            onClose(async () => {
                clearInterval(timer);
                await Promise.race([sender.send(true), sleep(WORKER_SEND_MS, undefined, { ref: false })]);
                sender.stop();
            });
        }
        return options.busy === undefined ? {} : { busy: options.busy };
    }, {
        hostPackages: { ...options.api.modules, ...packages },
        // Worker errors are public (decision "worker errors in public"): a fixed message, never the error's own.
        redact: () => ({ message: "worker failed" }),
        onError: options.onError,
    });
}
//# sourceMappingURL=worker.js.map