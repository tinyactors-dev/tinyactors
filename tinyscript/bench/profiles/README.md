# Execution profiles

The workloads in `bench/*.js` time one warm call of `main()`. A host runs code in other
shapes too, so `mise run bench:report` also runs one program, [orders.js](orders.js), in
three profiles on every engine. The program keeps an order book: it parses each event from
JSON text, builds and deletes records, maps, sorts and joins arrays, and settles each
payment with `Promise.race` between the provider's answer and a timeout.

| Profile | What one run does |
| --- | --- |
| `once` | Load and execute: compile and prepare the program, open a session, call `main(1)`, run its promise jobs, then `summary()` |
| `repeated` | Load the program once, then call `main(seed)` and `summary()` for seeds 1 to 50 |
| `sessions` | Load the program once, open 100 sessions, deliver 10,000 events to them in a random order with `deliver(text)`, each followed by its promise jobs, then call `summary()` in every session |

Every run includes the program's load. The report holds the median of five runs. The
result is the sum of the summaries, and every engine that runs a profile must return it.

`events.mjs` writes the sessions profile's events: the 100 events `orders.js` makes for
each session's seed (1 to 100), shuffled with a seeded generator, one a line as the
session's number, a tab and the JSON text. The harnesses are `bench/profiles.c`
(Tinyscript and QuickJS-ng, natively, built with the pinned clang) and
`bench/quickjs-wasi/profiles.mjs` (quickjs-wasi in Node.js, one WebAssembly instance per
session).
