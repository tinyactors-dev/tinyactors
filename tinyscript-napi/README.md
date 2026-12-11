# @tinyactors/tinyscript

Run strict JavaScript and erasable TypeScript inside isolated, fuel-preemptible
realms in Node.js (22+), Bun, browsers, and edge Workers, with zero runtime
dependencies.

`@tinyactors/tinyscript` ships both a **native C11 Node-API addon** and
**zero-import WebAssembly** behind one identical TypeScript/JavaScript API:

- **`@tinyactors/tinyscript`** — default entry: uses the native Node-API addon
  in Node.js and Bun (falling back to WebAssembly on platforms without a
  prebuilt binary), and WebAssembly in browsers and Workers.
- **`@tinyactors/tinyscript/node`** — explicit native Node-API addon
  (`darwin-arm64`, `darwin-x64`, `linux-x64`, `linux-arm64`).
- **`@tinyactors/tinyscript/wasm`** — explicit zero-import WebAssembly backend
  (`tinyscript.wasm` and `tinyscript-runtime.wasm`).

Tinyscript compiles JavaScript and TypeScript directly to register bytecode
(or standard WebAssembly), isolates each execution in a lightweight `Session`,
preempts on an instruction fuel budget, routes all I/O through explicit host
protocol v1 CBOR frames, and offloads any running or paused session to bytes
for eviction and reload.

## Install

```sh
npm install @tinyactors/tinyscript
```

## Quick start

```js
import { load } from '@tinyactors/tinyscript';

const ts = await load();
const program = ts.compile(
  'export function total(items: { price: number; qty: number }[]): number { return items.reduce((s, i) => s + i.price * i.qty, 0); }',
  { filename: 'order.ts' },
);

const engine = ts.openEngine();
const session = engine.openSession(program);

session.call('total', [[{ price: 1200, qty: 2 }, { price: 350, qty: 1 }]]);
const step = session.run(1_000_000);
console.log(step.status, session.readResult()); // done 2750

session.close();
engine.close();
program.close();
```

In Node.js or Bun when you want synchronous initialization with the native
addon, call `open()` from `@tinyactors/tinyscript` or
`@tinyactors/tinyscript/node`:

```js
import { open } from '@tinyactors/tinyscript/node';

const ts = open();
```

To force WebAssembly explicitly in Node.js, Bun, or browsers:

```js
import { load } from '@tinyactors/tinyscript/wasm';

const ts = await load();
```

## Offload a running session to disk and reload it

Any non-trapped session (between calls, yielded mid-loop, parked on a host
request, or waiting on async replies) can be offloaded to bytes, evicted from
RAM, and reloaded into the exact state it stopped in:

```js
import { readFile, writeFile } from 'node:fs/promises';

const snap = session.offload();
await writeFile('session.bin', snap);
session.close();
const next = engine.reload(program, await readFile('session.bin'));
```

Pass a 32-byte `scopeKey` to authenticate offloads with HMAC-SHA-256:

```js
const bytes = session.offload({ scopeKey });
// Reloading with another program, runtime build, or scopeKey throws TinyscriptError (kind === 'stale').
const restored = engine.reload(program, bytes, { scopeKey });
```

## Host protocol v1 (clock, random, console, timers, and custom capabilities)

Guest code has zero ambient I/O. Step manually with `session.run(fuel)` and
`session.reply(requestID, value)` / `session.replyThrow(requestID, error)`, or
use `session.drive(hooks)` to wire explicit capabilities:

```js
import { load } from '@tinyactors/tinyscript';

const ts = await load();
const program = ts.compile(
  `
  import { request, requestAsync, notify } from "tinyscript:host";
  export async function quote(sku: string): Promise<number> {
    const base = request("catalog.price", [sku]);
    const tax = await requestAsync("tax.rate", ["AU"]);
    notify("audit.quoted", [sku, base]);
    return Math.round(base * (1 + tax));
  }
`,
  { typescript: true },
);

const engine = ts.openEngine();
const session = engine.openSession(program);
session.call('quote', ['sku-1']);

const price = await session.drive({
  fuel: 5_000_000,
  onRequest: (method, [sku]) => (method === 'catalog.price' ? 2000 : 0),
  onAsyncRequest: async (method) => (method === 'tax.rate' ? 0.1 : 0),
  onNotify: (method, args) => console.log(method, args),
});
console.log(price); // 2200

session.close();
engine.close();
program.close();
```

## Runtime-only mode (precompiled `.tsb` images)

When you compile `.tsb` images ahead of time, use `loadRuntime()` (on
WebAssembly, this instantiates the smaller `tinyscript-runtime.wasm` binary
without the compiler or parsers; on native Node-API, it opens a runtime-only
handle that refuses compilation):

```js
import { loadRuntime } from '@tinyactors/tinyscript/wasm';

const runtime = await loadRuntime();
const program = runtime.loadImage(precompiledBytes);
```

## Resource cleanup

Close sessions before their engine and program (`session.close()`,
`engine.close()`, `program.close()`). Every handle also implements
`[Symbol.dispose]()` for `using` declarations.

## License

MIT (`LICENSE`), with third-party notices in `LICENSE.fdlibm` and
`UNICODE-LICENSE.txt`.
