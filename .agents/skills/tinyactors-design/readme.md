# Tinyactors Design System

The shared visual language for **tinyactors** (`tinyactors.dev`, C11 / Node / Bun / Python / WASM runtimes, CLI, Inspector) and **tinyscript** (`tinyscript.tinyactors.dev`, embeddable JS/TS sandbox engine).

Browse every token, atmospheric wash, depth/3D view, site-kit pattern, and live `@dsCard` specimen in the Orb **Design System** portal (`.amp/services.yaml`) or by running `mise run design:showcase`.

## Art direction

### Why ants
An ant is a finite state machine: it reacts to events, follows trails, and carries out actions according to its role. Alone it is tiny; together in a nest, millions of small actors do serious work and communicate only by message passing:

- **ant** = actor
- **role** = chart
- **nest** = system
- **between nests** = message passing only

### Why tiny, pine, and drafting
- **Efficiency is visible.** Tinyactors fits millions of actors in RAM and pays only for live state. Where memory, throughput, or switching cost matters, draw it directly—bytes, cache lines, rings, isometric density obelisks, and trace waterfalls—with exact numbers instead of adjectives.
- **Nature meets precision.** Warm vellum paper, graphite ink, umber wood, and forest pine give warmth; technical drafting rules, registration marks, construction grids, and PCB-style architecture drawings give mechanical clarity.
- **Show the system, not a lone hero object.** Many small parts neatly arranged and clearly connected read as tinyactors.

### Brand registers
Three registers share the same typography, spacing, and drafting discipline:

1. **Vellum Drafting (core default, `tokens/`):** Light vellum (`#F4EEE2` / `#FAF6EE`) and graphite ink (`#2A2622`) with pine (`#1F5E4A`) as the single accent; dark mode (`[data-theme="dark"]`) uses deep umber (`#18120D`) and parchment (`#F1E6D2`). Used across docs, reference pages, and the Inspector.
2. **Field Guide (`tokens/profiles/field-guide.css`, `data-profile="field-guide"`):** Warm field paper (`#FAF6EA`), full-bleed deep pine sections (`#194733`) with leaf-green primary actions (`#C5D294`), warm ochre hero wash, and 3-face isometric block shading (`--iso-pine-*`, `--iso-ochre-*`, `--iso-slate-*`). Used on `tinyactors.dev` pitch bands.
3. **TinyScript (`tokens/profiles/tinyscript.css`, `data-profile="tinyscript"`):** Press-proof Signal Yellow (`#F0DB4F`) over 40px drafting grids, warm editorial sand (`#EFE7D8`), and Deep Umber dark instrument stages (`#120D09`) with restrained pine and yellow radial washes. Used on `tinyscript.tinyactors.dev` and dark interactive comparison exhibits.

---

## Content fundamentals
- **Voice:** precise, calm, engineering-first. Lead with the problem or behavior, then the proof with a link to its source.
- **Exact runtime vocabulary:** state, event, transition, actor, host, segment, mailbox, hibernation, snapshot, migration, effect (defined in root `GLOSSARY.md`). Product names are lowercase: **tinyactors**, **tinyscript**.
- **Casing:** sentence case for headings and buttons ("Get started", "Send event"). Identifiers, event names, and state IDs are mono and verbatim (`order.401`, `PAY`, `paying`).
- **Examples are things people build:** orders, payments, subscriptions, checkouts, chat sessions, support tickets—never doors, light switches, traffic lights, or turnstiles.
- **Claims and numbers:** concrete, measured, and sourced (`1.4 KiB`, `3.38 µs`, `v0.4.1`) with `font-variant-numeric: tabular-nums`. Never claim "formal verification" (say "properties" and "generated runs").
- **No eyebrows on web/docs:** nothing sits above a heading (`website/AGENTS.md`, `kit/test/invalid/eyebrow.xml`).
- **Emoji:** never. Functional Unicode glyphs only: `→`, `·`, `⌘`, `⇧`, `▸`, `▾`.

### Label last
Words are the last tool, not the first. Use position, weight, line style, color, or motion before adding a caption. Put details that can be read off a ruler or hover state into tooltips or popovers, keep legends opt-in, and default status badges to a dot unless the state word is the point of the row.

---

