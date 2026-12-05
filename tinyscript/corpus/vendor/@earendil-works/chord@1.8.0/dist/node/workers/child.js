// The worker process's side of the workers component (`@earendil-works/chord/workers/child`): `workerMain`,
// `processLock` with `clearStaleLock` (for an app's own starter of lock holders), and for an app's own runner the
// crossing of errors and reports over a worker's control channel and the comparison of what a worker runs with a
// rollout's set (`sameStart`, `runsAll`), so it crosses and decides as the component does; without the server's side,
// whose worker base bundles with esbuild. A worker entry imports this, so a forked worker never loads esbuild.
export { crossed, crossedReport, uncrossed, uncrossedReport, } from "./control.js";
export { clearStaleLock, processLock } from "./lock.js";
export { workerMain, } from "./main.js";
export { runsAll, sameStart, startSetOf } from "./runs.js";
//# sourceMappingURL=child.js.map