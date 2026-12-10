# Host hooks a host opts into

`mise run spec:ecma262` lists every host-defined abstract operation of the pinned
`spec.html` with what Tinyscript does for it. Two of them run the default the
specification gives unless the engine request's `host_hooks` asks for them. Both
defaults conform; the hooks let an embedder see or veto the event.

## HostEnsureCanCompileStrings: compiling is always allowed

ECMA-262 lets a host refuse `eval`, `Function`, `GeneratorFunction`,
`AsyncFunction` and `AsyncGeneratorFunction` with a throw completion, as a browser
does under a content security policy. Its default returns ~unused~, which allows
the compile.

Tinyscript allows every compile it can do. Whether it can is the embedder's
configuration, not a policy hook: an engine opened without an allocator or with
`compile_cache_bytes` 0 cannot compile at run time, and such a compile stops the
run with `TA_TINYSCRIPT_UNSUPPORTED` (`src/linked.c`, `ta_compile_source`), as every
refusal does. Guest code cannot catch that, so it is not the hook's throw
completion.

Exposing a policy veto without breaking hosts that expect no extra round-trips
on `eval` or `Function` requires an opt-in Host Protocol v2 request (`EFFECT`)
enabled on the engine, with a denial throwing a catchable `EvalError` of the
running realm.

## HostPromiseRejectionTracker: reported on request

ECMA-262 calls the host with `reject` when a promise is rejected while no handler
is attached, and with `handle` when a handler is attached to such a promise later.
Its default returns ~unused~, and so does Tinyscript's on an engine opened with
`host_hooks` 0.

An engine opened with `TA_TINYSCRIPT_HOOK_PROMISE_REJECTION` reports the hook through
host protocol version 2, as WHATWG HTML and Node.js do: it waits for the end of the
microtask turn, then sends one `promise.rejection` notification
(`[4, "promise.rejection", [[[id, "reject", reason], [id, "handle"], ...]]]`) for the
rejections the turn left unhandled and those a later turn handled. A rejection
handled within its own turn sends nothing and costs no frame. The promise an export
returns and a module's body promise are the host's to read, so they are never
reported. The engine keeps the turn's rejections in each promise and in the
session's heap, and holds reported promises weakly. `spec/host-protocol-v2.xml`
states the frame.
