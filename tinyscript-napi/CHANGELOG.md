# Changelog: tinyscript-napi

What changed in @tinyactors/tinyscript in each release. The summary of a release
is written for someone upgrading; the lists below it are generated from the
commits and from the public API (docs/adr/0002-changelogs.md).

## [0.1.0] - 2026-12-11

### Summary

Initial release of `@tinyactors/tinyscript`: Tinyscript's JavaScript and
TypeScript compiler and isolated runtime shipped as one npm package with both
a native C11 Node-API addon and zero-import WebAssembly behind a single shared
ESM/TypeScript API (`@tinyactors/tinyscript`, `@tinyactors/tinyscript/node`,
and `@tinyactors/tinyscript/wasm`).

Prebuilt native Node-API addons cover macOS (arm64, x64) and Linux (x64, arm64,
glibc and musl) via optional platform packages (`@tinyactors/tinyscript-darwin-arm64`,
`@tinyactors/tinyscript-darwin-x64`, `@tinyactors/tinyscript-linux-x64-gnu`,
`@tinyactors/tinyscript-linux-arm64-gnu`). The WebAssembly entry ships both the
full `tinyscript.wasm` (compiler + runtime, `load()`) and the smaller
runtime-only `tinyscript-runtime.wasm` (`loadRuntime()`) for browsers, Workers,
Node.js 22+, and Bun.

Exposes every core operation of Tinyscript's embedding API (`Tinyscript`,
`Program`, `Engine`, `Session`, fuel preemption, host protocol v1 sync and
async requests, replies, notifications, generator suspension/resumption,
garbage collection, and authenticated session offload/reload) alongside a
strict host protocol v1 CBOR codec and an explicit capability driver
(`Session.drive()`).
