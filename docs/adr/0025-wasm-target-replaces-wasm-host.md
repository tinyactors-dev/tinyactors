# ADR 0025: `--target wasm` replaces `--target wasm-host` and retires the unrunnable WASM target

**Status:** Accepted (2026-12-08, maintainer decision).
**Date:** 2026-12-08

## Whom it serves first, and who pays

Following [docs/roles.md](../roles.md):

- **First: the application developer and CLI user**, who expects
  `tinyscript build --target wasm app.ts` to produce a runnable WebAssembly
  module (and `--no-link` when they want the unmerged user module alone),
  without encountering a dead `--target wasm` format beside an internal
  sounding `--target wasm-host`.
- **Then: the C embedder and binding author** ([ADR 0024](0024-tinyscript-api-and-binding-architecture.md)),
  who gets a two-choice `ta_tinyscript_target` enum (`bytecode` or `wasm`)
  where every compiled target actually runs.
- **Then: tinyscript maintainers**, who stop maintaining a third unrunnable
  image variant and whose disassembly tests now inspect the real bytecode
  and WebAssembly output that users run.
- **What already answers parts of this:**
  - `tinyscript build --target wasm-host` already links a standalone
    runnable `.wasm` module against the embedded `tinyscript-runtime.wasm`
    (`--runtime full|core|PATH`) and already supports `--no-link` for the
    unmerged user module (`tinyscript/tools/main.c:2170-2190`).
  - `ta_tinyscript_runtime_image` (`tinyscript/src/wasm-host.c`) already
    lets `tinyscript run` execute a `wasm-host` module on the native VM.
- **Who pays:**

  | Cost | What |
  |---|---|
  | per event, per actor, memory | zero |
  | code size | shrinks slightly (removes the third target branch in `compiler.c`, `emit-bc.c`, `emit.c`, `interpreter.c`, `tools/main.c`, and `spec/cli.xml`) |
  | in-repo migration | one breaking rename across `tinyscript/include/tinyscript.h`, `tinyscript/spec/cli.xml`, `tinyscript/src/`, `tinyscript/tools/`, `tinyscript/tests/`, `tinyscript/mise/`, `tinyscript/docs/`, and `website/sites/tinyscript/` (allowed pre-1.0 under root `AGENTS.md`) |
  | disassembly & emitter tests | ~25 cases in `tinyscript/tests/cases/disassemble.xml`, `compile.xml`, `results.xml`, `modules.xml`, `typescript.xml`, and `tests/embedding/compiler.c` must migrate off the retired target (see "Disassembly and emitter tests" below) |

- **Out of scope:**
  - Changing the internal `.tsb` container format (a `bytecode` image still
    uses `emit.c`'s container with `tinyscript.bc` and stub `unreachable`
    bodies).
  - Changing the `tinyscript-runtime.wasm` ABI or merger format itself.

## Context

`tinyscript/include/tinyscript.h:85-95` currently exposes three compile
targets (`DEFAULT` aliases `BYTECODE`):

```c
typedef enum {
    TA_TINYSCRIPT_TARGET_DEFAULT = 0,
    TA_TINYSCRIPT_TARGET_BYTECODE = 1,
    TA_TINYSCRIPT_TARGET_WASM = 2,      /* Clean WebAssembly only (omits tinyscript.bc). */
    TA_TINYSCRIPT_TARGET_WASM_HOST = 3, /* WebAssembly for an external engine linked with tinyscript-runtime.wasm. */
} ta_tinyscript_target;
```

This three-way split is historical residue from two earlier milestones:

1. **The internal WebAssembly stack interpreter is gone.** Packet
   `p2-bytecode-backend` (landed in `eecad00f`) retired `ta_executor_run`,
   `src/bytecode.c`, and `prepare.c`'s stack-to-register re-lifter. Every
   function on Tinyscript's native VM runs on `ta_run_bc` from
   `tinyscript.bc`.
