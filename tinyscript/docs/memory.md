# Bytes per session: Tinyscript's SCXML adapter beside QuickJS

*2026-12-04, packet p0-memory. Program: `bench/memory/` (`run.sh`,
`sessions.c`, `probe.c`, `count.c`), run as `bench/memory/run.sh 10000
100000` from `tinyscript/`.*

## The answer

At 100,000 sessions, a Tinyscript session in the SCXML adapter holds
**43.6 to 64.0 KB resident** and reserves **1.03 MB** of malloc, where the
same chart's session in tinyactors-core's QuickJS datamodel holds **0.66 to
2.45 KB resident**: 26 to 43 times more resident memory, about 400 to 1600
times more reserved. The 10,000 and 100,000 sessions give the same bytes
per session to within 0.1 %. g-memory ("at most QuickJS's") does not hold
today, as p1-sessions expects.

The gap is not the values. A Tinyscript `_event` (328 B) and the policy
chart's `<data>` values (272 B) cost about what QuickJS's do (365 B,
362 B). The gap is what every session repeats: the realm's
interpreter stacks, the built-ins each realm builds, one closure per
expression of the chart, and the adapter's own per-session buffers.

## Method

Each run is one process: one engine, one chart, one population N. The
harness (`sessions.c`) includes the adapter's source, `tests/scxml.c`,
whole, so the Tinyscript datamodel measured is the adapter as it is; the
QuickJS side is `ta_datamodel_ecmascript` with its default config (no
memory limit). Both run in one `ta_system` of core, sized up front for
N + 1 sessions, 4 events and 2 timers per session, tracing off, with no
clock advanced.

1. A warm-up session is spawned and sent the event, so the fixed costs
   (the chart's compiled code, QuickJS's shared realm, the adapter's
   per-chart buffers) are paid before the baseline.
2. Baseline. Then N sessions are spawned in batches of 4096 and run until
   idle: **idle**. Each is sent one event and run until idle again:
   **after one event**. Every session is checked to still exist, with no
   `error.execution`, adapter error or guest exception.
3. Every number is (sample − baseline) / N.

What is counted, alike on both engines:

| Column | How |
|---|---|
| resident | `RssAnon` of `/proc/self/status`: the process's anonymous pages, touched memory only |
| malloc | every `malloc`/`calloc`/`realloc`/`free` of the program and its static libraries, through `-Wl,--wrap` (`count.c`): each chunk as glibc holds it, usable size plus its 8 B header |
| core region | `ta_system_layout` at N + 1 sessions less at 1, divided by N: what core reserves; the same for both engines (it depends on the harness's pool sizes, not on the engine) |
| engine heap | QuickJS: its counting allocator (`ta_datamodel_ecmascript_heap_bytes` and 16 B per block). Tinyscript: each realm's workspace in use, read from the runtime's private state (`probe.c`): the invocation header with slots and globals, the managed arena's bump pointer, the handle table |
| by vtable entry | a measuring datamodel vtable wraps the engine's: what `create` (scope or realm, system variables), `init_data` (`<data>` values), `bind_event` (`_event`) and the evaluations add to the engine heap and to malloc |
| by adapter call | Tinyscript's `create` split by the adapter's calls into the realm (`--wrap` of `ta_tinyscript_call`, `_run`, `_bind_global`, `_write_slot`, `_write_cbor_slot`) |
| after collection | QuickJS: `JS_RunGC`. Tinyscript: `ta_tinyscript_collect` on every realm with the adapter's own scratch |

`_event` and the system variables live in the engine heap on both sides,
the datamodel's rows in malloc beside it, core's region apart: nothing is
left out of either total. The QuickJS figure of about 240 B of
`../docs/research/quickjs-session-globals.md` is a patched QuickJS with a
global object per session and counts neither `_event`, the system
variables, the rows nor the region; it is not this datamodel.

### The charts

| Chart | Source | Expressions | `<data>` | Event sent |
|---|---|---|---|---|
| counter | the bindings' memory example (`tinyactors-napi/examples/memory/main.mjs`) | 4 | 1 | `message` |
| policy | `bench/policy.js` as a chart: a session object whose prototype is the defaults, a tick adding its delay | 9 | 3 | `tick` with `{tick: 1}` |
| user | `tinyactors-napi/examples/chat-tutorial/2-presence/charts/user.scxml` (a send to `chat:client` at start, a 300 s timer once connected) | 9 | 1 | `connect` |
| job | `tinyactors-napi/examples/job-scheduler/charts/job.scxml` | 143 | 25 | `result` |

The two real charts are copied unchanged into `bench/memory/charts/`. No
W3C chart is among them: a W3C test runs to its pass or fail state and
ends, so it leaves no session to measure. None of the four has a
`<script>`, so QuickJS runs each in its shared realm (`REALM_AUTO`); a
chart whose scripts declare top-level names gets a context per session
there (about 58 KB resident for a small chart, by that research note; not measured here). The job's `due` timer of 0 ms
fires while it is spawned, so its idle sessions already hold an `_event`
and its event replaces it.

### The machine

Intel Xeon Processor @ 2.30GHz (family 6, model 173), 4 CPUs, 16,087 MiB,
no swap, KVM; Linux 6.18.44 x86_64; glibc 2.39 (Ubuntu); clang 22.1.8
(the pinned one), `-O2 -g`; QuickJS-ng 0.17.0 as vendored in
tinyactors-core; tinyscript, tinyparse and tinyactors-core at commit
2d2178ae, built from a clean export of it (core's release layers with its
own `mise run build --release`, Tinyscript with `make
BUILD=build/memory`). The runs took 48 s, one after another. Beside them
ran one, then two `sxml xquery` processes of other agents (about one CPU
each, 20 to 26 MB resident); no build. The counts do not depend on load;
the resident column could only through memory pressure, and 12 GB was
free.

## Results

Bytes per session. Region is core's, reserved, and the same for both
engines; malloc is beside it. Resident counts the touched pages of both.

### 10,000 sessions

| Chart | Engine | Resident idle | Resident after one event | Malloc idle | Malloc after | Engine heap idle | Engine heap after | Region |
|---|---|---|---|---|---|---|---|---|
| counter | QuickJS | 648 | 1,015 | 654 | 1,020 | 527 | 892 | 517 |
| counter | Tinyscript | 43,553 | 43,937 | 1,052,816 | 1,052,816 | 187,480 | 187,864 | 517 |
| policy | QuickJS | 1,048 | 1,590 | 1,055 | 1,606 | 927 | 1,437 | 517 |
| policy | Tinyscript | 46,802 | 47,507 | 1,052,816 | 1,052,864 | 188,640 | 189,214 | 517 |
| user | QuickJS | 835 | 1,202 | 841 | 1,207 | 714 | 1,079 | 517 |
| user | Tinyscript | 45,166 | 46,417 | 1,052,816 | 1,052,816 | 188,876 | 190,132 | 517 |
| job | QuickJS | 2,468 | 2,468 | 2,440 | 2,440 | 2,270 | 2,269 | 517 |
| job | Tinyscript | 63,732 | 64,004 | 1,052,816 | 1,052,816 | 205,288 | 205,616 | 517 |

### 100,000 sessions

| Chart | Engine | Resident idle | Resident after one event | Malloc idle | Malloc after | Engine heap idle | Engine heap after | Region |
|---|---|---|---|---|---|---|---|---|
| counter | QuickJS | 660 | 1,027 | 651 | 1,017 | 527 | 892 | 513 |
| counter | Tinyscript | 43,579 | 43,962 | 1,052,816 | 1,052,816 | 187,494 | 187,878 | 513 |
| policy | QuickJS | 1,056 | 1,593 | 1,046 | 1,590 | 921 | 1,432 | 513 |
| policy | Tinyscript | 46,826 | 47,530 | 1,052,816 | 1,052,864 | 188,654 | 189,228 | 513 |
| user | QuickJS | 848 | 1,214 | 838 | 1,204 | 714 | 1,079 | 513 |
| user | Tinyscript | 45,194 | 46,442 | 1,052,816 | 1,052,816 | 188,890 | 190,146 | 513 |
| job | QuickJS | 2,451 | 2,451 | 2,438 | 2,437 | 2,270 | 2,269 | 513 |
| job | Tinyscript | 63,754 | 64,040 | 1,052,816 | 1,052,816 | 205,310 | 205,638 | 513 |

After collection, at 100,000: QuickJS's heap does not change (892, 1,432,
1,079 and 2,269 B: reference counting freed everything already).
Tinyscript's live heap and handles are 11,446, 12,732, 13,282 and
24,390 B, from 17,686, 19,036, 19,954 and 35,446 B before; its resident
grows to 46,043, 50,074, 49,098 and 73,144 B, because the collection
touches each realm's scratch.

