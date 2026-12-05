// Generated from spec/host-protocol-v2.xml by spec/host-protocol-generate.xq (mise run
// protocol-generate); do not edit. The host protocol's frames, built-in methods, statuses and
// state transitions, for the harness and the host adapter.

export const NEWEST = 2;

export const KIND = Object.freeze({
  REQUEST: 0,
  ASYNC_REQUEST: 1,
  REPLY: 2,
  THROWN_REPLY: 3,
  NOTIFICATION: 4,
});

export const frames = Object.freeze([
  { id: "request", kind: 0, arity: 4, direction: "engine-to-host", syntax: "[0, requestID, method, arguments]", example: "840001646563686f8101", fields: [{ name: "kind", cbor: "unsigned", least: 0 }, { name: "requestID", cbor: "unsigned", least: 1 }, { name: "method", cbor: "text", least: 1 }, { name: "arguments", cbor: "array", least: 0 }] },
  { id: "async-request", kind: 1, arity: 4, direction: "engine-to-host", syntax: "[1, requestID, method, arguments]", example: "840101646563686f8101", fields: [{ name: "kind", cbor: "unsigned", least: 1 }, { name: "requestID", cbor: "unsigned", least: 1 }, { name: "method", cbor: "text", least: 1 }, { name: "arguments", cbor: "array", least: 0 }] },
  { id: "reply", kind: 2, arity: 3, direction: "host-to-engine", syntax: "[2, requestID, result]", example: "83020101", fields: [{ name: "kind", cbor: "unsigned", least: 2 }, { name: "requestID", cbor: "unsigned", least: 1 }, { name: "result", cbor: "any", least: 0 }] },
  { id: "thrown-reply", kind: 3, arity: 3, direction: "host-to-engine", syntax: "[3, requestID, error]", example: "83030164626f6f6d", fields: [{ name: "kind", cbor: "unsigned", least: 3 }, { name: "requestID", cbor: "unsigned", least: 1 }, { name: "error", cbor: "any", least: 0 }] },
  { id: "notification", kind: 4, arity: 3, direction: "engine-to-host", syntax: "[4, method, arguments]", example: "83046c74696d65722e63616e63656c8107", fields: [{ name: "kind", cbor: "unsigned", least: 4 }, { name: "method", cbor: "text", least: 1 }, { name: "arguments", cbor: "array", least: 0 }] },
]);

export const methods = Object.freeze([
  { name: "console.write", wire: "console.write", kind: 4, argumentsMin: 1, argumentsMax: 1, thrownReply: false },
  { name: "clock.now", wire: "clock.now", kind: 0, argumentsMin: 0, argumentsMax: 0, thrownReply: false },
  { name: "random.next", wire: "random.next", kind: 0, argumentsMin: 0, argumentsMax: 0, thrownReply: false },
  { name: "tinyscript:host request(method, args)", wire: null, kind: 0, argumentsMin: null, argumentsMax: null, thrownReply: true },
  { name: "tinyscript:host requestAsync(method, args)", wire: null, kind: 1, argumentsMin: null, argumentsMax: null, thrownReply: true },
  { name: "tinyscript:host notify(method, args)", wire: null, kind: 4, argumentsMin: null, argumentsMax: null, thrownReply: false },
]);

export const STATUS = Object.freeze({
  OK: 0,
  YIELD: 5,
  EFFECT: 6,
  NOTIFY: 10,
  SUSPENDED: 8,
  DONE: 7,
  THROWN: 9,
  TRAP: 4,
  LIMIT: 3,
  UNSUPPORTED: 2,
  INVALID: 1,
});

