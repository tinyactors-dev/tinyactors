# The suites harness

`mise run suites` runs the selected tests of the real-code libraries
(`corpus/real-code.xml`: zod, xstate, @xstate/store and Pi's packages) in
one Node.js process on three engines:

| Engine | What runs | How it reaches the host |
|---|---|---|
| `quickjs` | quickjs-wasi 3.6.2 (`corpus/vendor/quickjs-wasi@3.6.2`), the program's JavaScript with its types erased | host functions installed in the VM |
| `interpreted` | `tinyscript build --target bytecode`, on `tinyscript-interpreter.wasm` (`ta_wasm_run_*`), including bytecode built-ins | host protocol frames |
| `wasm-host` | `tinyscript build --target wasm`, linked with the runtime (`--split`: beside it), on Node.js's WebAssembly engine | host protocol frames |

All three talk to one host, `host.mjs`'s `NodeHost`, which answers from
Node.js:

- `console.write` (the program's output), `clock.now`, `random.next`;
- `timer.set` (an async request, answered once its delay passed on a Node.js
  timer) and `timer.cancel`;
- `node` with `[module, name, ...args]`: a call of a function of Node.js's
  `fs`, `fs/promises`, `os`, `path`, `crypto`, `url`, `util` or `process`,
  from the table in `host.mjs`, as a request or, for a promise, an async
  request.

The interpreted comparison uses a separate, harness-only runtime, built by
`mise run build suites-runtime --build BUILD` (and by `mise run suites`).
It links `src/builtins-bc.c`, so TypeScript built-ins run as register code,
without any compiled guest callbacks. The two compiled guest runtimes keep
only compiled built-ins and do not export `ta_wasm_run_*`. Selecting only
one engine does not load the other engine's runtime in `run.mjs`.

## The node:* shims

`node/` holds `node:buffer`, `events`, `fs`, `fs/promises` (`fs-promises.js`),
`os`, `path`, `crypto`, `url`, `util`, `process` and `timers` for programs
the three engines run alike. A transcript maps each specifier it uses to
its shim with `<import specifier="node:fs" to="…/tools/suites/node/fs.js"/>`.
`buffer`, `events`, `timers`, `util` and `path` are pure; the others ask
the host's `node` method. Transcript programs reach `tinyscript:host`
through `tests/lib/host.js`, which offers `request` alone, so every call is
a synchronous request: `fs/promises` awaits the `fs` call, and
`process.stdout.write` writes whole lines with `console.write`. They cover
what tests commonly call, not each module's whole API.

`smoke/node-shims.xml` is their smoke test, run as the test
`suites-node-shims`: one call or more of each module, whose output is what
Node.js's own modules print.

`smoke/interpreter-builtins.xml` exercises the TypeScript array built-in
path through a Proxy receiver, including a callback, a host notification
and an async timer. Ordinary dense arrays alone can stay on C fast paths
and would not detect an interpreter linked to compiled-only built-ins.

## Tests

A test is a transcript (`corpus/transcripts/NAME.xml`) compiled to replay
data by `tests/transcripts/compile.xq`: each module's Tinyscript text by
path, its JavaScript by a flat name, and the output the transcript expects.
The harness writes the Tinyscript texts to `BUILD/suites/NAME/` (the
vendored packages linked in), builds both images there with the CLI, and
runs `main` on each engine until its promise settles and no host work is
left. A test passes on an engine when its output is the transcript's.

## Output

A row per test: each engine's status and the milliseconds of its run,
then the first error. The statuses:

- `passed`: the output is the transcript's;
- `differs`: the program ended, with other output;
- `failed`: the engine reported an uncaught exception or stopped;
- `error`: the output is right but the engine then failed;
- `refused`: the CLI did not build the image.

Then each library's totals per engine: test files passed, test cases
passed (from the summary line of the vitest shim, `tests/lib/vitest.js`)
and the time of all its runs.

`--json FILE` writes:

```json
{
  "date": "...", "node": "v26.13.1", "engines": ["quickjs", "interpreted", "wasm-host"], "mode": "linked",
  "libraries": {"zod": {"programs": 22, "cases": 205,
    "engines": {"quickjs": {"programs": 22, "cases": 205, "milliseconds": 933}}}},
  "programs": [{"name": "zod-base", "library": "zod", "expected": {"passed": 1, "total": 1},
    "engines": {"quickjs": {"status": "passed", "milliseconds": 87, "cases": {"passed": 1, "total": 1}}}}]
}
```

A program's engine entry has `error` when it failed, `output` when it did
not pass, and `build` (the CLI's milliseconds) for the Tinyscript engines.
