# AGENTS.md: tinyscript-js

`@tinyactors/tinyscript`: Tinyscript for JavaScript and TypeScript, in Node.js
and browsers, shipping two zero-import WebAssembly modules (`tinyscript.wasm`
with the compiler and runtime, and `tinyscript-runtime.wasm` for precompiled
`.tsb` bytecode images) and an ESM/TypeScript API (`index.mjs`, `index.d.ts`)
above them. The repository root's `AGENTS.md` and `tinyscript/AGENTS.md` apply
too.

## Whom it serves

First the application developer writing JavaScript or TypeScript who runs
isolated guest JS/TS code in Node.js, browsers, or edge runtimes with fuel
preemption, explicit host protocol v1 capabilities, and session offload/reload.
Then the maintainers. Every API item maps directly to `tinyscript/include/tinyscript.h`
(`docs/api-map.md`), with `Session.drive()` built strictly over `Session`'s own
public methods.

## Layers

- **`src/js.c`, `src/compile.c`, `src/no-compile.c` are the C layer:** they
  include only `tinyscript/include/tinyscript.h`, never `tinyscript/src/`
  internals, and import nothing from the WebAssembly host. Inputs cross through
  one growable scratch buffer, outputs through one growable output buffer, and
  structured scalars through `ts_js_info`. Dynamic buffers retry on
  `TA_TINYSCRIPT_LIMIT` with the exact required length; nothing silently
  truncates.
- **`index.mjs` is the API:** `Tinyscript`, `Program`, `Engine`, `Session`,
  `TinyscriptError`, `CBORError`, and the strict host protocol v1 CBOR codec.
  All intrinsics are captured once at module load, every handle tracks closed
  state and ownership (`Program` and `Engine` refuse `close()` while sessions
  are open), and a `#busy` flag guards against reentrant calls.
- **What Tinyscript lacks is a change to `tinyscript/`**, never a workaround
  here.

## Rules

- **At most three parameters** for every C function (`mise run test` runs
  `ast-grep scan` over `src/`).
- **Zero WebAssembly imports** on both `tinyscript.wasm` and
  `tinyscript-runtime.wasm` (`mise run build` verifies both with
  `CRelease.wasm_interface`).
- **Constants are enums or `static const`, never `#define`** (except include
  guards and `TS_JS`).
- **No hidden host defaults:** `Session.drive()` never reads `Date.now()`,
  `Math.random()`, or `setTimeout` unless the caller provides the hook.
- **No arbitrary truncation:** every variable-length C call grows its buffer on
  `TA_TINYSCRIPT_LIMIT`.

## Tasks

- `mise run build`: ensures `tinyscript`'s generated headers are fresh, builds
  `tinyscript.wasm` and `tinyscript-runtime.wasm` with
  `Toolchain::Target.release('wasm32-freestanding')`, and verifies zero imports.
- `mise run test`: runs `ast-grep scan`, `mise run build`, `node --test` over
  `test/` (including `spec/api.xml` core scenarios and Chromium via Playwright
  or `agent-browser`), and `mise run pack`.
- `mise run pack`: stages `LICENSE`, `LICENSE.fdlibm`, and
  `UNICODE-LICENSE.txt`, packs into `build/pack/`, verifies the tarball listing,
  installs it offline into a temp directory, and runs a smoke test importing
  `@tinyactors/tinyscript` by name. Publishing (`npm publish`) is the
  maintainer's.

## Commits and the changelog

Scope `tinyscript-js` (`feat(tinyscript-js): ...`); a change to Tinyscript
itself is its own commit scoped `tinyscript`. The changelog follows ADR 0002
(`mise run changelog:check tinyscript-js`).

## Layout

```
README.md, CHANGELOG.md, package.json, mise.toml, sgconfig.yml
index.mjs, index.d.ts   ESM API, host protocol v1 CBOR codec, and types
src/                    js.h, js.c, compile.c, no-compile.c
docs/api-map.md         each API item -> C layer -> tinyscript.h
tools/lint/rules/       ast-grep rule (at-most-three-parameters)
test/                   package.test.mjs (Node), browser.test.mjs (Chromium)
mise/tinyscript_js.rb   shared helpers
mise/tasks/             build, test, pack
tinyscript.wasm, tinyscript-runtime.wasm, build/   built (not in git)
```
