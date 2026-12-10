# @tinyactors/tinyscript

Run strict JavaScript and erasable TypeScript inside isolated, fuel-preemptible
WebAssembly realms in Node.js (22+) and browsers, with zero runtime
dependencies and zero WebAssembly host imports.

Tinyscript compiles JavaScript and TypeScript directly to register bytecode
(or standard WebAssembly), isolates each execution in a lightweight `Session`,
preempts on an instruction fuel budget, routes all I/O through explicit host
protocol v1 CBOR frames, and offloads any running or paused session to bytes
for persistence and reload.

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

## Offload a running session to disk and reload it

Any non-trapped session (between calls, yielded mid-loop, parked on a host
request, or waiting on async replies) can be offloaded to bytes, closed, and
reloaded into the exact state it stopped in:

```js
const offloaded = session.offload();
await writeFile('session.bin', offloaded);
session.close();
const restored = engine.reload(program, await readFile('session.bin'));
```

Pass a 32-byte `scopeKey` to authenticate offloads with HMAC-SHA-256:

```js
const bytes = session.offload({ scopeKey });
// Reloading with another program, build, or scopeKey throws TinyscriptError (kind === 'stale').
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

## Runtime-only module (precompiled `.tsb` images)

When you compile `.tsb` images ahead of time, load the smaller runtime-only
WebAssembly binary (`./tinyscript-runtime.wasm`), which omits the compiler and
parsers:

```js
import { loadRuntime } from '@tinyactors/tinyscript';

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
