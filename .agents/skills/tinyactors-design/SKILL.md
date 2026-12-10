---
name: tinyactors-design
description: Design and build interfaces, interactive exhibits, diagrams, visual assets, and prototypes for Tinyactors and TinyScript, in both production (`website/`, `website/kit/`, `website/sites/tinyscript/`) and standalone HTML artifacts. Covers brand registers (Vellum, Field Guide, TinyScript), tokens, atmospheric washes, depth and 3D perspective components, site-kit widgets, and the live Orb showcase portal.
user-invocable: true
---

# Tinyactors & TinyScript Design System

Browse every live specimen—tokens, atmospheric washes, depth/3D plates, site-kit widgets, and all 36 `@dsCard` files—in the Orb **Design System** portal (`.amp/services.yaml`), or run `mise run design:showcase`.

## 1. Choose the brand register first

- **Vellum Drafting (default):** Warm tracing paper (`--vellum-100`/`--vellum-50`), graphite ink (`--graphite-900`), and pine (`--pine-500`) as the sole accent. Dark mode switches to deep umber (`--umber-950`) and parchment (`--parchment-100`). Use for docs, reference pages, and the Inspector. Entry: `styles.css` (or `website/kit/design/tokens.xml`).
- **Field Guide (`tokens/profiles/field-guide.css`, `data-profile="field-guide"`):** Warm field paper (`--field-paper`), deep pine editorial bands (`--field-pine` with `--field-leaf` primary actions), and 3-face isometric shading ramps (`--iso-pine-*`, `--iso-ochre-*`, `--iso-slate-*`). Use for `tinyactors.dev` pitch sections and architectural exhibits.
- **TinyScript (`tokens/profiles/tinyscript.css`, `data-profile="tinyscript"`):** Press-proof Signal Yellow (`--signal-yellow: #F0DB4F`) over 40px drafting grids (`--signal-grid`), editorial sand (`--signal-sand`), and Deep Umber dark instrument stages (`--stage-dark: #120D09`). Use for `tinyscript.tinyactors.dev`, compiler/engine comparisons, and dark interactive labs.

## 2. Reach for spatial and technical primitives, not flat cards

Defaulting to plain text cards loses the visual identity of Tinyactors. Match the structure you are explaining to the richest primitive that carries the meaning:

- **Memory, structs, or binary layouts:** Read `components/memory/ExplodedLayout.prompt.md`, `MemoryLayout.prompt.md`, and `RingBuffer.prompt.md`. Use `ExplodedLayout` (`memory-depth.card.html`) for clickable 3D axonometric layer stacks, `MemoryLayout` for cache-line byte maps, and `RingBuffer` for SPSC/MPSC queues.
- **Mailboxes, queues, and actor history:** Read `components/memory/MailboxStack.prompt.md` for receding 3D perspective message stacks, or use `.ta-gens` (stacked registration sheets with crop marks in `components/components.css`) for earlier snapshots and restart generations.
- **Architecture, latency zones, and data movement:** Read `components/architecture/ArchDiagram.prompt.md` and inspect `components/architecture/architecture-depth.card.html`. Use PCB chips with chamfered cost-typed traces (`stream`, `shared`, `copy`, `dont`), `inner` for click-to-zoom C4 dives, and `tilt` for extruded 3D hero boards that flatten on hover.
- **Live state over structure and focus:** Use the 4-level paper system (`.ta-paper-0..3`: desk, sheet, translucent frosted vellum overlay, loupe) and optical depth of field (`.ta-dof` + `.is-focus` on the active child; see `guidelines/depth.html` and `explorations/Depth Sketches.html` for all 12 depth studies).
- **Interactive exhibits, benchmarks, shaders, and 3D canvases:** Wrap light technical schematics in `.ta-instrument` / `.ta-instrument__grid` (inset hairline rule + `.ta-schematic-*` SVG classes). Wrap dark interactive labs, 3D isometric obelisks, and comparison canvases in `.ta-stage--dark` (`--stage-glow-pine`, `--stage-glow-signal`, `.ta-stage--dark__tip`). For live hero backdrops and procedural surfaces, follow the showcase's **Shaders & Procedural** recipes: WebGL2 sprite-atlas anthill + `--field-hero-scrim` (`website/examples/anthill/renderer.mjs`, `website/demos/homepage-motion/layout.css`), WebGL interference waves (`website/sites/tinyscript/components/compare.mjs`), and the amber-tile rigged-ant grid with headline contrast guard (`website/sites/tinyscript/components/home.mjs`).
- **Telemetry and protocol traces:** Use `SpanTree` (`components/observability/SpanTree.prompt.md`) or `<ta-trace-view>` (`website/kit/components/trace-view.mjs`) for OpenTelemetry waterfalls, and SVG sequence diagrams (`.proto-seq-diagram`) for host/engine exchanges.

