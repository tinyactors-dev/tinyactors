# Changelog: tinyscript

What changed in tinyscript in each release. The summary of a release
is written for someone upgrading; the lists below it are generated from the
commits and from the public API (docs/adr/0002-changelogs.md).

## [0.1.0] - 2026-12-10

### Summary

Initial release of Tinyscript, a freestanding C11 JavaScript and TypeScript engine that compiles strict JavaScript and erasable TypeScript ahead of time to register bytecode (for its built-in interpreter) or standard WebAssembly (for external WebAssembly hosts).

The runtime isolates each execution in a small session with its own heap, allocates nothing of its own, and preempts on a caller-supplied fuel budget (`TA_TINYSCRIPT_YIELD`). It performs no ambient I/O: guest I/O and host capabilities (clock, randomness, console, timers and embedder-defined calls) cross the boundary as CBOR frames of the host protocol (version 1: sync requests, pipelined async requests, notifications and host value or thrown replies). Any untrapped session without shared memory, including one paused mid-run or waiting on the host, can offload to bytes, close and reload on an engine of the same build with the same program and scope key. At the pinned test262 commit, Tinyscript passes all 49,697 non-staging in-scope strict-mode tests (77 strict-mode tests skipped by policy, plus one staging resource-limit test).

Release archives ship two prebuilt CLI variants per target (`tinyscript` with embedded WebAssembly runtimes and `tinyscript-no-wasm` without them), each paired with `libtinyscript-runtime.a` for running ahead-of-time `.tsb` images without linking the compiler and the C11/C++ header `include/tinyscript.h`, plus a source tarball containing the full compiler, runtime, CLI sources and generated tables. Every tarball carries Tinyscript's MIT `LICENSE` alongside third-party `LICENSE.fdlibm` and `UNICODE-LICENSE.txt` notices.

