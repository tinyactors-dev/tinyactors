# The API map: @tinyactors/tinyscript and tinyscript

Every item of `@tinyactors/tinyscript`'s public API (`index.d.ts`, shared across
`"."`, `"./node"`, and `"./wasm"`) next to its native Node-API C export (`src/`),
its WebAssembly C export (`wasm/src/`), and the public C function in
`tinyscript/include/tinyscript.h` behind it. Every `core`-tier operation of
`tinyscript/spec/api.xml` is mapped directly. Keep this table in step with
`index.d.ts` whenever the API changes.

| API item | Native Node-API (`src/`) | WebAssembly (`wasm/src/`) | tinyscript (`include/tinyscript.h`) |
|---|---|---|---|
| `load(source?)`, `loadRuntime(source?)`, `open()`, `openRuntime()` | `ts_napi_version` | `WebAssembly.Instance` (zero imports), `ts_js_version` | `ta_tinyscript_version`, `ta_tinyscript_host_protocol_version` |
| `Tinyscript.backend` | `'node'` | `'wasm'` | native addon vs WebAssembly module |
| `Tinyscript.version` | `ts_napi_version` | `ts_js_version` | `ta_tinyscript_version` |
| `Tinyscript.hostProtocolVersion` | `ts_napi_version` | `ts_js_version` | `ta_tinyscript_host_protocol_version` |
| `Tinyscript.hasCompiler` | `open()` (`true`) vs `openRuntime()` (`false`) | `compile.c` (`1`) vs `no-compile.c` (`0`) | compiler capability flag |
| `Tinyscript.compile(source, options?)` | `ts_napi_compile`, `ts_napi_program_open` | `ts_js_compile_*`, `ts_js_program_open` | `ta_tinyscript_compile` (`TA_TINYSCRIPT_TARGET_BYTECODE`), `ta_tinyscript_program_open` |
| `Tinyscript.compileToBytes(source, options?)` | `ts_napi_compile` | `ts_js_compile_run` | `ta_tinyscript_compile` (`TA_TINYSCRIPT_TARGET_BYTECODE`) |
| `Tinyscript.compileToWASM(source, options?)` | `ts_napi_compile` | `ts_js_compile_run` | `ta_tinyscript_compile` (`TA_TINYSCRIPT_TARGET_WASM`) |
| `Tinyscript.loadImage(image)` | `ts_napi_program_open` | `ts_js_program_open` | `ta_tinyscript_program_open` |
| `Tinyscript.openEngine(options?)` | `ts_napi_engine_open` | `ts_js_engine_open` | `ta_tinyscript_engine_open` |
| `Program.image` | copy owned by `Program` | copy owned by `Program` | `ta_tinyscript_program_request.image` |
| `Program.disassemble()` | `ts_napi_program_disassemble` | `ts_js_program_disassemble` | `ta_tinyscript_disassemble` |
| `Program.close()`, `[Symbol.dispose]()` | `ts_napi_program_close` | `ts_js_program_close` | `ta_tinyscript_program_close` |
| `Engine.openSession(program, options?)` | `ts_napi_session_open` | `ts_js_session_stage_*`, `ts_js_session_open` | `ta_tinyscript_session_open` |
| `Engine.reload(program, offload, options?)` | `ts_napi_session_reload` | `ts_js_session_stage_time_zone`, `ts_js_session_reload` | `ta_tinyscript_session_reload` |
| `Engine.close()`, `[Symbol.dispose]()` | `ts_napi_engine_close` | `ts_js_engine_close` | `ta_tinyscript_engine_close` |
| `Session.call(name?, args?)` | `ts_napi_session_call` | `ts_js_call` | `ta_tinyscript_call` (with `cbor_args`) |
| `Session.run(fuel)` | `ts_napi_session_run` | `ts_js_run` | `ta_tinyscript_run` |
| `Session.reply(requestID, value?)` | `encodeReply`, `ts_napi_session_reply` | `encodeReply`, `ts_js_reply` | `ta_tinyscript_reply` (`TA_TINYSCRIPT_FRAME_REPLY`) |
| `Session.replyThrow(requestID, error)` | `encodeThrownReply`, `ts_napi_session_reply` | `encodeThrownReply`, `ts_js_reply` | `ta_tinyscript_reply` (`TA_TINYSCRIPT_FRAME_THROWN`) |
| `Session.replyFrame(frame)` | `ts_napi_session_reply` | `ts_js_reply` | `ta_tinyscript_reply` |
| `Session.resume(requestID, options?)` | `ts_napi_session_resume` | `ts_js_resume` | `ta_tinyscript_resume` |
| `Session.cancel()` | `ts_napi_session_cancel` | `ts_js_cancel` | `ta_tinyscript_cancel` |
| `Session.runJobs()` | `ts_napi_session_run_jobs` | `ts_js_run_jobs` | `ta_tinyscript_run_jobs` |
| `Session.endJob()` | `ts_napi_session_end_job` | `ts_js_end_job` | `ta_tinyscript_end_job` |
| `Session.collect()` | `ts_napi_session_collect` | `ts_js_collect` | `ta_tinyscript_collect` |
| `Session.readResult()`, `readResultCBOR()` | `ts_napi_session_read_result_cbor`, `decodeCBOR` | `ts_js_read_result_cbor`, `decodeCBOR` | `ta_tinyscript_read_result_cbor` |
| `Session.readException()` | `ts_napi_session_read_exception` | `ts_js_read_exception` | `ta_tinyscript_read_exception`, `ta_tinyscript_encode_utf8` |
| `Session.readSettled()` | `ts_napi_session_read_settled`, `ts_napi_session_read_result_cbor` | `ts_js_read_settled`, `ts_js_read_result_cbor` | `ta_tinyscript_read_settled`, `ta_tinyscript_read_result_cbor` |
| `Session.offload(options?)` | `ts_napi_session_offload` | `ts_js_session_offload` | `ta_tinyscript_session_offload` |
| `Session.drive(options?)` | pure JS driver loop in `lib/shared.mjs` | pure JS driver loop in `lib/shared.mjs` | `ta_tinyscript_run`, `ta_tinyscript_reply`, `ta_tinyscript_run_jobs`, `ta_tinyscript_end_job`, `ta_tinyscript_read_result_cbor`, `ta_tinyscript_read_exception`, `ta_tinyscript_read_settled` |
| `Session.close()`, `[Symbol.dispose]()` | `ts_napi_session_close` | `ts_js_session_close` | `ta_tinyscript_session_close` |
| `encodeCBOR`, `decodeCBOR`, `encodeReply`, `encodeThrownReply`, `decodeFrame` | pure JS strict host protocol v1 codec in `lib/shared.mjs` | pure JS strict host protocol v1 codec in `lib/shared.mjs` | `tinyscript/spec/host-protocol.xml` (version 1) |

## Intentionally omitted from the JavaScript surface

- `ta_tinyscript_shared_memory` (`SharedArrayBuffer` cross-thread blocks): offloading refuses shared memory and single-instance WebAssembly has no shared linear memory.
- `ta_tinyscript_compile_begin` / `_run` / `_reply` / `_close`: closed-world `files` covers in-memory module graphs; incremental host-driven `source.read` rounds belong to CLI/filesystem embedders.
- `ta_tinyscript_write_slot` / `read_cbor_slot` / `bind_global` / `read_globals` / `write_globals` / `save_result`: C-low-level slot and SCXML datamodel plumbing.
- `ta_tinyscript_runtime_image` / `ta_tinyscript_merge`: external WASM host linking utilities (`tinyscript build --target wasm`).
- `ta_tinyscript_cbor_*` C cursor functions: JavaScript encodes and decodes host protocol v1 CBOR directly with `encodeCBOR` / `decodeCBOR` / `decodeFrame`.
