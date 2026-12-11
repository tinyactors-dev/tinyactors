# AGENTS.md: tinyscript-napi

`@tinyactors/tinyscript`: Tinyscript for JavaScript and TypeScript, shipping
one npm package with three subpath exports over one shared API (`index.d.ts`):

- `@tinyactors/tinyscript` (`"."`): conditional exports (`"node"` uses the native
  Node-API addon when installed and falls back cleanly to WebAssembly on
  unsupported platforms; `"browser"` and `"default"` use WebAssembly).
- `@tinyactors/tinyscript/node` (`"./node"`): explicit native C11 Node-API addon,
  backed by optional per-platform packages (`@tinyactors/tinyscript-darwin-arm64`,
  `@tinyactors/tinyscript-darwin-x64`, `@tinyactors/tinyscript-linux-x64-gnu`,
  `@tinyactors/tinyscript-linux-arm64-gnu`).
- `@tinyactors/tinyscript/wasm` (`"./wasm"`): explicit zero-import WebAssembly
  backend (`wasm/tinyscript.wasm` and `wasm/tinyscript-runtime.wasm`) for
  browsers, Workers, Node.js 22+, and Bun.

The repository root's `AGENTS.md` and `tinyscript/AGENTS.md` apply too.

## Layers

- **`src/` is the native C11 Node-API layer:** includes only
  `tinyscript/include/tinyscript.h` and `<node_api.h>`, never `tinyscript/src/`
  internals. Uses `napi_wrap` + `napi_type_tag_object`, tracks native memory
  with `napi_adjust_external_memory`, keeps zero mutable globals (per-env state
  lives in `napi_set_instance_data`), and tracks open sessions so GC
  finalization order never causes use-after-free.
- **`wasm/src/` is the freestanding WebAssembly C layer:** includes only
  `tinyscript/include/tinyscript.h` and imports nothing from the WebAssembly
  host (`CRelease.wasm_interface` verifies zero imports on both binaries).
- **`lib/shared.mjs` is the shared public API:** `Tinyscript`, `Program`,
  `Engine`, `Session`, `TinyscriptError`, `CBORError`, the strict host protocol
  v1 CBOR codec, and `Session.drive()`, over one driver contract implemented by
  `lib/native-driver.mjs` and `wasm/lib/wasm-driver.mjs`. Contains zero Node.js
  built-in imports.
- **What Tinyscript lacks is a change to `tinyscript/`**, never a workaround
  here.

## Rules

- **At most three parameters** for every C function in `src/` and `wasm/src/`
  (`mise run lint` runs `ast-grep test` and `ast-grep scan`).
- **No mutable globals** in `src/` (`no-mutable-globals-native`).
- **Zero WebAssembly imports** on both `wasm/tinyscript.wasm` and
  `wasm/tinyscript-runtime.wasm`.
- **Constants are enums or `static const`, never `#define`** (except include
  guards and visibility attributes).
- **No hidden host defaults:** `Session.drive()` never reads `Date.now()`,
  `Math.random()`, or `setTimeout` unless the caller provides the hook.
- **No arbitrary truncation:** every variable-length C call grows its buffer on
  `TA_TINYSCRIPT_LIMIT`.

## Tasks

- `mise run build`: ensures `tinyscript`'s generated headers and parsers are
  fresh, compiles `build/tinyscript.node` with `Toolchain::Target.host`, and
  builds `wasm/tinyscript.wasm` and `wasm/tinyscript-runtime.wasm` with
  `Toolchain::Target.release('wasm32-freestanding')` (verifying zero imports).
- `mise run lint`: `ast-grep test` + `ast-grep scan`, `docs/api-map.md` check
  against `tinyscript/include/tinyscript.h`, TypeScript check of `index.d.ts`
  via `tsc`, build script portability, and acronym case.
- `mise run test`: lint, build, Node.js and Bun test runs covering `.`,
  `./node`, `./wasm`, cross-backend parity, and Chromium browser tests, plus
  `mise run pack`.
- `mise run pack`: cross-compiles all 4 native release targets with Zig
  (`Toolchain::Target.release`), verifies symbols with `Toolchain::Binary`,
  packs the 4 platform packages and `@tinyactors/tinyscript` into
  `build/packages/`, and smoke-tests all three import paths (`.`, `./node`,
  `./wasm`) in fresh temp directories under Node.js, Bun, and Chromium.
- `mise run release`: modeled on `tinyactors-napi/mise/tasks/release` (dry run
  by default; `--publish` stages on npm and mirrors).

## Commits and the changelog

Scope `tinyscript-napi` (`feat(tinyscript-napi): ...`); a change to Tinyscript
itself is its own commit scoped `tinyscript`. The changelog follows ADR 0002
(`mise run changelog:check tinyscript-napi`).
