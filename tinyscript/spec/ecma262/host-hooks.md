# Host hooks a host opts into

`mise run spec:ecma262` lists every host-defined abstract operation of the pinned
`spec.html` with what Tinyscript does for it. Two of them run the default the
specification gives unless the engine request's `host_hooks` asks for them. Both
defaults conform; the hooks let an embedder see or veto the event.

## HostEnsureCanCompileStrings: asked on request

ECMA-262 lets a host refuse `eval`, `Function`, `GeneratorFunction`,
`AsyncFunction`, `AsyncGeneratorFunction` and `ShadowRealm.prototype.evaluate`
with a throw completion, as a browser does under a content security policy. Its
default returns ~unused~, which allows the compile, and so does Tinyscript's on an
engine opened with `host_hooks` 0.

An engine opened with `TA_TINYSCRIPT_HOOK_COMPILE_STRINGS` asks the host before it
compiles a string at run time (`src/linked.c`, `ta_compile_source`): the run stops
with `TA_TINYSCRIPT_EFFECT` on a `compiler.allow` request
(`[0, id, "compiler.allow", [kind, params, body, realm]]`). An `eval` the engine
would answer without compiling, such as `eval("")`, is asked about too; a module of
the image that `ShadowRealm.prototype.importValue` runs is not, since no guest made
its text. The reply `true` allows the compile once, `"cache"` allows the same text
in the same realm for the rest of the session, and `false` or a thrown reply makes
the call throw a catchable `EvalError` of the running realm (or the error the
thrown reply names). `ShadowRealm.prototype.evaluate` throws it as it is, not as
the `TypeError` an evaluation's own throw becomes. A session's cached approvals
are its own, never another session's on the same engine, and a reloaded session
asks again. `spec/host-protocol-v2.xml` states the frame.

Whether an engine can compile at run time at all is still its configuration: one
opened without an allocator or with `compile_cache_bytes` 0 stops such a compile
with `TA_TINYSCRIPT_UNSUPPORTED`, which guest code cannot catch, so it is no throw
completion of the hook.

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
