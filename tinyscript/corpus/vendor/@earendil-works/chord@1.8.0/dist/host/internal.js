// Hosts for Chord's layers: what the remote sides of links use of a host, its objects and references (and old work
// arriving from another host); what jobs use of a handler's ctx, the backoff and ids.
export { revoked } from "./admission.js";
export { nextDelay } from "./backoff.js";
export { CallContext, SpanCtx } from "./ctx.js";
export { EventNode } from "./events.js";
export { asRemoteOldWork } from "./old-work.js";
export { LIVE, LOADING } from "./ref-state.js";
export { retryWalk, WAS_LIVE, } from "./reference.js";
export { uuidv7 } from "./uuid.js";
//# sourceMappingURL=internal.js.map