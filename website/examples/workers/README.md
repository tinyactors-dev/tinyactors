# Actors in a Cloudflare Worker

The program of the guide "Run actors in a Cloudflare Worker"
(`content/guides/workers.xml`): a Worker whose one Durable Object, `Shop`,
holds a tinyactors host with every order of a shop as an actor, on
`@tinyactors/wasm` 0.4.0 and its quickjs datamodel.

- `worker.mjs`: the Worker. It imports the WebAssembly module (workerd
  refuses to compile one from bytes at run time: `CompileError:
  WebAssembly.compile(): Wasm code generation disallowed by embedder`),
  compiles `order.scxml` and routes `/orders/*` to the object.
- `shop.mjs`: the object. Orders past `resident` hibernate into its SQLite
  storage; after each request it commits the host's snapshot and the
  blobs written since the last commit in one transaction, and sets its
  alarm at the host's next deadline. A new instance restores the snapshot.
- `wrangler.jsonc`: the Worker's config. Its `define` gives
  `import.meta.url` a value, which `@tinyactors/wasm` 0.4.0 reads when it
  is imported (issue tinyactors:tinyactors:14); without it the Worker
  stops at start with `TypeError: Invalid URL string.`
- `main.mjs`: the same object in Node.js over a stand-in for its `ctx`
  (node:sqlite), through an eviction and the alarm. `mise run test` runs
  it and compares what it prints with `output.txt`.

Run it in workerd, locally, with no Cloudflare account:

```sh
npm install
npx wrangler@4.146.0 dev
curl -X POST localhost:8787/orders/order-1/add -d '"book"'
curl -X POST localhost:8787/orders/order-1/checkout
# stop wrangler dev (Ctrl-C) and start it again: the object is new
curl localhost:8787/orders/order-1
```

The last request answers
`{"order":"order-1","state":"awaiting_payment","items":["book"]}`: the
new instance restored the order from the object's storage.

## Measured

2026-11-28, wrangler 4.146.0 (`wrangler dev`, workerd on this machine),
x86_64 Linux 6.18, Intel Xeon @ 2.10GHz, 4 CPUs, 16 GiB. The object of
`shop.mjs` with a route added for the measurement that spawns N orders,
sends each one `add`, waits for the host to go idle and commits. Times are
`curl`'s total for one request, so they include HTTP on localhost.

| orders in the object | resident | core's region (`hostStats`) | snapshot |
|---|---|---|---|
| 1,000 | 100 | 857,617 B | 875,944 B |
| 10,000 | 100 | 4,306,673 B | 4,325,304 B |
| 20,000 | 100 | 8,944,657 B | 8,963,680 B |
| 10,000 | 10,000 | 5,750,705 B | 7,400,512 B |
| 20,000 | 20,000 | 10,681,361 B | 14,020,064 B |

| request | time |
|---|---|
| the first to a new, empty object (the module instantiated, a host made) | 83 ms |
| the first after a restart, with 10,000 orders to restore (4.3 MB) | 61 ms |
| a read of one order, with 10,000 in the object | 4 ms |
| an event that spawns an order, with 10,000 in the object (the 4.3 MB snapshot rewritten) | 41 to 52 ms |

The snapshot is the host's memory, so each request writes all of it: its
size, not the number of requests, sets an object's cost. workerd's
process grew by about 7 KB of resident memory per order with every order
resident, garbage included; an isolate's own memory is not visible
locally.
