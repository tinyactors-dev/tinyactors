import { threadedImages } from "../thread.js";
import { installedPiImages } from "./installed.js";
import { DEFAULT_IDLE_MS } from "./processor.js";
/**
 * `createPiImages()` for Node and Bun, by default in a worker thread that keeps the process alive only while it
 * prepares an image; a worker that cannot start falls back to the calling thread. A single-file binary cannot resolve
 * the package: compile its own copy of `pi-images.wasm` and call `createPiImages()`. In a worker, the thread holds the
 * library's instance until it exits.
 */
export async function createNodePiImages(options = {}) {
    if (options.worker === false) {
        return installedPiImages({ kind: "idle", ms: options.idleMs ?? DEFAULT_IDLE_MS }, options.onDropped);
    }
    // Run from source under a TypeScript runtime, as in tests; built, the worker sits next to this file as JS.
    const file = new URL(import.meta.url.endsWith(".ts") ? "./node-worker.ts" : "./node-worker.js", import.meta.url);
    return threadedImages(file, options.idleMs ?? 30_000, async () => installedPiImages({ kind: "idle", ms: DEFAULT_IDLE_MS }));
}
//# sourceMappingURL=node.js.map