## 3. Production site kit vs standalone prototypes

- **Production sites (`website/`, `website/sites/tinyscript/`):** Build with the semantic XML schema and `website/kit/` components—never import React or CDN scripts. Reuse the shipped kit primitives: unified segmented tabs (`<ta-tabs>` / `.ta-tabs--segmented` / `.ta-seg`), syntax-highlighted multi-file code (`<ta-source>` + `highlight.mjs`), native anchored source and glossary popovers (`source-popover.mjs`, `glossary.mjs`), command-palette search (`<ta-search>`), progressive disclosure (`<more summary>`), full-width expanding wire cards (`.wire-grid`), mosaic status boards (`.board` / `board.mjs`), ruled 20%-tick progress and comparison bars (`bars.css`), stacked status bars (`.ref-stack-bar`), output Preview/Source switchers (`<ta-output>`), and relative-date flip pills (`<ta-when>`).
- **Standalone HTML mocks, slides, and prototypes:** Link `styles.css` (plus a profile from `tokens/profiles/` when needed), load `_ds_bundle.js` (`window.TinyactorsDesignSystem_2f489e`) for the React components, and serve over HTTP (cards fetch SVGs and fonts). Rebuild `_ds_bundle.js` with `npm run build` after editing any `components/**/*.jsx`.

## 4. Non-negotiable rules and gotchas

- **Keep `tokens/*.css` and `website/kit/design/tokens.xml` identical:** `website/mise/tasks/test` fails when the two diverge. Update `tokens.xml` with `mise exec -- sxml` whenever changing `tokens/{colors,typography,spacing,effects}.css`.
- **No eyebrows on web or docs pages:** `website/AGENTS.md` and `kit/test/invalid/eyebrow.xml` refuse eyebrows above headings. Keep mono uppercase labels inside dense inspector panes, code headers, and table legends only.
- **Atmospheric washes and utility gradients, never loud gradients:** Use only the tokenized washes and utility gradients (`--bg-grid`, `--bg-dots`, `--hatch-gap`, `--stage-glow-pine`, `--stage-glow-signal`, `--spotlight-wash`, `--mood-paper`, `--field-hero-glow`, `--field-hero-scrim`, `--field-scent-halo`, `--signal-grid`, plus `sections.css` scroll shadows and `board.css` header scrims) and keep text contrast AAA/AA. Respect `prefers-reduced-transparency` and `prefers-reduced-motion`.
- **Intentional radii split:** Keep drafting sheets, instrument plates, memory grids, code blocks, and buttons crisp (`--radius-1: 1px`, `--radius-2: 2px`). Use `--radius-panel: 6px` only for editorial/reference cards, drawers, and dark stages; reserve `--radius-pill` for switches, stacked meters, and status pills.
- **No external CDNs in production:** Vendor fonts (`assets/fonts/`), icons (`website/kit/icons/platforms/` and `lucide-static`), and browser libraries locally. The Lucide CDN fetch inside `components/core/Icon.jsx` is for standalone prototyping only.
- **Examples model real systems:** Use orders, payments, subscriptions, checkouts, chat rooms, or support tickets—never doors, light switches, traffic lights, or turnstiles. Supported runtimes include C11, Node, Bun, Python, WASM, and TinyScript.

Read `readme.md` for full brand foundations, voice rules, typography scale, brand mark rigging, and the complete file index.