## Tinyscript's bytes, part by part

At 100,000 sessions, after one event, per session:

| Part | counter | policy | user | job | QuickJS's counterpart (counter / job) |
|---|---|---|---|---|---|
| workspace and scratch, reserved (2 × 512 KiB) | 1,048,608 | 1,048,608 | 1,048,608 | 1,048,608 | none |
| adapter row (`chart_instance`, its 4 KiB log buffer; membership) | 4,208 | 4,208 | 4,208 | 4,208 | about 124 (instance, slot) |
| invocation header (128 frames, a 4,096-value stack, caches), slots | 170,192 | 170,192 | 170,192 | 170,192 | none (one C stack) |
| built-ins forced by the glue: `bind_global` of the system variables (the global object and its table) | 10,836 | 10,836 | 10,836 | 10,836 | 0 (shared realm) |
| built-ins forced by `dictionary` (`Object.create`: Object's statics and prototypes) | 5,002 | 5,004 | 5,000 | 5,002 | 0 |
| system variables' own objects (`addProcessor`, `membership`, the text written to slots) | 948 | 946 | 1,702 | 2,276 | in create: 527 / 1,517 with the scope |
| `<data>` declared as global properties (`$tsData`) | 140 | 620 | 140 | 3,500 | in create |
| one closure per expression (`create`) | 376 | 784 | 704 | 10,864 | 0 (compiled once per chart) |
| `<data>` values (`init_data`) and what evaluations leave in the heap | 56 | 334 | 0 | 1,058 | 0 / 0 |
| `_event` (`bind_event`; the job's first at spawn, 603, then 328) | 328 | 512 | 332 | 931 | 365 / 682 |
| sends' data captured (`capture`; garbage until collected) | 0 | 0 | 1,240 | 978 | 0 / 0 (freed at release) |
| core region, reserved | 513 | 513 | 513 | 513 | 513 |
| **resident** | **43,962** | **47,530** | **46,442** | **64,040** | **1,027 / 2,451** |

Resident is what the pages touched add up to: about 18 to 35 KB of the
realm's heap and handles, the 4.2 KB adapter row, and about 21 KB of the
invocation header (the pages of its first fields, the first frame, the
bottom of the value stack and the caches past it); the rest of the
reservation is never touched.

What dominates, in order:

1. **The interpreter's stacks in every realm.** 169,496 B reserved per
   session, about 21 KB of it resident. QuickJS has none per session.
2. **Built-ins made per realm**, about 15.8 KB before collection and 9 KB
   after, forced by the adapter's glue: binding `_sessionid`, `_name`,
   `_ioprocessors`, `In` and `_event` as globals creates the global object
   (10,836 B), and the prelude's `Object.create` and `Object.hasOwn` make
   Object's statics and prototypes (5,002 B).
3. **One closure per expression, per session**: 76 B for each of the
   job's 143 expressions, 10,864 B, more than the whole QuickJS session
   (2,269 B of heap). QuickJS compiles each expression once per chart and
   calls it with the session's scope.
4. **`<data>` as properties of the global object**: 140 B a variable
   (3,500 B for the job's 25), where QuickJS's scope holds them in its
   own shape.
5. **The adapter's buffers**: a 512 KiB CBOR scratch per session
   (untouched until a payload or a collection: 2.5 to 9 KB resident after
   one collection) and a 4 KiB log buffer in each row.

What does not: `_event` (328 to 931 B against QuickJS's 365 to 682 B) and
the values themselves (policy's `<data>`: 272 B against 362 B).

## Against d-session-shape's predictions

- **Stacks in an executor, per host thread:** the measurement agrees.
  They are the largest reservation (169,496 B) and about half of the
  resident bytes of a small session.
- **Intrinsics once per image, read-only, copy on write:** agrees. The
  built-ins are the largest part of the live heap (about 9 KB of the
  11.4 KB a counter session keeps after collection, as the design's
  section "Sessions: what a realm holds" measured for a W3C session).
- **Data and system variables in 8 B session slots:** agrees for data:
  140 B a variable today, so 25 variables cost 3.5 KB.
- **A session heap sized at its live size, grown by doubling:** agrees:
  a realm's live heap is 11 to 24 KB after collection in a 512 KiB
  workspace; and the per-realm scratch is a second 512 KiB the executor
  should own.
- **Not in the prediction: the expressions.** "A session costs a few
  hundred bytes plus its own values" does not follow from the four work
  items: the adapter's `create()` makes one closure per expression in
  every session (76 B each; 10.9 KB for the job chart), and none of the
  work items moves them out. Meeting g-memory on the job chart needs the
  expression functions made once per chart (in the image, taking the
  session as an argument, as QuickJS's datamodel does), and the
  adapter's per-session dictionaries (`_ioprocessors`, the active-state
  table behind `In`) shared or made lazily. Unverified: what a session
  costs once all of it is done; the target is QuickJS's 0.9 to 2.3 KB of
  heap after one event, not 240 B.

## 2026-12-04: the executor shared by sessions

Commit 08601e78 moves the value stack, the frames and the run loop's
caches out of every realm into one executor per host thread
(d-executor-api); a realm keeps only its session record (872 B: the hot
fields, the module, the heap's bounds, the realm's tables), and the
adapter keeps one collection scratch per thread instead of one per
realm. Same machine and method as above; 10,000 sessions, a clean
export of 08601e78, run while two other agents built (load about 4).

| Chart | Engine | Resident idle | Resident after one event | Malloc idle | Engine heap idle | Engine heap after | Live heap after collection |
|---|---|---|---|---|---|---|---|
| counter | QuickJS | 648 | 1,015 | 654 | 527 | 892 | 892 |
| counter | Tinyscript | 27,157 | 27,540 | 528,496 | 18,856 | 19,240 | 11,432 |
| policy | QuickJS | 1,048 | 1,590 | 1,055 | 927 | 1,437 | 1,437 |
| policy | Tinyscript | 28,307 | 28,929 | 528,496 | 20,016 | 20,590 | 12,718 |
| user | QuickJS | 835 | 1,202 | 841 | 714 | 1,079 | 1,079 |
| user | Tinyscript | 28,558 | 29,809 | 528,496 | 20,252 | 21,508 | 13,268 |
| job | QuickJS | 2,468 | 2,468 | 2,440 | 2,270 | 2,269 | 2,269 |
| job | Tinyscript | 44,963 | 45,235 | 528,496 | 36,664 | 36,992 | 24,376 |

Resident fell by 16.4 to 18.8 KB a session (43,571 to 27,157 B for the
counter), and the engine heap, which counted the 169 KB invocation, is
now the record and the heap: 18.9 to 36.7 KB. A collection no longer
grows resident: the scratch it touches is the thread's. What is left, in
the order of the steps that take it: the 512 KiB workspace, mostly
untouched but reserved and paged in where the heap reaches (step 2); the
built-ins, about 9 KB of each live heap (step 3); the closures and
dictionaries `create()` makes per session (`bind_global` 10.8 KB,
`dictionary` 5.0 KB for the counter; steps 4 and 5).

## 2026-12-04: heaps from the allocator, grown at safe points

Step 2 of p1-sessions opens a session's heap in blocks from the
executor's allocator (d-session-allocator, d-heap-moves): a record block
for the session record, slots and globals, which never moves, and a main
block that opens at 16 KiB. An allocation that does not fit takes an
overflow block, and handles that outgrow the main block move to a new
one; the next safe point compacts everything into one main block sized
so that its free gap is at least the larger of its live bytes and 16
KiB. The adapter (tests/scxml.c) now opens every realm this way, with
core's allocator, instead of a 512 KiB workspace from malloc. Same
machine and method as above; 10,000 sessions, load under 1.

| Chart | Engine | Resident idle | Resident after one event | Malloc idle | Engine heap idle | Engine heap after | Live heap after collection | Blocks reserved |
|---|---|---|---|---|---|---|---|---|
| counter | QuickJS | 648 | 1,015 | 654 | 527 | 892 | 892 | |
| counter | Tinyscript | 21,300 | 21,685 | 38,688 | 12,768 | 13,152 | 11,432 | 34,488 |
| policy | QuickJS | 1,048 | 1,590 | 1,055 | 927 | 1,437 | 1,437 | |
| policy | Tinyscript | 22,458 | 23,037 | 38,688 | 13,928 | 14,502 | 12,718 | 34,488 |
| user | QuickJS | 835 | 1,202 | 841 | 714 | 1,079 | 1,079 | |
| user | Tinyscript | 22,712 | 23,960 | 38,688 | 14,164 | 15,420 | 13,268 | 34,488 |
| job | QuickJS | 2,468 | 2,468 | 2,440 | 2,270 | 2,269 | 2,269 | |
| job | Tinyscript | 35,553 | 35,824 | 71,457 | 27,152 | 27,480 | 24,376 | 67,256 |

Malloc per session fell from 528,496 B to 38,688 (71,457 for the job
chart), and resident by 5.9 to 9.4 KB (27,157 to 21,300 B for the
counter). The engine heap is now the record block (1,720 B: the record
is 1,016 B, its heap bounds and overflow list included) and the main
block's used bytes and handles. Every chart's heap doubled once while
`create()` ran: 11 to 13 KB live plus the 16 KiB free gap the growth rule
keeps is more than 16 KiB, so the counter holds 32 KiB and the job chart
64 KiB, about two thirds of it untouched. What is left: the built-ins in
every heap (step 3), the closures and dictionaries `create()` makes per
session (steps 4 and 5), and the free gap itself, which at these live
sizes costs more than the live bytes; a gap proportional to the live
bytes alone, or a shrink when a session goes idle, would take it.

## 2026-12-04: the gap proportional to live bytes

d-heap-sizing replaces the 16 KiB minimum gap: a heap opens at 4 KiB,
overflow blocks take what `create()` needs beyond it, and a collection
sizes the main block to its live bytes plus half of them (at least 1
KiB, rounded up to 1 KiB), leaving it alone while its gap lies between a
quarter of the live bytes and the live bytes. Same machine and method;
10,000 sessions, load under 2.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Blocks reserved | QuickJS resident idle |
|---|---|---|---|---|---|
| counter | 21,826 | 22,210 | 22,303 | 18,103 | 648 |
| policy | 23,009 | 23,073 | 22,303 | 18,106 | 1,048 |
| user | 23,230 | 24,096 | 23,328 | 19,128 | 835 |
| job | 35,694 | 35,969 | 38,688 | 34,488 | 2,468 |

Malloc per session fell from 38,688 B to 22,303 for the counter; resident
did not move (21.3 to 21.8 KB), since the pages of the old 32 KiB block
that the session never touched were not resident either. Resident now
follows the live bytes, so the steps that take live bytes (the
built-ins, 9 KB of the counter's 11.4 KB, and `create()`'s closures and
dictionaries) take resident with them.

## 2026-12-04: intrinsics in a read-only image heap

Step 3 of p1-sessions builds the built-ins once per module, at
`ta_tinyscript_prepare`, into an image heap in the module's workspace
(d-image-heap): 59 objects, about 37 KB after the collector packs them,
and about 80 KB of workspace while they are built. Their handles count
from 2^30; a session reads them in place and copies one into its own
heap the first time it changes it, through a sparse table of overrides
(image handle to session handle). The global object is the image's,
copied on write like the rest (d-global-copy): reads never copy, and the
first write copies its table, 2,404 B and two handles. The adapter's
`bind_global` writes it, so every SCXML session still pays that copy
until step 4 moves the adapter to a slot map. Same machine and method;
10,000 sessions, load about 2.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Engine heap idle | Blocks reserved | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|
| counter | 16,450 (21,826) | 16,450 (22,210) | 15,152 (22,303) | 8,008 | 10,951 (18,103) | 648 | 1,015 |
| policy | 16,481 (23,009) | 28,517 (23,073) | 15,154 (22,303) | 9,168 | 10,954 (18,106) | 1,048 | 1,590 |
| user | 16,888 (23,230) | 29,587 (24,096) | 16,176 (23,328) | 9,404 | 11,976 (19,128) | 835 | 1,202 |
| job | 39,325 (35,694) | 39,614 (35,969) | 35,633 (38,688) | 22,264 | 25,288 (34,488) | 2,468 | 2,468 |

The numbers in parentheses are the previous section's. Idle, the three
small charts fell by 5.4 to 6.5 KB resident and 7 KB malloc, and every
chart's engine heap by 4.4 to 4.9 KB: the built-ins are no longer in it.
Two results went the other way, and neither is the image heap's bytes:

- policy and user grow by 12 KB resident at their first event. The
  event's capture no longer fits the gap of a heap that is 5 KB smaller,
  so the heap moves to a larger block; malloc grows by 3 KB, and the
  freed smaller blocks, each too small for the next session's larger
  one, stay resident in the C library's free lists.
- the job chart's resident rose by 3.6 KB while its malloc fell by 3 KB,
  for the same reason during `create()` (an overflow block at its first
  evaluation, 6 KB malloc).

Both come from the growth rule (d-heap-sizing) meeting smaller live
heaps, not from the image heap; steps 4 and 5 take more live bytes out of
`create()` and change where the heap grows, so the rule is measured again
after them. Callgrind, Tinyscript's instructions against the same tree
without this step: -0.4 % to +4.2 % (scalar +1.2 %, backlog +4.2 %,
requests +3.9 %, callbacks +3.8 %, checksum +3.5 %, reduction -0.4 %),
recorded under
d-executor-cost: `ta_object_at` now calls out for an id past the
session's handles instead of returning NULL, which costs registers in the
run loop's inlined paths, and a read of an image object goes through that
call.

## 2026-12-04: expressions made once per chart

Step 5 of p1-sessions, its first half: the adapter compiles each of a
chart's expressions into a function of the chart's module, `$tsE<id>`,
and `read(id)` and `write(id, value)` dispatch to them through two
switches (chunks of 64 ids, each a branch table). A session no longer
runs `create()`, which made one closure per expression and kept the array
of them in a slot. Same machine and method; 10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|
| counter | 16,450 (16,450) | 16,450 (16,450) | 15,152 (15,152) | 7,624 (8,008) | 8,008 | 648 | 1,015 |
| policy | 16,448 (16,481) | 16,457 (28,517) | 15,152 (15,154) | 8,376 (9,168) | 8,950 | 1,048 | 1,590 |
| user | 16,887 (16,888) | 16,887 (29,587) | 16,176 (16,176) | 8,692 (9,404) | 9,948 | 835 | 1,202 |
| job | 21,789 (39,325) | 21,789 (39,614) | 20,272 (35,633) | 13,504 (22,264) | 12,897 | 2,468 | 2,468 |

In parentheses, the previous section's. The job chart's 143 closures
were 10.9 KB of its heap, and without them its heap fits the block it
is first given: 17.5 KB less resident. policy and user no longer move
to a larger block at their first event, so the 12 KB regression of the
previous step is gone. The three small charts keep their idle resident
size: their heaps are still one 15 KB block, which `bind_global` and the
`<data>` declared as globals fill (the global copy, 2,404 B, and 140 B a
variable); step 4 (d-session-variables) takes those out. The
interpreter is unchanged, so Callgrind's workloads are too.

## 2026-12-04: a chart's variables in session slots

Step 4 of p1-sessions (d-session-variables): the compile request names a
chart's variables, each with a realm slot and a read-only flag, and the
compiler resolves a free identifier of that name, in every source of the
module, to its slot through the intrinsics `session_read` and
`session_write`, before the global environment. The adapter names the
`<data>` ids, the `<foreach>` items and indices, and the system
variables (`_sessionid`, `_name`, `_ioprocessors`, `In`, `_event`, read
only) and writes them into slots. A session no longer runs `bind_global`,
so it has no global copy and declares no global per variable. Same
machine and method; 10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|
| counter | 10,050 (16,450) | 10,050 (16,450) | 10,048 (15,152) | 2,620 (7,624) | 3,008 (8,008) | 648 | 1,015 |
| policy | 10,066 (16,448) | 10,114 (16,457) | 10,064 (15,152) | 2,912 (8,376) | 3,486 (8,950) | 1,048 | 1,590 |
| user | 10,047 (16,887) | 10,047 (16,887) | 10,048 (16,176) | 3,692 (8,692) | 4,676 (9,948) | 835 | 1,202 |
| job | 13,633 (21,789) | 13,633 (21,789) | 12,290 (20,272) | 6,648 (13,504) | 6,976 (12,897) | 2,468 | 2,468 |

In parentheses, the previous section's. The engine heap of the three
small charts falls by about 5 KB a session, the global copy and the
globals the variables were, and the session's first heap block shrinks
with it. What remains of the counter's 10 KB malloc is the realm's
workspace (5,840 B reserved: a 1,744 B header and 4,816 B of blocks) and
the adapter's 4 KiB log buffer per session, which one buffer per thread
could replace (a datamodel's output lives until its next call).

Callgrind, with the pinned clang: every workload is unchanged but
collector, 11,052,426 to 11,092,430 instructions (+0.36 %, 4 a call, in
`ta_step`'s code layout). The new intrinsic is tested last in the chain
of intrinsics the interpreter runs inline; tested before
`script_environment`, it cost up to 2.2 % on six workloads.

## 2026-12-04: the function table sized from the image

d-runtime-function-limit: a prepared module's function table (its
imports, then its defined functions) was a fixed array of 523 entries in
the module, sized for 256 defined functions and every intrinsic and
literal field; the type table was bounded the same way. Prepare now
allocates both from the image's own counts in the module's workspace, so
an image of more than 256 functions loads, and a module pays 232 B per
function instead of 121,336 B for the array: collector's module has 5
entries (1,160 B), requests' 49 (11,368 B). Sessions share their module,
so bytes per session do not change:

| Chart | Tinyscript resident idle | After one event | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|
| counter | 10,082 | 10,082 | 2,652 | 3,040 | 648 | 1,015 |
| policy | 10,098 | 10,146 | 2,944 | 3,518 | 1,048 | 1,590 |
| user | 10,079 | 10,079 | 3,724 | 4,708 | 835 | 1,202 |
| job | 13,650 | 13,650 | 6,680 | 7,008 | 2,468 | 2,468 |

The same run without the change gives the same numbers; the 32 B more
than the previous section's came with the commits in between.

Callgrind: every workload unchanged but dispatch, +100,000 instructions
(+0.29 %, one load per return-table lookup, which now reaches the
function through the module's pointer to its table).

## 2026-12-04: one log buffer per thread

The SCXML adapter kept a 4 KiB buffer in every session for the text of
a `<log>`. A datamodel's output lives only until its next call, so one
buffer per thread serves every session. Same machine and method; 10,000
sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|
| counter | 5,986 (10,082) | 5,986 (10,082) | 5,984 (10,080) | 2,652 | 3,040 | 648 | 1,015 |
| policy | 6,002 (10,098) | 6,050 (10,146) | 6,000 (10,096) | 2,944 | 3,518 | 1,048 | 1,590 |
| user | 5,983 (10,079) | 5,983 (10,079) | 5,984 (10,080) | 3,724 | 4,708 | 835 | 1,202 |
| job | 9,540 (13,650) | 9,540 (13,650) | 8,227 (12,322) | 6,680 | 7,008 | 2,468 | 2,468 |

In parentheses, the previous section's. What remains of the counter's
6 KB is the realm's workspace (5,872 B reserved: the session record and
its header, 1,776 B, and 4,096 B of heap blocks). The engine and the
interpreter are unchanged, so Callgrind's workloads are too.

## 2026-12-04: native functions' extensibility in a set of the session's

d-native-flags-sessions: every session record held a byte per native id
for [[Extensible]] (238 B with 237 ids, and a byte more with each new
native). A session now holds the handle of a set of the native ids it
made non-extensible, made in its heap at the first
`Object.preventExtensions` of a native function: 4 B for a session that
never does. The session record falls from 1,064 to 832 B. Same machine
and method; 10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|
| counter | 5,746 (5,986) | 5,746 (5,986) | 5,744 (5,984) | 2,420 (2,652) | 2,808 (3,040) | 648 | 1,015 |
| policy | 5,762 (6,002) | 5,810 (6,050) | 5,760 (6,000) | 2,712 (2,944) | 3,286 (3,518) | 1,048 | 1,590 |
| user | 5,743 (5,983) | 5,743 (5,983) | 5,744 (5,984) | 3,492 (3,724) | 4,476 (4,708) | 835 | 1,202 |
| job | 9,394 (9,540) | 9,394 (9,540) | 7,985 (8,227) | 6,448 (6,680) | 6,776 (7,008) | 2,468 | 2,468 |

In parentheses, the previous section's. Callgrind: 39 instructions fewer
on every workload (a smaller record to zero at a realm's start), and at
most 0.012 % more on backlog, reduction and requests.

## 2026-12-04: _ioprocessors and In only for the charts that name them

Step 5 of p1-sessions, its second half: the adapter makes `_ioprocessors`
(a dictionary and an entry per I/O processor) and `In` (a dictionary of
the active states, the closure over it, and an array of the states'
membership the adapter keeps in step at every event) only for a chart
whose expressions or scripts name them, found by a scan for the
identifier when the chart is attached. In any other chart nothing can
read the slots, which stay undefined. Same machine and method; 10,000
sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|
| counter | 5,714 (5,746) | 5,714 (5,746) | 5,712 (5,744) | 1,662 (2,420) | 1,992 (2,808) | 648 | 1,015 |
| policy | 5,730 (5,762) | 5,778 (5,810) | 5,728 (5,760) | 1,952 (2,712) | 2,464 (3,286) | 1,048 | 1,590 |
| user | 5,711 (5,743) | 5,711 (5,743) | 5,712 (5,744) | 1,908 (3,492) | 2,492 (4,476) | 835 | 1,202 |
| job | 5,906 (9,394) | 5,906 (9,394) | 5,904 (7,985) | 3,672 (6,448) | 4,000 (6,776) | 2,468 | 2,468 |

In parentheses, the previous section's. The engine heap falls by 0.8 to
2.8 KB a session, but the small charts' resident size hardly moves: a
session's heap opens as one 4 KiB block (TA_HEAP_INITIAL) and keeps it
while it is idle, and what they need now fits well inside it. The job
chart's heap no longer outgrows that block. The engine is unchanged, so
Callgrind's workloads are too.

## 2026-12-04: a session's heap opens at 1 KiB

The first heap block of p1-sessions (an amendment to d-heap-sizing). A
session's heap opens as one block of 1 KiB, not 4 KiB. A collection sizes
the main block to live + max(live / 2, 512), not 1 KiB, rounded up to
256 bytes, not 1 KiB. The main block stays while its gap is at least
max(live / 4, 512) and at most max(live / 2, 512) plus 256. A larger gap
shrinks it only at the second collection in a row that finds it
oversized. Before, the main block stayed until its gap exceeded the live
bytes.

Without that wait, a session whose live size alternates between two sizes
moved its main block at every collection. A test in `tests/embedding/heap.c`
(`alternating_heap`) checks this with strings of 100 and 300, 400 and 900,
and 1,000 and 2,000 units. It counts block moves over 20 collections:

| Rule | 100/300 | 400/900 | 1,000/2,000 |
|---|---|---|---|
| before (4 KiB, gap up to live) | 0 | 20 | 20 |
| 1 KiB, shrink above max(live/2, 512) + 256 | 20 | 20 | 20 |
| the same, after two oversized collections | 0 | 0 | 0 |

A heap that went idle from a large size now shrinks at its second
collection, not its first. The prepared module cannot size the first
block: a fresh session holds almost nothing live when it opens. Its 450 to
2,200 bytes come from the adapter's create calls.

Same machine and method; 10,000 sessions; bytes per session.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|---|
| counter | 2,641 (5,714) | 2,641 (5,714) | 2,640 | 2,640 | 1,662 | 1,992 | 648 | 1,015 |
| policy | 2,657 (5,730) | 4,229 (5,778) | 2,656 | 3,216 | 1,952 | 2,464 | 1,048 | 1,590 |
| user | 2,638 (5,711) | 3,934 (5,711) | 2,640 | 2,896 | 1,908 | 2,300 | 835 | 1,202 |
| job | 4,788 (5,906) | 4,788 (5,906) | 4,368 | 4,368 | 3,607 | 3,935 | 2,468 | 2,468 |

The previous section's figures are in parentheses. After one event,
policy's and user's resident size is about 1 KB above their malloc'd
bytes. During the event the 1 KiB block doubles to 2 KiB, and the
collection at its end moves the live bytes into a 1.25 to 1.5 KiB block.
The two blocks freed per session leave holes in the C library's heap
that the next sessions' blocks do not fill.

Callgrind counts instructions over the whole memory bench: 1,000
sessions, each attached, created and sent one event.

| Chart | Before | After | Change |
|---|---|---|---|
| counter | 200,874,492 | 199,517,448 | −0.7 % |
| policy | 229,833,748 | 243,940,525 | +6.1 % |
| user | 252,966,479 | 266,214,151 | +5.2 % |
| job | 725,820,883 | 785,596,882 | +8.2 % |

A chart whose create or event needs more than the smaller gap pays for
more collections and block moves. The 18 workloads of `mise run
callgrind` run in fixed workspaces and are unchanged (requests +44
instructions, +0.0001 %).

## 2026-12-04: a loop slot per `<foreach>`, not 64

The session record holds a realm slot of 8 bytes for each slot the
adapter asks for. The adapter used to keep 64 slots for nested
`<foreach>` copies in every session, the most nesting the compiler
allows (TA_COMPILE_MAX_CONTENT_NESTING). Each costs 8 bytes, so every
session paid 512 bytes, though the benchmark charts have no
`<foreach>`. The chart's variables now come right after the fixed
slots, and after them comes one loop slot for each `<foreach>` of the
chart: nesting cannot go deeper than that. The counter chart's session
asks for 24 slots instead of 88. Same machine and method; 10,000
sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|
| counter | 2,129 (2,641) | 2,129 (2,641) | 2,128 | 2,128 | 648 | 1,015 |
| policy | 2,145 (2,657) | 3,717 (4,229) | 2,144 | 2,704 | 1,048 | 1,590 |
| user | 2,126 (2,638) | 3,422 (3,934) | 2,128 | 2,384 | 835 | 1,202 |
| job | 4,276 (4,788) | 4,276 (4,788) | 3,856 | 3,856 | 2,468 | 2,468 |

The previous section's figures are in parentheses. The engine is
unchanged, so the counts of Callgrind's workloads are too.

## 2026-12-04: a session record keeps only its own well-known ids

The session record keeps a copy of the part of the executor that belongs
to the running session, for when another session is swapped in. That
copy held all 46 well-known ids (184 B). The image fixes all of them
except the few it leaves 0: the global object and the script
environment, which a session sets when its program names them, and the
lazily made ones. The record now keeps just those (five here, 20 B).
Swapping in copies the image's ids and lays the session's over them.
The heap's spill also stops carrying a copy of the executor's allocator
(24 B). The record falls from 832 to 644 B. Same machine and method;
10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|
| counter | 1,953 (2,129) | 1,953 (2,129) | 1,952 | 1,952 | 648 | 1,015 |
| policy | 1,969 (2,145) | 3,541 (3,717) | 1,968 | 2,528 | 1,048 | 1,590 |
| user | 1,950 (2,126) | 3,246 (3,422) | 1,952 | 2,208 | 835 | 1,202 |
| job | 4,100 (4,276) | 4,100 (4,276) | 3,680 | 3,680 | 2,468 | 2,468 |

The previous section's figures are in parentheses. Callgrind's workloads
retire 2 more instructions each, except reduction (+450, +0.012 %) and
requests (−10,207, −0.035 %). Over the whole memory bench at 1,000
sessions: counter 199.5M → 196.5M, policy 243.9M → 237.2M, user
266.2M → 259.6M, job 785.6M → 772.1M (each about 1.5 to 2.7 % fewer):
a swap copies 184 B fewer.

## 2026-12-04: the layout index is the executor's

`ta_extend_shape` dedupes the layouts a session makes, using a
32-bucket index of them (128 B). That index used to sit in every session
record. It is now the executor's and holds the running session's
layouts only. A collection rebuilds it from the live layouts, as before.
After a swap-in, the session's first new layout rebuilds it from the
session's handles. That is a scan, done only for a session that holds
layouts of its own. No session of the benchmark charts makes one. The
record falls from 644 to 516 B. A test in `tests/embedding/heap.c`
(`layouts_across_swaps`) runs two sessions in turn, each keeping a record
whose layouts it made. It checks that neither leaves new layouts live
beside its old ones. Same machine and method; 10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|
| counter | 1,825 (1,953) | 1,825 (1,953) | 1,824 | 1,824 | 648 | 1,015 |
| policy | 1,841 (1,969) | 3,413 (3,541) | 1,840 | 2,400 | 1,048 | 1,590 |
| user | 1,821 (1,950) | 3,118 (3,246) | 1,824 | 2,080 | 835 | 1,202 |
| job | 3,807 (4,100) | 3,807 (4,100) | 3,557 | 3,557 | 2,468 | 2,468 |

The previous section's figures are in parentheses. Every collection now
clears the index, also in a session without layouts, because the index
may hold another session's. requests retires 4,760 more instructions
(+0.016 %). The other 17 workloads are unchanged.

## 2026-12-04: a session at rest keeps 120 B of the executor's state

Between events, a session record used to keep the executor's whole
session part: 104 B of hot state and 268 B of the rest. That includes
fields no session at rest needs:
- its workspace bounds and handle pointer, which follow from its main
  block;
- its slot and global pointers, which follow the record;
- the host buffers, input and command-line arguments of a call;
- the overflow state of a heap between safe points.

`ta_park` now tells two cases apart.

A session at rest keeps only `ta_session_kept`, 120 B. A session is at
rest when it has no values or frames, no pending error and no overflow
blocks, its status is OK, DONE or THROWN, and nothing of a call's is
left. Swap-in rebuilds the rest: from the main block, the record and the
module, or empty.

Any other session writes the whole part, with its values and frames,
above its heap's bump pointer, or into a block of the allocator's when
the gap is too small.

The overflow state (blocks, room, floor, closed) moves from the
session's spill into the executor. Only the running session allocates.

The record's fixed part falls from 496 to 192 B: header 32, spill 40,
kept 120. The record's well-known ids and slots follow it as before. Every
session of the benchmark parks at rest.

A temporary check ran over the embedding tests, the W3C suite, the
transcripts and the memory benchmark. At every park at rest, it rebuilt
the executor's session part from what was kept and compared it, byte for
byte, with the part it had replaced.

Same machine and method; 10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|---|
| counter | 1,521 (1,825) | 1,521 (1,825) | 1,520 | 1,520 | 530 (834) | 860 | 648 | 1,015 |
| policy | 1,537 (1,841) | 3,108 (3,413) | 1,536 | 2,096 | 820 (1,124) | 1,332 | 1,048 | 1,590 |
| user | 1,518 (1,821) | 2,814 (3,118) | 1,520 | 1,776 | 776 (1,080) | 1,168 | 835 | 1,202 |
| job | 3,620 (3,807) | 3,620 (3,807) | 3,248 | 3,248 | 2,475 (2,779) | 2,803 | 2,468 | 2,468 |

Parentheses hold the figures before this change, measured at the same
commit's parent.

The 18 workloads run one session per executor and never swap.

Callgrind:
- Each workload retires 8 more instructions, at open.
- requests retires 6,254 more (+0.021 %).
- The memory benchmark at 1,000 sessions retires fewer instructions:
  - counter −0.10 %;
  - policy −0.09 %;
  - user −0.15 %;
  - job −0.25 %.

## 2026-12-04: a parked session gives its heap's gap back

A session's main block keeps the gap its last collection sized: its
live bytes and room to grow (d-heap-sizing-small). Between events no
session grows, so a population at rest keeps every session's gap. For
the counter chart that was half of the resident bytes.

`ta_park` now packs a session whose heap came from the allocator and
that has no values or frames, when one of these holds:
- its heap took overflow blocks during the run;
- its gap is above max(held / 4, 256 B), where held counts the heap's
  bytes, its handles and its linear memory.

The collection sizes the main block to the live bytes and one handle,
and leaves `collect_below` at 0. The session's next run then takes
overflow blocks for what it allocates, and a safe point does not settle
them: they wait for the next park, which packs them in the same
collection. A run whose overflow passes 16 KiB settles at its next safe
point as before, so a long run still collects. Without that wait, an
event cost two collections, one in the run and one at the park, and
the memory benchmark retired 21 to 28 % more instructions.

Two bounds were measured, with and without the wait:

| Variant | Counter | Policy | User | Job |
|---|---|---|---|---|
| max(held / 4, 256), no wait | +21.0 % | +27.6 % | +22.1 % | +18.7 % |
| always, with the wait | +15.7 % | +12.0 % | +12.1 % | +3.6 % |
| max(held / 4, 256), with the wait (this change) | +13.1 % | +12.0 % | +12.1 % | +3.6 % |

These are the memory benchmark's instructions at 1,000 sessions
against the parent commit. Without the wait, max(held / 8, 128) and
packing at every park cost about as much as max(held / 4, 256), and
max(held / 2, 512) let policy and job keep their unpacked sizes.

The alternative not built is an allocator `resize` that shrinks the main
block in place: no collection at the park, only a copy of the handles,
but a public API change, and only allocators that shrink in place (as
glibc's `realloc` does) would gain from it.

Same machine and method; 10,000 sessions.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|---|
| counter | 641 (1,521) | 1,122 (1,521) | 640 | 960 | 530 | 860 | 648 | 1,015 |
| policy | 988 (1,537) | 1,502 (3,108) | 931 | 1,496 | 820 | 1,332 | 1,048 | 1,590 |
| user | 785 (1,518) | 1,216 (2,814) | 736 | 1,088 | 633 | 985 | 835 | 1,202 |
| job | 1,816 (3,620) | 1,816 (3,620) | 1,745 | 1,504 | 1,632 | 1,404 | 2,468 | 2,468 |

Parentheses hold the figures before this change, measured at the same
commit's parent (03b741aa, which also gave back a string buffer's
unused room at collection). Every chart is now at or below QuickJS when
idle. After one event, counter and user stay above it: the event's
`_event` record and the run's overflow block are kept until the next
park.

Callgrind:
- The workloads that run several sessions park, and change a little:
  requests −0.79 %, telemetry −0.44 %, reduction +0.03 %; the others
  retire at most 408 more instructions.
- The memory benchmark at 1,000 sessions: counter 196,450,478 →
  222,126,702 (+13.1 %), policy 237,234,873 → 265,730,768 (+12.0 %),
  user 301,098,639 → 337,480,799 (+12.1 %), job 770,452,389 →
  798,523,543 (+3.6 %).

## 2026-12-04: 100,000 sessions after packing

The memory benchmark at 100,000 sessions, after the packing at park
and the log fix above (603f2ed5). Same machine and method.

| Chart | Tinyscript resident idle | After one event | Malloc idle | After one event | Engine heap idle | After one event | QuickJS resident idle | After one event |
|---|---|---|---|---|---|---|---|---|
| counter | 652 | 1,146 | 640 | 974 | 537 | 867 | 660 | 1,027 |
| policy | 949 | 1,505 | 932 | 1,493 | 827 | 1,339 | 1,056 | 1,593 |
| user | 771 | 1,197 | 754 | 1,106 | 643 | 993 | 848 | 1,214 |
| job | 1,781 | 1,781 | 1,762 | 1,522 | 1,646 | 1,411 | 2,451 | 2,451 |

Every chart is at or below QuickJS when idle. After one event, only
counter stays above it: 1,146 against 1,027 B.

## 2026-12-04: `_event`'s name and type are the module's literals

The SCXML datamodel (`tests/scxml.c`) passed `_event.name` and
`_event.type` to the realm as text, so every session's `_event` held
two strings of its own. `bind_event` now passes the type as a number
and, when the event's name is one of the image's event names (core's
`name_id` names exactly it), that id; the module's `event()` returns
string literals of the module image for both, as QuickJS shares atoms.
Any other name is passed as text. `_event` keeps its eight own
properties (c2961af6).

Resident bytes per session, idle and after one event, against QuickJS:

| Chart | 10,000 | QuickJS | 100,000 | QuickJS |
|---|---|---|---|---|
| counter | 641 / 994 | 648 / 1,015 | 652 / 1,018 | 660 / 1,027 |
| policy | 988 / 1,373 | 1,048 / 1,590 | 949 / 1,391 | 1,056 / 1,593 |
| user | 785 / 1,076 | 835 / 1,202 | 771 / 1,068 | 848 / 1,214 |
| job | 1,686 / 1,686 | 2,468 / 2,468 | 1,653 / 1,653 | 2,451 / 2,451 |

The 18 Callgrind workloads do not use the adapter and are unchanged.

## 2026-12-04: a packed heap's pinned payloads stay at its parks

A packed session's next park moved every live payload into a new exact
block and freed the old main block. glibc keeps that freed block, of a
size class nothing else uses, as a hole: counter's 152 B a session.
Now the park after a packing pins the packed payloads and moves only
the others (the young payloads) into one exact block. At rest the heap
is its main block and at most one tail beside it:

- the handles still in the pinned block: it stays the main block, and
  the young payloads go to a tail of payloads only;
- the handles moved out during the run (a relocation): the young
  payloads and the handles go to a new exact main block, and the pinned
  block is the tail.

The trace is still whole, so references between pinned and young
payloads need no barrier; only the move skips the pinned payloads
(`ta_heap_keep_pinned`; d-pinned-main). A park packs the whole heap again, as before,
once the pinned block's dead bytes (its payloads that died, and the
handles' old room once they left it) pass max(held / 8, 64). The record
keeps the tail (8 B more a session).

Resident bytes per session, idle and after one event:

| Chart | 10,000 | QuickJS | 100,000 | QuickJS |
|---|---|---|---|---|
| counter | 641 / 850 | 648 / 1,015 | 652 / 860 | 660 / 1,027 |
| policy | 988 / 1,373 | 1,048 / 1,590 | 949 / 1,391 | 1,056 / 1,593 |
| user | 785 / 1,053 | 835 / 1,202 | 771 / 1,026 | 848 / 1,214 |
| job | 1,714 / 1,714 | 2,468 / 2,468 | 1,697 / 1,697 | 2,451 / 2,451 |

Counter keeps a tail (main 144 B, tail 200 B); policy and job pack
whole at their event's park, as before; job's idle sessions pay 28 B
(10,000) and 44 B (100,000) for tails kept during their create. The
bound max(held / 4, 256) kept up to a quarter of a small heap dead:
policy 1,010 / 1,459 and user 814 / 1,100 at 10,000.

Callgrind over the memory benchmark (1,000 sessions), against packing
every payload: counter 222,796,468 → 222,900,204 (+0.05 %), policy
266,777,820 → 267,128,773 (+0.13 %), user 336,345,598 → 336,068,664
(−0.08 %), job 801,409,265 → 799,908,672 (−0.19 %). A park's collection
is its trace (roots, plan, the handles' sweep); the copy it saves is
under 100 instructions for these heaps, so packing's +13 % stays. The
18 workloads are unchanged (requests −157 instructions). Only a young
collection that does not trace the pinned objects (a remembered set or
a write barrier) would remove that cost; it is not built.

## 2026-12-05: a session's argument slots are shared

At 6ae110e3 a counter session held 699 B idle at 10,000 sessions, above
QuickJS's 648. Its record was 436 B: the session (208 B), seven
well-known ids, 8 B of slack, and 24 slots of 8 B. Fifteen of those
slots only carried a call's arguments and results from the SCXML
datamodel into the realm (`datamodel/datamodel.c`). No slot of them is
read after the datamodel call that wrote it, so they are shared now:
`bind_event`'s eight fields take eight such slots, and every other
call's arguments take those eight too. `bind_event` imports the event's
data first, so the documents' metadata it writes is free again when the
raw text is written. The record then sizes its slots' alignment exactly,
not with 8 B of slack. A counter session has 17 slots and a 376 B record,
so glibc's chunk is 384 B, not 448 B.

Resident bytes per session, idle and after one event (x86_64 Linux,
Intel Xeon @ 2.30GHz, 4 CPUs, 15 GiB):

| Chart | 10,000 | QuickJS | 100,000 | QuickJS |
|---|---|---|---|---|
| counter | 635 / 843 | 648 / 1,015 | 641 / 849 | 660 / 1,027 |
| policy | 981 / 1,373 | 1,048 / 1,590 | 944 / 1,344 | 1,056 / 1,593 |
| user | 778 / 1,050 | 835 / 1,202 | 766 / 1,037 | 848 / 1,214 |
| job | 1,772 / 1,772 | 2,468 / 2,468 | 1,698 / 1,698 | 2,451 / 2,451 |

Before, at the start of p3-datamodel and the same at 6ae110e3 to within
5 B: counter 700 / 908 and 705 / 913, policy 1,047 / 1,460 and
1,008 / 1,472, user 843 / 1,111 and 830 / 1,086, job 1,840 / 1,841 and
1,763 / 1,763. Every chart is at or below QuickJS again, idle and after
one event, at both populations; counter's margin idle is 13 B (10,000)
and 19 B (100,000).

## 2026-12-05: frames point into segments of locals

Measured at a102f78a5 against its parent 4c304d567 with `sizeof` of the
executor and the frame, and the CLI's allocator counting the chunks a
recursion takes (x86_64 Linux, Intel Xeon @ 2.30GHz, 4 CPUs). A frame
held 256 slots inline (2,072 B) and the executor 128 of them (265 KB of
its 333 KB). Now a frame points to its function's `frame_width` slots in
the executor's locals, an inline segment of 2,048 slots and then
segments of 4,096 from its allocator, and frames past the 128 inline
ones come in chunks of 128 from the allocator too (a9c12fdd0).

| | Before (4c304d567) | After (a102f78a5) |
|---|---|---|
| `ta_frame` | 2,072 B | 40 B |
| executor | 333,496 B | 89,816 B |
| a deep guest call (two frames, a one-argument function) | 4,144 B | about 290 B (210 B of locals, 80 B of frames) |
| session record / parked rest | 176 B / 336 B | 176 B / 336 B |

An idle session is unchanged: it holds no frames. The executor
workspaces of the CLI (`apps/cli/main.c`, 384 KiB), the SCXML datamodel
(`datamodel/datamodel.c`, 384 KiB) and the protocol adapter
(`protocol/engine-adapter.c`, 512 KiB) were sized for the old executor
and are unchanged.

## Rerunning

From `tinyscript/`, on an otherwise idle machine:

```sh
(cd ../tinyactors-core && mise run build --release)   # core's layers, in a checkout of your own
SXML=/path/to/sxml bench/memory/run.sh 10000 100000
```

It prints one table per run and writes every row to
`build/memory/memory.csv` (`BUILD` changes the directory, `CORE_LIB` the
core libraries). The 100,000 Tinyscript runs need about 7.5 GB free.
