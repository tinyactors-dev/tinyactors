# tinyscript Host Protocol Conformance Kit

This directory holds the independent, language-agnostic conformance harness for
tinyscript's host protocol (version 1, CBOR), driven directly from the normative
specification in [`../spec/host-protocol.xml`](../spec/host-protocol.xml)
(schema: [`../spec/host-protocol.xsd`](../spec/host-protocol.xsd)).

Anyone implementing **either side** — a host driving `libtinyscript` (or its
WebAssembly / Node-API / Swift / Kotlin builds), or an independent engine
speaking the same host protocol — can validate their implementation against the
normative byte-level vectors here.

## Export the vectors from the XML specification

```sh
sxml validate --schema=spec/host-protocol.xsd spec/host-protocol.xml
sxml xquery --method=json --context-item=spec/host-protocol.xml \
  spec/host-protocol-vectors.xq > build/host-protocol-vectors.json
```

Or run `mise run test` inside `tinyscript/`, which builds both reference
adapters and runs both sides automatically.

## Testing a host implementation (`--side=host`)

Write a small adapter program in any language that reads newline-delimited JSON
from `stdin` and writes one JSON line per request to `stdout`:

- **Input**: `{"op":"handle","requestHex":"<lowercase hex CBOR frame>"}`
- **Output (accepted)**: `{"accepted":true,"replyHex":"<lowercase hex CBOR frame>"}`
- **Output (rejected)**: `{"accepted":false,"reason":"..."}`

Your host adapter should handle:
- `clock.now([])` -> `[1, id, <integral epoch ms in [-8640000000000000, 8640000000000000]>]`
- `random.next([])` -> `[1, id, <number in [0, 1)>]`
- `console.write([v])` -> `[1, id, null]`
- `echo([v])` -> `[1, id, v]` (preserving minimal CBOR, `-0`, BigInt tags 2/3, UTF-8)
- Any other method -> `[2, id, {"name": "...", "message": "..."}]` (thrown reply)
- Reject all malformed frames (empty, wrong version, `requestId = 0`, wrong arity, trailing bytes, non-minimal heads, indefinite lengths, duplicate map keys, invalid UTF-8)

Run the harness against your host adapter:

```sh
node protocol/harness.mjs --side=host \
  --vectors=build/host-protocol-vectors.json -- <your-host-adapter-cmd>
```

Reference host adapter: [`host-adapter.mjs`](host-adapter.mjs).

## Testing an engine implementation (`--side=engine`)

Write an adapter program that reads newline-delimited JSON commands from `stdin`
and replies with one JSON line on `stdout`:

- `{"op":"start","script":"<TS/JS source>","hostBuffers":true|false}` -> `{"ok":true}`
- `{"op":"run","fuel":10000000}` ->
  - `{"status":"EFFECT","requestID":1,"instructions":...,"messageHex":"<hex>"}`
  - `{"status":"DONE"|"THROWN"|"LIMIT"|"TRAP"|"UNSUPPORTED","instructions":...,"result":"..."}`
- `{"op":"reply","replyHex":"<hex>"}` -> `{"status":"OK"|"INVALID"|"LIMIT"|"UNSUPPORTED"}`
- `{"op":"bufferCheck","id":"overlap-packet-scratch"|"overlap-workspace"|"replace-while-effect"|"run-while-effect-zero-fuel"}` -> `{"status":"INVALID"|"EFFECT"}`

Run the harness against your engine adapter:

```sh
node protocol/harness.mjs --side=engine \
  --vectors=build/host-protocol-vectors.json -- <your-engine-adapter-cmd>
```

Reference C11 engine adapter (against `libtinyscript.a`): [`engine-adapter.c`](engine-adapter.c).

## Target redesign (`spec/host-protocol-v2.xml` — packet `p2-host-protocol`)

[`../spec/host-protocol-v2.xml`](../spec/host-protocol-v2.xml) defines the
redesigned host protocol to be implemented in packet `p2-host-protocol` before
`fetch` lands, then reversioned back to version 1 as the sole public wire
format:

- **API-level versioning**: `ta_tinyscript_host_protocol_version()` replaces
  the overloaded slot-0 version/thrown field.
- **Five pure positional frame kinds**:
  - `[0, id, method, args]` — blocking sync request (`TA_TINYSCRIPT_EFFECT`)
  - `[1, id, method, args]` — pipelined async request (`TA_TINYSCRIPT_NOTIFY`, returns `Promise`)
  - `[2, id, result]` — value reply (sync return or async fulfillment)
  - `[3, id, error]` — thrown/rejected reply (including branded `DOMException`)
  - `[4, method, args]` — one-way notification (`TA_TINYSCRIPT_NOTIFY`, no `id`, no reply: `console.write`, `timer.cancel`, `request.cancel`, `notify()`)
- **Binary payloads**: `Uint8Array` maps bidirectionally to CBOR major-2 bytes.
- **Additional engine adapter ops for v2**:
  - `{"op":"run", ...}` may return `{"status":"NOTIFY","requestID":0|<id>,"instructions":...,"messageHex":"<hex>"}`
  - `{"op":"startJobs"}` -> calls `ta_tinyscript_run_jobs(realm)` and returns `{"status":"OK"|"DONE"|"INVALID"|"LIMIT"}`
  - `{"op":"bufferCheck","id":"protocol-version-api"|"collect-clears-effect-message"|"at-rest-with-host-buffers"|...}`

Run the v2 harness:

```sh
# Reference host adapter (passes today)
node protocol/harness.mjs --side=host \
  --vectors=build/host-protocol-v2-vectors.json -- node protocol/host-adapter.mjs --v2

# Engine acceptance suite (target for packet p2-host-protocol)
node protocol/harness.mjs --side=engine \
  --vectors=build/host-protocol-v2-vectors.json -- ./build/protocol-engine-adapter
```
