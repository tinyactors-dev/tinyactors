// The start-data objects (slice 13 §1; decision "The plugin model, points 3, 4, 5 and 8" (8)): base code shrinks to
// the API, the bootstrap and one facet serving process values as core objects plugins `get`. `AppInfo` on the
// server (the data directory, the app's name, its API version and its owner: decision "The kit's owner is a principal
// the app chooses"), `WorkerInfo` on a worker (its address and the app's start data for it).
import { local, obj, str, unknown } from "../../contracts/index.js";
import { defineFacet } from "../../host/index.js";
import { constant } from "../../state/index.js";
/** What the server knows of the app: its data directory, its name, its newest API version, its owner principal. */
export const AppInfo = local("chord.app.info", {
    version: 2,
    params: {},
    members: { dataDir: str(), name: str(), version: str(), owner: unknown() },
});
/** What a worker knows of itself: its address (kind, params, key) and the app's start data for it. */
export const WorkerInfo = local("chord.app.worker-info", {
    version: 1,
    params: {},
    members: {
        address: obj({ kind: str(), key: str(), params: unknown() }),
        start: unknown(),
    },
});
/** The facet serving `AppInfo` with `info`. */
export function appInfoFacet(info) {
    return defineFacet((host) => host.serve(AppInfo, () => ({
        dataDir: constant(info.dataDir),
        name: constant(info.name),
        version: constant(info.version),
        // The same object at every get: its principal key is computed once.
        owner: constant(info.owner),
    })));
}
/** The facet serving `WorkerInfo` with the worker's address and start data. */
export function workerInfoFacet(info) {
    return defineFacet((host) => host.serve(WorkerInfo, () => ({ address: constant(info.address), start: constant(info.start) })));
}
//# sourceMappingURL=info.js.map