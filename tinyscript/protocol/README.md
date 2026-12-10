# tinyscript Host Protocol Conformance Kit

This directory holds the independent, language-agnostic conformance harness for
tinyscript's host protocol (version 2, CBOR), driven directly from the normative
specification in [`../spec/host-protocol-v2.xml`](../spec/host-protocol-v2.xml)
(schema: [`../spec/host-protocol.xsd`](../spec/host-protocol.xsd)). Version 1,
[`../spec/host-protocol.xml`](../spec/host-protocol.xml), is kept as a record
(`status="removed"`); the engine no longer speaks it.

The specification's `<examples>` walk through five interactions call by call: a
sync request, pipelined async requests answered out of order, `console.write`
notifications, a `promise.rejection` report and a thrown reply. Every frame they
show is a frame of a conformance vector or an embedding test, byte for byte.

Anyone implementing **either side** — a host driving `libtinyscript` (or its
WebAssembly / Node-API / Swift / Kotlin builds), or an independent engine
speaking the same host protocol — can validate their implementation against the
normative byte-level vectors here.

## Export the vectors from the XML specification

```sh
sxml validate --schema=spec/host-protocol.xsd spec/host-protocol-v2.xml
sxml xquery --method=json --context-item=spec/host-protocol-v2.xml \
  spec/host-protocol-vectors.xq > build/host-protocol-v2-vectors.json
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
- `clock.now([])` -> `[2, id, <integral epoch ms in [-8640000000000000, 8640000000000000]>]`
- `random.next([])` -> `[2, id, <number in [0, 1)>]`
- `console.write` and the other notifications (`[4, method, args]`) -> no reply (`{"accepted":true,"noReply":true}`)
- `echo([v])` -> `[2, id, v]` (preserving minimal CBOR, `-0`, BigInt tags 2/3, UTF-8)
- Any other method -> `[3, id, {"name": "...", "message": "..."}]` (thrown reply)
- Reject all malformed frames (empty, wrong kind, `request ID 0`, wrong arity, trailing bytes, non-minimal heads, indefinite lengths, duplicate map keys, invalid UTF-8)

Run the harness against your host adapter:

```sh
node protocol/harness.mjs --side=host \
  --vectors=build/host-protocol-v2-vectors.json -- <your-host-adapter-cmd>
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
- `{"op":"bufferCheck","id":"overlap-packet-scratch"|"overlap-workspace"|"run-while-effect-zero-fuel"|...}` -> `{"status":"OK"|"INVALID"|"EFFECT"}`

Run the harness against your engine adapter:

```sh
node protocol/harness.mjs --side=engine \
  --vectors=build/host-protocol-v2-vectors.json -- <your-engine-adapter-cmd>
```

Reference C11 engine adapter (against `libtinyscript.a`): [`engine-adapter.c`](engine-adapter.c).

## Frames

Every realm speaks version 2. Frames start with their kind:

- `[0, id, method, args]` — sync request (`TA_TINYSCRIPT_EFFECT`)
- `[1, id, method, args]` — async request from `requestAsync` (`TA_TINYSCRIPT_NOTIFY`, a `Promise`)
- `[2, id, result]` — value reply; `[3, id, error]` — thrown reply (a branded `DOMException` for its names)
- `[4, method, args]` — one-way notification (`TA_TINYSCRIPT_NOTIFY`, no id, no reply)

`Uint8Array` maps to CBOR byte strings both ways.

### Generated from the specification

`mise run protocol-generate` writes, with `spec/host-protocol-generate.xq`:

- `src/host-protocol.inc` — frame kinds, each frame's validation rules (read by
  `ta_wire_read_frame`), the built-in methods, the status values;
- `protocol/host-protocol-states.inc` — the transition table the engine adapter
  checks after every call it makes (a call with no row is reported as `"violation"`,
  which fails the harness);
- `protocol/generated.mjs` — the same tables for the harness, `cbor.mjs`'s
  `decodeV2Frame` and the host adapter.

`mise run spec` fails when a checked-in one is stale. `spec/host-protocol-vectors.xq`
adds negative vectors mutated from each frame's example (wrong and unknown kinds,
non-minimal heads, id 0, arity, indefinite lengths, trailing bytes, truncation).

### More engine adapter operations

- `run` may answer `NOTIFY` with `requestID` (0 for a notification) and `messageHex`;
- `{"op":"startJobs"}` calls `ta_tinyscript_run_jobs`; `{"op":"collect"}` collects;
  `{"op":"park"}` opens and closes another realm on the executor, parking this one.

Engine vector steps beyond request/notification: `run` (expect a status, message,
id, result), `reply` (expect OK or a refusal), `start-jobs`, `collect`, `park`,
`async-requests` (many in flight) and `replies` (answered ascending, descending
or odd ids first).

```sh
mise run protocol     # host and engine sides
```
