# QuickJS sessions in one context: a global object per session

*2026-12-03. A spike, not a decision. Its programs and the QuickJS patch
are in [`quickjs-session-globals/`](quickjs-session-globals/). They were
built with the pinned clang 22 against a **copy** of the vendored
QuickJS-ng v0.17.0; `tinyactors-core/third_party/` was not changed.*

## The question

A chart that declares `datamodel="ecmascript"` needs a compliant
ECMAScript implementation, which is QuickJS. Today core's QuickJS
datamodel shares one realm only when a chart's scripts declare nothing
(`REALM_AUTO`, `src/datamodel_ecmascript/datamodel_ecmascript.c:1450`).
A chart that declares anything gives each session a `JS_NewContext` of
its own (`instance_realm`, about line 1493). That is about 58 KB of
resident memory per session for a small chart. For the experiment's
`policy.js` (86,516 bytes, 168 functions) it is 264,641 B. Neither size
fits the promise of millions of actors in a process. The spike asks what
a session costs when every session lives in one context.

## What QuickJS-ng does with globals

- A context holds two objects: `global_obj`, for `var` and function
  declarations, and `global_var_obj`, for top-level `let`, `const` and
  `class` (`quickjs.c:599-600`).
- Every global name resolves at run time through those two fields
  (`JS_GetGlobalVar`, `quickjs.c:11794`). There is no inline cache.
- A function runs in its realm (`b->realm`), so a function made once
  reads whichever global object the context holds when it is called.
- The public API has `JS_GetGlobalObject` (`quickjs.h:1049`) and no
  call that sets the global object.

## The patch (about 30 lines; now [`tinyactors-core/third_party/quickjs.patch`](../../tinyactors-core/third_party/quickjs.patch), which the vendoring task applies)

1. **`JS_SwapGlobals(ctx, &global, &global_var)`** exchanges the two
   fields. A session's global is an ordinary object whose prototype is
   the context's global, so it inherits the builtins.
   `JS_NewGlobalVarRecord` makes a session's `let`/`const` record (one
   slot, not 16).
2. **Helpers once per chart.** `JS_DefineGlobalFunction` skips a hoisted
   function declaration when the global's prototype already holds a
   function made from the same bytecode. The chart's script runs once on
   a chart object (prototype: the builtins). Every session's global has
   the chart object as its prototype and runs the whole script as SCXML
   requires, but it inherits the chart's functions instead of making 168
   of its own. Nothing analyses the source: the engine decides what is a
   declaration.

## Results (x86_64 Linux, 4 CPUs; `JS_ComputeMemoryUsage`, malloc bytes per session)

`policy.js`, with three `<data>`-like vars per session ([`policy.c`](quickjs-session-globals/policy.c)):

| Sessions as | Bytes per session | Start of a session |
|---|---|---|
| a `JS_NewContext` each (today) | 264,641 | 3,447 µs |
| one context, a global each, the whole script run per session | 26,416 | 65 µs |
| one context, a global each, helpers once per chart | **240** | 24 µs (100,000 sessions: 27 µs) |

A swap in and out costs 7 to 9 ns.

The parts of a session, for a small chart ([`parts.c`](quickjs-session-globals/parts.c)):

| Part | Bytes |
|---|---|
| the session's global object | 120 |
| its `let`/`const` record (1 slot; 16 slots: 624) | 216; one shared record when the chart declares no lexicals |
| `var count = 0; var items = [1, 2, 3]` | 160 |
| each function declaration made per session | about 160 |
| each function declaration made once per chart | 0 |

## Meaning ([`sem.c`](quickjs-session-globals/sem.c))

These behave as with a context per session:

- each session's `var`s, `let`s and undeclared assignments;
- a helper reading and writing the calling session's variables;
- `this` in a sloppy helper is the session's global;
- the builtins;
- a session that replaces a helper (`bump = function () {...}`) changes
  only its own.

Three things differ from a context per session:

1. A property set on a helper (`self.calls = 1`) is seen by every
   session of the chart: they share the function object.
2. `hasOwnProperty(globalThis, 'helper')` is `false`: the helper is
   inherited.
3. A change to a builtin (`Array.prototype.x = 1`) is seen by every
   session of the context. Today's shared realm (`REALM_AUTO`) already
   behaves this way.

`globalThis` must be the session's global. The spike defines it as an
own property of each session global, which costs one more property. A
getter on the shared global that returns the current global would cost
nothing per session. Unverified: the W3C suite, hibernation (serializing
a session global's own properties and its record) and snapshots on the
patched copy.

## What it would take

The vendored QuickJS-ng must not be edited. So this needs either an
upstream QuickJS-ng API (a global object per evaluation, and sharing
function declarations from a prototype) or a change to the vendoring
policy. Both are the maintainer's decision.
