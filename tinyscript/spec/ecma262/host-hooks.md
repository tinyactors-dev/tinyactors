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

Running the hook for real takes a new public item: a callback an embedder sets on
the engine that answers allow or deny, with a deny thrown as an `EvalError` of the
running realm. That is an API addition, so it is the maintainer's to decide.

## HostPromiseRejectionTracker: rejections are not reported

ECMA-262 calls the host with `reject` when a promise is rejected while no handler
is attached, and with `handle` when a handler is attached to such a promise later.
Its default returns ~unused~.

Tinyscript keeps each promise's [[PromiseIsHandled]] (`handled` in
`src/builtin.h`'s promise record, carried through offload), so the information
exists, but nothing reports it. An embedder sees a rejection only for the promise a
call returns, with `ta_tinyscript_read_settled`.

Reporting through a NOTIFY effect, as the host protocol reports other events,
would pause the run at the rejection. `datamodel/datamodel.c` treats every run and
every `ta_tinyscript_run_jobs` that does not end `DONE` as a failure, so each
unhandled rejection in an SCXML `<script>` would fail the evaluation. A report that
does not pause, such as a list of unhandled promises the embedder reads after the
jobs ran, needs a new public call. Either way it is the maintainer's to decide.