export const transitions = Object.freeze([
  { from: "OK", call: "ta_tinyscript_run", returns: "DONE", to: "DONE", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "YIELD", to: "YIELD", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "EFFECT", to: "EFFECT", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "NOTIFY", to: "NOTIFY", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "SUSPENDED", to: "SUSPENDED", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "THROWN", to: "THROWN", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "TRAP", to: "TRAP", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "LIMIT", to: "LIMIT", case: "none" },
  { from: "OK", call: "ta_tinyscript_run", returns: "UNSUPPORTED", to: "UNSUPPORTED", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "DONE", to: "DONE", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "YIELD", to: "YIELD", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "EFFECT", to: "EFFECT", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "NOTIFY", to: "NOTIFY", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "SUSPENDED", to: "SUSPENDED", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "THROWN", to: "THROWN", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "TRAP", to: "TRAP", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "LIMIT", to: "LIMIT", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_run", returns: "UNSUPPORTED", to: "UNSUPPORTED", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "DONE", to: "DONE", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "YIELD", to: "YIELD", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "EFFECT", to: "EFFECT", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "NOTIFY", to: "NOTIFY", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "SUSPENDED", to: "SUSPENDED", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "THROWN", to: "THROWN", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "TRAP", to: "TRAP", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "LIMIT", to: "LIMIT", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_run", returns: "UNSUPPORTED", to: "UNSUPPORTED", case: "none" },
  { from: "EFFECT", call: "ta_tinyscript_run", returns: "EFFECT", to: "EFFECT", case: "none" },
  { from: "EFFECT", call: "ta_tinyscript_reply", returns: "OK", to: "YIELD", case: "sync-reply" },
  { from: "EFFECT", call: "ta_tinyscript_reply", returns: "OK", to: "EFFECT", case: "async-reply" },
  { from: "EFFECT", call: "ta_tinyscript_reply", returns: "INVALID", to: "EFFECT", case: "refused" },
  { from: "EFFECT", call: "ta_tinyscript_reply", returns: "LIMIT", to: "EFFECT", case: "refused" },
  { from: "NOTIFY", call: "ta_tinyscript_reply", returns: "INVALID", to: "NOTIFY", case: "refused" },
  { from: "NOTIFY", call: "ta_tinyscript_reply", returns: "LIMIT", to: "NOTIFY", case: "refused" },
  { from: "YIELD", call: "ta_tinyscript_reply", returns: "INVALID", to: "YIELD", case: "refused" },
  { from: "YIELD", call: "ta_tinyscript_reply", returns: "LIMIT", to: "YIELD", case: "refused" },
  { from: "DONE", call: "ta_tinyscript_reply", returns: "INVALID", to: "DONE", case: "refused" },
  { from: "DONE", call: "ta_tinyscript_reply", returns: "LIMIT", to: "DONE", case: "refused" },
  { from: "THROWN", call: "ta_tinyscript_reply", returns: "INVALID", to: "THROWN", case: "refused" },
  { from: "THROWN", call: "ta_tinyscript_reply", returns: "LIMIT", to: "THROWN", case: "refused" },
  { from: "YIELD", call: "ta_tinyscript_reply", returns: "OK", to: "YIELD", case: "async-reply" },
  { from: "DONE", call: "ta_tinyscript_reply", returns: "OK", to: "DONE", case: "async-reply" },
  { from: "THROWN", call: "ta_tinyscript_reply", returns: "OK", to: "THROWN", case: "async-reply" },
  { from: "DONE", call: "ta_tinyscript_run_jobs", returns: "OK", to: "OK", case: "none" },
  { from: "DONE", call: "ta_tinyscript_run_jobs", returns: "DONE", to: "DONE", case: "none" },
  { from: "THROWN", call: "ta_tinyscript_run_jobs", returns: "OK", to: "OK", case: "none" },
  { from: "THROWN", call: "ta_tinyscript_run_jobs", returns: "DONE", to: "THROWN", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_collect", returns: "OK", to: "YIELD", case: "none" },
  { from: "EFFECT", call: "ta_tinyscript_collect", returns: "OK", to: "EFFECT", case: "none" },
  { from: "SUSPENDED", call: "ta_tinyscript_collect", returns: "OK", to: "SUSPENDED", case: "none" },
  { from: "DONE", call: "ta_tinyscript_collect", returns: "OK", to: "DONE", case: "none" },
  { from: "THROWN", call: "ta_tinyscript_collect", returns: "OK", to: "THROWN", case: "none" },
  { from: "SUSPENDED", call: "ta_tinyscript_resume", returns: "OK", to: "YIELD", case: "none" },
  { from: "OK", call: "ta_tinyscript_call", returns: "OK", to: "OK", case: "none" },
  { from: "DONE", call: "ta_tinyscript_call", returns: "OK", to: "OK", case: "none" },
  { from: "THROWN", call: "ta_tinyscript_call", returns: "OK", to: "OK", case: "none" },
  { from: "YIELD", call: "ta_tinyscript_call", returns: "OK", to: "OK", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_call", returns: "OK", to: "OK", case: "none" },
  { from: "DONE", call: "ta_tinyscript_run", returns: "DONE", to: "DONE", case: "none" },
  { from: "THROWN", call: "ta_tinyscript_run", returns: "THROWN", to: "THROWN", case: "none" },
  { from: "NOTIFY", call: "ta_tinyscript_collect", returns: "OK", to: "NOTIFY", case: "none" },
]);

