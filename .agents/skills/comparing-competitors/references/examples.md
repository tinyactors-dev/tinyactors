# Good and Bad Examples for Competitor Comparison Pages

Concrete pairs from building `/compare/ibex/` showing what fails and what works.

## 1. Introducing the competitor

**Bad (VM internals jargon wall before the reader knows what it is):**
> Ibex compiles TypeScript ahead of time with Oxc to `.ibc` bytecode and runs it on a C computed-goto loop over a 512 KiB bump-pointer nursery inside a Rust VM. When bytecode is not enough, hot code can drop to C11 (`--aot`), zero-VM `.ibx.ts` under 100 KiB or Rust via `ibex-seam`.

**Good (plain language, developer to developer):**
> Ibex is a TypeScript and JavaScript engine written in Rust at Expo. It compiles TypeScript to bytecode ahead of time without a JIT, and hot paths can also compile to C or call straight into Rust. In a warm VM, it beats tinyscript on every unmodified npm library below.

Why it works: the reader immediately learns what Ibex is, what stack it lives in, and what its main advantage is without decoding five project-specific terms in the first two sentences.

## 2. Respecting attention: do not repeat chart numbers in prose

**Bad (reading out the bar chart right above the bar chart):**
> Across 9 unmodified npm libraries on Linux x64, Ibex beat tinyscript on all 9 warm-call runs by 1.06× to 2.88×. React 19 ran in 3.49 ms vs 10.06 ms, Zod v4 in 2.16 ms vs 3.27 ms and YAML in 50.87 ms vs 53.72 ms. Across 1,000 live sessions, Ibex also switched faster at 1.39 µs per event vs 3.38 µs in tinyscript.
> *(followed immediately by a bar chart showing React 19, Zod v4, YAML, and 6 other libraries)*

**Good (state the takeaway once, hand off to the chart):**
> In a warm VM, it beats tinyscript on every unmodified npm library below.
> *(bar chart carries every library's exact ms; decision table carries the `1.39 µs/event` round-robin figure)*

## 3. Process artifacts on a results page

**Bad (exposing authoring history, commands, and repo file paths to the reader):**
> Wiring React 19 hit one snag: `react-dom/server.browser` ran unmodified in tinyscript because tinyscript includes `MessageChannel`. Ibex threw `ReferenceError: MessageChannel is not defined`, so both engines ran `react-dom/server.edge` below.
> Caption: Re-run with `mise run bench ibex`; plotted directly from `data/cold-boot-ibex.xml` and `examples/session-memory/results.xml`.

**Good (state the method and compatibility fact directly, zero plumbing):**
> Caption: Median warm call in milliseconds on Linux x64 (11 runs after 2 warmups, outputs checked against Node.js); shorter is better. React 19 runs `react-dom/server.edge` because Ibex does not provide `MessageChannel`. Click the code icon on any row for the script.

## 4. Apples-to-apples measurement vs reading a constant from code

**Bad (plotting a virtual heap floor against measured physical RAM):**
> Ibex (4 MiB floor): 39.1 GiB at 10,000 sessions — Ibex OOMs an 8 GB host at 2,048 VMs.
> tinyscript (measured): 5.3 MiB at 10,000 sessions.

Why it failed: `Heap::compute_layout` clamps `max_heap_bytes` to 4 MiB, but `Cage::reserve_with_mode` allocates via anonymous `mmap`, which Linux demand-pages lazily on write. Measuring actual Linux `Private_Dirty` RSS across 100 idle and 1,000 active Ibex VMs showed **255 KiB** idle and **207 KiB** active — roughly 15× smaller than 4 MiB, fitting ~33,000–40,500 live VMs in 8 GB.

**Good (measured physical RAM on both sides, identical workloads and checksums):**
> Ibex (measured RSS): 255 KiB/VM idle after major GC; 207 KiB/VM active across 1,000 live VMs (~40,542 VMs in 8 GB).
> tinyscript (measured): 497 B/realm idle; 2,368 B/session active across 1,000,000 live sessions (2.4 GB total).

## 5. Source-checked nuance over rough summaries

**Bad (assuming fuel exhaustion aborts because snapshots require quiescence):**
> `OutOfFuel` aborts the call; active frames return `Err(NotQuiescent)`.

**Good (verified in `fuel.rs` and `snapshot.rs`):**
> Supports resumable fuel stepping in RAM, but saving an `IBS0` snapshot requires an idle VM with an empty stack and no pending microtasks. Idle snapshots measure 70 KiB raw (23 KiB gzipped); durable restarts replay events from a journal.

## 6. Exhibits: real plotted curves vs decorative cartoons

**Bad:**
- Side-by-side isometric boxes representing "4 MiB cages" and bouncing packet dots hitting a red X labeled `NotQuiescent`, with 2–3 sentences of explanation baked into captions and stat bars.

**Good:**
- **Warm-vs-cold crossover chart (`ibex-crossover`):** Library selector (`Zod v4`, `React 19`, `XState v6`, `Valibot`, `YAML`), calls-per-invocation slider, 3 single-line stat cards (`tinyscript`, `Ibex`, `Faster for this run`), and two real `cold + N × warm` lines with a vertical dashed crossover line.
- **Measured session RAM chart (`ibex-memory`):** Mode selector (`Idle realms`, `Active stateful`, `AgentPool (8)`), log-scale session slider (`10` to `1M`), 3 single-line stat cards, and log-log measured RSS curves against a horizontal dashed `8 GB host RAM ceiling` marking the exact VM count where Ibex crosses 8 GB.

## 7. Single source of truth for numbers

**Bad:**
- Typing `3.27 ms`, `1.82 ms`, `497 B`, or `255 KiB` directly into `compare-<id>.xml`, `competitors.xml`, or `compare-exhibits.mjs`.

**Good:**
- Store raw runs in `data/real-libraries-<id>.xml`, `data/cold-boot-<id>.xml`, `examples/<id>-memory/session-memory.xml`, and `examples/<id>-memory/round-robin.xml`.
- Compute derived ratios, totals, and formatted strings once in `render/facts.xq` (`data/facts.xml`).
- Render prose/table values with `<fact ref="..."/>`, and pass structured arrays/objects to JS exhibits through `data-exhibit-facts` in `render/site.xsl` so `compare-exhibits.mjs` throws if any build-time dataset is missing.