## Visual foundations
- **Type:** **Newsreader** (serif, regular weight, `-0.02em` tracking; italic for one emphasised word) for display, `h1`, `h2`, and long-form prose (`--type-prose`, `18/1.6`). **IBM Plex Sans** for UI, `h3`, dense tables, and panel copy. **IBM Plex Mono** for code, identifiers, state/event names, and compact uppercase labels (`11px`, `+0.12em`). Self-hosted in `assets/fonts/`.
- **Spacing:** 4px base (`--space-1`…`--space-24`). Controls at `26 / 32 / 40px`. Content max `1120px`, prose `680px`, sidebar `248px`.
- **Corner radii:** Crisp drafting edges (`--radius-1: 1px` for chips/kbd, `--radius-2: 2px` for buttons, inputs, drafting sheets, memory cells, and code blocks). Use `--radius-panel: 6px` for editorial/reference cards, drawers, and dark exhibit stages. Circles for states/radios/dots; `--radius-pill` (`999px`) for switches, stacked meters, and compact status pills.
- **Drafting motifs:** (1) the **Sheet** (`.ta-sheet`): `1.5px` graphite rule, `4px` inset hairline, four corner registration marks—at most one per view. (2) The **Instrument plate** (`.ta-instrument`): inset hairline drafting frame with optional `.ta-instrument__grid` and `.ta-schematic-*` SVG classes. (3) The **Construction grid** (`--bg-grid`: `8px` minor / `40px` major) and **Dot canvas** (`--bg-dots`: `15px` dots for interactive simulators). (4) **PCB-style architecture drawings** (`ArchDiagram`).
- **Surfaces, washes, shaders, and dark stages:** Keep reading surfaces flat paper. Use restrained, tokenized atmospheric washes, utility gradients, and procedural canvases where they separate layers or frame interactive exhibits (see the showcase's **Shaders & Procedural** page):
  - `--stage-dark` (`#120D09`) with `--stage-glow-pine` and `--stage-glow-signal` for `.ta-stage--dark` live labs and 3D canvases.
  - `--spotlight-wash` for subtle cursor-tracked card hover sheen (`--mx`/`--my`).
  - `--field-hero-glow`, `--field-hero-scrim`, `--field-hero-scrim-mobile`, and `--field-scent-halo` for Field Guide hero backdrops over the WebGL2 sprite-atlas anthill (`website/examples/anthill/renderer.mjs`).
  - `--signal-grid` with rigged amber-tile presence ants (`website/sites/tinyscript/components/home.mjs`) and the live WebGL interference wave shader (`website/sites/tinyscript/components/compare.mjs`) for TinyScript hero bands.
  - `--hatch-gap` (`135deg` diagonal hairline hatch for unallocated memory/timeline gaps), `sections.css` `local`/`scroll` code-block scroll shadows, and `board.css` vertical header legibility scrims.
  - `--mood-paper` (`72%` translucent frosted vellum over a `30%` mood image behind news posts; opaque under `prefers-reduced-transparency`).
- **Depth & perspective:**
  - **Paper elevation (`.ta-paper-0..3`):** desk (grid), sheet (hairline), vellum overlay (translucent blur for live state over structure), loupe (ink edge + `--shadow-pop`). Only loupes and dialogs cast shadows.
  - **Focus (`.ta-dof` + `.is-focus`):** sharpens and lifts the active element while softly defocusing siblings.
  - **Generations (`.ta-gens`):** earlier snapshots/restarts stacked behind a card on registration offsets with crop marks.
  - **3D perspective (to explain structure):** `ExplodedLayout` for struct/message layers, `MailboxStack` for age-ordered queues, `ArchDiagram tilt` for extruded PCB hero boards, `ArchDiagram` `inner` for C4 zoom dives, and HiDPI Canvas isometric obelisks/cutaways inside `.ta-stage--dark` for capacity and switching comparisons. Never use decorative 3D in dense inspector tables.
- **Motion:** Transitions read like state changes. `--ease-step` (`80–140ms`) for UI; `--ease-out` (`220–360ms`) for panels and bars; `--ease-move` (`700ms`) for spatial moves (focus shifts, C4 dives, layer explosion). Respect `prefers-reduced-motion` everywhere.
- **Code & syntax highlighting:** Theme-aware `--surface-code` with design-token syntax classes (`.hljs-*` in `website/kit/style/code.css`), multi-file tabs, line numbers, and copy controls (`<ta-source>`).

## Iconography
- **Production sites (`website/`, `website/kit/`, `website/sites/tinyscript/`):** Never load icons from a CDN. Use vendored `lucide-static` SVGs inlined at build time and the vendored platform marks in `website/kit/icons/platforms/` (`c.svg`, `node.svg`, `bun.svg`, `python.svg`, `browser.svg`).
- **Standalone HTML prototypes:** `components/core/Icon.jsx` wraps Lucide (`16px` UI, `20px` headers, `1.5px` stroke, `currentColor`) via CDN for quick throwaway mockups only.

## Brand marks
- **Tinyactors symbol:** `assets/logo.svg` (rigged dorsal ant: `#302A26` ink, `#265E47` pine eyes/mandibles/antenna clubs), `assets/logo-mark.svg` (cropped transparent), `assets/logo-mark-mono.svg` (`currentColor`), and full lockups/favicons/PWA icons in `assets/brand/`. Clear space: ¼ symbol height (or ¾ font size for wordmark alone). Wordmark: lowercase `tinyactors` in IBM Plex Mono 500, `-0.04em` tracking.
- **Rigged joints (for animation):** `assets/logo.svg` and `assets/ant-resting.svg` share joint IDs and `data-pivot` attributes (`#ant` > `#legs`, `#body`, `#head`, `#antennae`, `#eyes`, `#mandibles`), driven by `website/.agents/skills/ant-animation/`.
- **TinyScript mark:** `website/sites/tinyscript/brand/logo-mark.svg` — the tinyactors ant set on Signal Yellow (`#F0DB4F`).

---

## Production Site Kit patterns (`website/kit/`)
Production pages under `tinyactors.dev` and `tinyscript.tinyactors.dev` compile XML content into semantic HTML enhanced by zero-framework custom elements in `website/kit/components/` and `website/kit/style/`:

- **Navigation & shell:** Sticky header, tripartite docs shell (`docs.css`, `docs-toc.mjs`), command-palette search (`<ta-search>`), floating mobile nav (`float-nav.mjs`), and unified segmented selector (`<ta-tabs>` / `.ta-tabs--segmented` / `.ta-seg`).
- **Code & inline inspection:** Multi-file syntax-highlighted viewer (`<ta-source>`), viewport-clamped native source popover (`source-popover.mjs`), inline glossary definition popovers (`glossary.mjs`), copy wrapper (`<ta-copy>`), and Preview/Source output viewer (`<ta-output>`).
- **Disclosure, boards, and data:** Progressive disclosure (`<more summary>`), full-width expanding 2-column CBOR wire cards (`.wire-grid`), mosaic status boards (`.board` / `board.mjs`), ruled 20%-tick progress and comparison bars (`bars.css`), stacked conformance meters (`.ref-stack-bar`), and relative-date flip pills (`<ta-when>`).
- **Exhibits & telemetry:** Drafting instrument plate (`.ta-instrument`), dark exhibit stage (`.ta-stage--dark`), SVG protocol sequence diagrams (`.proto-seq-diagram`), live SCXML view (`<scxml-view>` / `chart.mjs` / `live-chart.mjs`), and OpenTelemetry waterfall (`<ta-trace-view>`).

---

## Repository layout and build

- **Token lock:** `website/mise/tasks/test` verifies that `tokens/{colors,typography,spacing,effects}.css` match `website/kit/design/tokens.xml` 1:1. Always update both together (edit `tokens.xml` with `mise exec -- sxml`).
- **Showcase portal:** `showcase/` holds the zero-dependency Orb Storybook portal (`mise run design:showcase`, registered in `.amp/services.yaml`). It auto-discovers every `@dsCard` in `guidelines/` and `components/`, syncs light/dark theme into card iframes, and previews all three brand registers and site-kit patterns.
- **Prototyping React bundle:** `components/**/<Name>.jsx` compiles into `_ds_bundle.js` (`window.TinyactorsDesignSystem_2f489e`). After changing a `.jsx` component, run:
  ```
  npm install
  npm run build
  ```

### Index
- `SKILL.md` — concise agent router and hard rules
- `styles.css` — core entry stylesheet (`tokens/` + `components/components.css`)
- `tokens/` — `fonts.css`, `colors.css`, `typography.css`, `spacing.css`, `effects.css`, `base.css`
- `tokens/profiles/` — `field-guide.css`, `tinyscript.css`
- `showcase/` — live Orb Storybook portal (`server.mjs`, `index.html`, `app.css`, `app.mjs`)
- `components/components.css` — core component, depth, instrument, and dark stage styles
- `components/` — React prototyping components with `.d.ts`, `.prompt.md`, and `.card.html`:
  - `core/`: `Button`, `IconButton`, `Icon`, `Kbd`
  - `forms/`: `Input`, `Select`, `Checkbox`, `Radio`, `Switch`
  - `display/`: `Badge`, `Tag`, `Card`, `CodeBlock`, `Sheet`
  - `feedback/`: `Dialog`, `Toast`, `Tooltip`
  - `navigation/`: `Tabs`
  - `observability/`: `SpanTree`
  - `architecture/`: `ArchDiagram` (PCB C4 diagram, `tilt` 3D board, nested `inner` dive)
  - `memory/`: `MemoryLayout`, `RingBuffer`, `ExplodedLayout` (3D stack), `MailboxStack` (3D queue)
- `guidelines/` — 25 `@dsCard` foundation specimens (Brand, Colors, Type, Spacing, Depth)
- `explorations/` — `Depth Sketches.html` (12 interactive depth/3D studies), `Memory Sketches.html`
- `ui_kits/` — standalone prototyping kits (`website/`, `inspector/`)
- `assets/` — rigged ant SVGs, `brand/` logo pack, and self-hosted `fonts/`