2. **A `TA_TINYSCRIPT_TARGET_WASM` image cannot run anywhere** (except a
   pure-scalar module with zero runtime imports such as `bench/scalar.js`):
   - Tinyscript's native VM rejects it with `TA_TINYSCRIPT_UNSUPPORTED`:
     `"a function without register code: a --target wasm image runs in a
     WebAssembly host (build it with --target wasm-host for Node.js or
     Wasmtime)"` (`tinyscript/src/interpreter.c:5950-5968`).
   - External WebAssembly engines (Node.js, Wasmtime, browsers) cannot link
     it with `tinyscript-runtime.wasm` because it defines private memory
     and a private exception tag, emits unsuffixed variable-width
     `tinyscript.<name>` imports, omits the shadow GC stack, and omits
     `tinyscript.bc` (`tinyscript/docs/wasm-host.md:16-25`).
3. **Only disassembly and compiler-shape tests still pass `--target wasm`**
   (`tests/cases/disassemble.xml`, `tests/cases/compile.xml`,
   `tests/cases/results.xml`, `tests/cases/modules.xml`,
   `tests/cases/typescript.xml`, `tests/embedding/compiler.c:410,493`, and
   `tinyscript inspect --target wasm`).

Keeping an unrunnable `--target wasm` while asking every real WebAssembly
user to type `--target wasm-host` contradicts both user expectations and
this repository's pre-1.0 rule ("one way to do each thing; remove what
nothing uses").

## Decision

### 1. Reduce compile targets to two: `bytecode` and `wasm`

