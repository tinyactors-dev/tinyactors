# Changelog: tinyscript-js

What changed in @tinyactors/tinyscript in each release. The summary of a release
is written for someone upgrading; the lists below it are generated from the
commits and from the public API (docs/adr/0002-changelogs.md).

## [0.1.0] - 2026-12-10

### Summary

Initial release of `@tinyactors/tinyscript`: Tinyscript's JavaScript and
TypeScript compiler and isolated runtime as a zero-import WebAssembly package
for Node.js 22+ and browsers, with TypeScript declarations and zero runtime
dependencies.

Ships both the full `tinyscript.wasm` (compiler + runtime, loaded with `load()`)
and the smaller runtime-only `tinyscript-runtime.wasm` for precompiled `.tsb`
images (`loadRuntime()`). Exposes every core operation of Tinyscript's embedding
API (`Program`, `Engine`, `Session`, fuel preemption, host protocol v1 sync and
async requests, replies, notifications, generator suspension/resumption,
garbage collection, and authenticated session offload/reload) alongside a
strict host protocol v1 CBOR codec and an explicit capability driver
(`Session.drive()`).
