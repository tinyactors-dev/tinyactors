# Host hooks Tinyscript answers with the specification's default

`mise run spec:ecma262` lists every host-defined abstract operation of the pinned
`spec.html` with what Tinyscript does for it. Two of them run the default the
specification gives, and the host cannot change that today. Both defaults conform;
what an embedder lacks is a way to see or veto the event.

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

## HostPromiseRejectionTracker: rejections are not reported

ECMA-262 calls the host with `reject` when a promise is rejected while no handler
is attached, and with `handle` when a handler is attached to such a promise later.
Its default returns ~unused~.

Tinyscript keeps each promise's [[PromiseIsHandled]] (`handled` in
`src/builtin.h`'s promise record, carried through offload), so the information
exists, but nothing reports it. An embedder sees a rejection only for the promise a
call returns, with `ta_tinyscript_read_settled`.

Reporting unconditionally through `NOTIFY` would pause on pure Promise code and
break `datamodel/datamodel.c`, which expects `ta_tinyscript_run` and
`ta_tinyscript_run_jobs` to return `DONE`. Exposing the hook cleanly requires an
opt-in engine flag that buffers unhandled rejections until the microtask
checkpoint and emits one batched Host Protocol v2 `NOTIFY` only when rejections
survive the turn unhandled or are handled in a later turn.