- **C API (`tinyscript/include/tinyscript.h` and `spec/api.xml`):**
  - Remove `TA_TINYSCRIPT_TARGET_WASM_HOST` in place (no deprecated alias).
  - `TA_TINYSCRIPT_TARGET_WASM = 2` takes the semantics of former
    `TA_TINYSCRIPT_TARGET_WASM_HOST`: WebAssembly compiled for external
    engines against `tinyscript-runtime.wasm` (shared imported memory and
    exception tag, arity-suffixed imports, shadow GC stack, and
    `tinyscript.bc` for suspending functions and native `tinyscript run`
    execution).
  - `TA_TINYSCRIPT_TARGET_DEFAULT = 0` and `TA_TINYSCRIPT_TARGET_BYTECODE = 1`
    remain unchanged (register bytecode `.tsb` for Tinyscript's native VM).
- **CLI (`tinyscript/spec/cli.xml`, `tinyscript/tools/main.c`):**
  - `--target` accepts `bytecode` (default) or `wasm`.
  - `tinyscript build --target wasm app.ts` writes standalone runnable
    `app.wasm` linked with `--runtime full` (default), `--runtime core`, or
    a runtime `.wasm` path.
  - `tinyscript build --target wasm --no-link app.ts` writes the unmerged
    user module `app.wasm` (for multi-module / shared-runtime hosting or
    inspection).
  - `tinyscript compile --target wasm app.ts` writes the unmerged user
    module `app.wasm`; `--link RUNTIME.wasm` merges it.
  - `tinyscript run --target wasm app.ts` compiles and runs via the WASM
    target path (replacing `run --target wasm-host`).
  - `tinyscript inspect --target wasm app.ts` inspects the compiled
    WebAssembly output.
  - Diagnostics update accordingly (`--runtime needs --target wasm`,
    `--link needs --target wasm`, `--target takes bytecode or wasm, not ...`).

### 2. Retire the unrunnable WASM-only target branch cleanly

Inside `tinyscript/src/`:

- `emit.c`: `ta_host_abi(image)` becomes
  `image->target == TA_TINYSCRIPT_TARGET_WASM`. (The `!ta_host_abi(image)`
  path still emits the `.tsb` container for `TA_TINYSCRIPT_TARGET_BYTECODE`,
  so do not delete it — only remove the dead "WASM without `tinyscript.bc`"
  checks at `emit.c:963`, `emit-bc.c:2081,2115`, and `compiler.c:962`.)
- `compiler.c:843,986`: clamp valid targets to `<= TA_TINYSCRIPT_TARGET_WASM`;
  keep the `image.input_memory` refusal on `TA_TINYSCRIPT_TARGET_WASM`
  (updating the diagnostic text from `wasm-host` to `wasm`).
- `protocol.c:238`: `bool automaton = target == TA_TINYSCRIPT_TARGET_WASM;`
  (retaining the existing rule until regex memory-table lowering is retired
  separately).
- `interpreter.c:5950-5968`: keep the defensive `TA_TINYSCRIPT_UNSUPPORTED`
  guard for hand-crafted or corrupted images lacking register code,
  updating its message so it no longer mentions `--target wasm-host`.

### 3. Disassembly and emitter tests (`disassemble.xml`, `inspect --target wasm`)

Removing the old `--target wasm` reveals an existing subtlety in
`tinyscript/tools/main.c:1700` and `tinyscript/src/wasm.c:1778-1792`:

- `ta_disassemble_function` prints register bytecode whenever
  `function->bc != NULL` (`wasm.c:1788-1791`).
- `process_image` (`tools/main.c:1700`) converts a host-ABI module with
  `ta_tinyscript_runtime_image` before calling `ta_tinyscript_prepare`,
  which replaces shadowed and interpreted WASM bodies with `unreachable`
  while keeping `tinyscript.bc`.

Consequently, simply changing `--target wasm-host` to `--target wasm` in
`tests/cases/disassemble.xml` would make `tinyscript disassemble` print
register bytecode (or `unreachable` stubs) instead of WebAssembly
instructions. The migration handles this directly:

1. **Make `disassemble` / `inspect --target wasm` actually show WebAssembly
   bodies for `--target wasm` images.** When disassembling an unmerged
   `--target wasm` module (or when `inspect --target wasm` runs), decode
   and print its real WebAssembly bodies without clobbering shadowed
   functions via `ta_tinyscript_runtime_image` and without shadowing them
   behind `function->bc`.
2. **Migrate the ~25 test cases in `tests/cases/disassemble.xml`,
   `compile.xml`, `results.xml`, `modules.xml`, `typescript.xml`, and
   `tests/embedding/compiler.c`:**
   - Tests asserting lowering properties (shape slots, `shape_literal`,
     `array_length`, `value_read_field`, direct `call` targets) assert
     against the real `--target wasm --no-link` disassembly (accounting for
     arity-suffixed import names such as `shape_literal/3` and the
     `tinyscript.globals` helper, or omitting `tinyscript.globals` when a
     module has no globals or shadow stack so pure-scalar modules still
     have one function) or against the `.tsb` register bytecode where the
     property is backend-neutral.
   - Remove the obsolete test assertions that verified a `--target wasm`
     image returns `TA_TINYSCRIPT_UNSUPPORTED` from `ta_tinyscript_run`
     (`tests/embedding/compiler.c:444,505`, `tests/cases/language.xml:1430`),
     keeping one synthetic-image test if coverage of the missing-`bc` guard
     in `interpreter.c:5965` is still desired.

### 4. Coordination and docs sequence

1. **First (`tinyscript/`):** land the C API, CLI, emitter, disassembly,
   and test migration in `tinyscript/` (renaming `--target wasm-host` to
   `--target wasm`, updating `tinyscript/docs/wasm-host.md` or renaming it
   to `docs/wasm.md`, and updating `tinyscript/spec/tinyscript.xml`).
2. **Immediately after (`website/sites/tinyscript/`):** update all public
   website pages, hero tabs, `/docs/install/`, `/docs/embedding/`,
   `/docs/wasm-host/` (or `/docs/wasm/`), examples, and benchmarks from
   `--target wasm-host` to `--target wasm` and redeploy. Do not publish
   `--target wasm` on the live site before the shipped binary accepts it.

## Consequences

- **Simpler UX:** `tinyscript build --target wasm app.ts` does what every
  user expects on the first try; `--no-link` cleanly expresses "give me
  just the unmerged user `.wasm` module."
- **Honest test coverage:** `disassemble` and `inspect --target wasm`
  inspect the WebAssembly code that actually executes in Node.js, Wasmtime,
  and browsers instead of a dead intermediate variant.
- **No silent breakage on the website:** website docs stay accurate to the
  current binary until the `tinyscript/` rename lands, then switch in one
  commit.
- **Trade-off:** pure-scalar programs compiled with `--target wasm --no-link`
  include the `tinyscript.globals` export/import plumbing unless `emit.c`
  omits it when `binding_count == 0 && flag_count == 0 && !shadow.used`.
  Skipping `tinyscript.globals` in that zero-global case is a small follow-up
  that keeps pure-scalar modules zero-import and single-function.
