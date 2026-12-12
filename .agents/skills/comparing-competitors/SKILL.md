---
name: comparing-competitors
description: Researches a competing engine, runs repeatable apples-to-apples benchmarks, wires single-source XML facts, and writes a decision-led /compare/<competitor>/ page with data-driven exhibits for tinyscript.tinyactors.dev. Use when adding or revising a competitor in research/competitors.xml, drafting or rewriting a /compare/<competitor>/ page, or building comparison benchmarks and exhibits. Not for homepage landing exhibits or non-comparison docs pages.
---

# Comparing Competitors

Write `/compare/<competitor>/` pages on `website/sites/tinyscript/` to answer one question: how these two engines differ and when a developer should choose each. Read `references/examples.md` before drafting copy or designing exhibits.

## Workflow

### 1. Verify claims in primary source code first

Read the competitor's actual source files, not only its README or announcement post, before writing any claim about memory, fuel, snapshots, language coverage, or security boundaries. Record every claim with its exact source URL in `website/sites/tinyscript/research/competitors.xml` using `mise exec -- sxml` (never hand-edit XML or XSL). Fetch the official logo SVG into `website/sites/tinyscript/research/logos/`.

### 2. Measure both sides on the same axis, repeatably

Measure the competitor against tinyscript on the same machine, the same workloads, and verified identical outputs/checksums. Never compare a measured physical RSS on one engine against a configured virtual heap floor, estimate, or README number on the other.

- Warm and cold execution: add or run the engine in `website/sites/tinyscript/examples/real-libraries/` (`--engines=tinyscript,<id> --cold-boot`), writing schema-validated `data/real-libraries-<id>.xml` and `data/cold-boot-<id>.xml`.
- Live session RAM, snapshots, and round-robin switching: run `examples/session-memory/workload.js` (`idle-100`, `5mb-100`, `5mb-10`) and `examples/round-robin/workload.js` (`rr-100`, `rr-1k`) against the competitor's real embedding API, measuring actual Linux physical RAM (`Private_Dirty` / `VmRSS`) rather than virtual reservations (`VmSize`), and write schema-validated `examples/<id>-memory/session-memory.xml` and `round-robin.xml`.
- Register the competitor in `website/sites/tinyscript/mise/tasks/bench` so `mise run bench <id>` re-runs every benchmark and regenerates `data/facts.xml` in one command.

### 3. Keep one XML source of truth for every number

Every measured figure in prose, tables, and interactive charts must flow from measured XML files through `render/facts.xq` into `data/facts.xml` and `render/site.xsl`'s `data-exhibit-facts` JSON island.

- Register new non-kit XML datasets (`session-memory.xsd`, `round-robin.xsd`) under `examples/<id>-memory/` and add them to `sources`, `facts_xml`, and `version_inputs` in `website/sites/tinyscript/mise/site.rb`. Keep `data/*.xml` for kit-schema files (`bars.xsd`, `facts.xsd`).
- Reference every number in `content/pages/compare-<id>.xml` with `<fact ref="..."/>` or `<metric .../>`; write zero hardcoded measurements in prose, tables, or `compare-exhibits.mjs`.
- In `mise/tasks/test`, verify the new `data-exhibit-facts` keys exist and are non-empty.

### 4. Structure the page around the reader's decision

Guide the reader straight to `#choose` in three sections (`#what`, `#differences`, `#choose`) without repeating a README feature checklist:

- Hero lede: name what both engines share in one sentence, then state the core split in one sentence.
- `#what`: open with a plain two-sentence introduction to the competitor (what it is, what language it is written in, what it optimizes for), then present the first major fork (typically speed or execution model) backed by the bar chart and a plotted chart.
- `#differences`: cover the remaining architectural forks (measured live session RAM, snapshotting/pausing, language coverage, host stack) using a plotted data chart, one compact 6-row decision matrix, and at most two short diptychs for nuances the table cannot carry.
- `#choose`: close with two concrete "Use X when…" lists so a developer can decide in ten seconds.

### 5. Write plain developer-to-developer prose

Load the `dario-voice` skill when drafting. Keep every sentence under 30 words (`schema/site.xsd` enforces this).

- Introduce the competitor in everyday terms; keep VM internals (compiler frontends, dispatch techniques, nursery sizes, internal crate names) out of the opening paragraph.
- Say each fact once. When a bar chart or table immediately follows a paragraph, hand off to the chart instead of listing the same timings in prose.
- Keep process narration and repo artifacts off the page. Never mention `mise run bench`, file paths (`data/*.xml`, `examples/*`), or debugging stories ("wiring X hit a snag") in published copy or chart footnotes.
- Never write "formal verification" in site XML (`schema/site.xsd` refuses it); name the specific tools ("Verus, Lean 4 and CBMC proofs") and state what their TCB excludes.

### 6. Build data-driven exhibits, not cartoons

Add interactive exhibits in `website/sites/tinyscript/components/compare-exhibits.mjs` only when plotting real measured curves from `data-exhibit-facts` makes a tradeoff clearer than a static table (such as cold-start + warm-call crossover or log-log measured session RAM against an 8 GB host ceiling). Reuse `.compare-lab__bar`, `.ta-seg.compare-lab__presets`, `.compare-lab__controls-row`, `.compare-lab__summary-strip`, `.compare-lab__chart-wrap`, and `.compare-lab__canvas--tall`. Avoid schematic cartoons, isometric boxes, or multi-line prose overlays on canvases.

### 7. Verify builds, contracts, and rendered pixels

1. Run `mise run //website/sites/tinyscript:test`, `mise run check-acronyms`, and `mise run check-portability`.
2. Serve the built site with `amp orb service start` / `restart`, open `/compare/<id>/` in `agent-browser` at `1280 720 2` and `390 844 2`, check for zero console errors, toggle every exhibit control and preset, and inspect every screenshot with `view_media` for clipped labels, wrapping stat cards, or overlapping text.

## Gotchas

- **Demand-paged `mmap` is not physical RAM:** An engine with a 4 MiB or 64 MiB minimum heap config may only fault ~200–300 KiB of `Private_Dirty` RSS when idle. Measure RSS on Linux directly.
- **Check exact `fuel.rs` and `snapshot.rs` behavior:** Distinguishing in-RAM fuel stepping from mid-call snapshot serialization requires reading the VM code; do not infer one from the other.
- **No duplicate `id="lab"`:** When a comparison page has exhibits in both `#what` and `#differences`, `render/site.xsl` uses `preceding::s:exhibit` so only the first exhibit gets `id="lab"`.
- **Single-column vs balanced prose in `#what`:** When `#what` omits `<claims>`, `render/site.xsl` uses `.compare-prose--balanced` so two short paragraphs fill the row cleanly instead of leaving an empty sidebar column.
