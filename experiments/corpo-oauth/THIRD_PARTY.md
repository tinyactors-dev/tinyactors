# Dependency provenance

Production npm dependencies are declared in `package.json` and pinned transitively in `package-lock.json`. Install the lockfile with `npm ci`; no dependency runtime is copied from the developer's `node_modules` into the source release.

| Component | Version in this source | License | Purpose |
| --- | --- | --- | --- |
| `@tinyactors/node` | 0.4.0 | MIT | Embedded TinyActors host |
| `ipaddr.js` | See lockfile | MIT | Metadata destination address policy |
| `xstate` | See lockfile | MIT | Generated alternative projection and parity verification |
| `@tinyactors/scxmljs` | 0.5.1 | MIT | Inspector visualization only |
| `@tinyactors/scxmljs` | 0.6.0 (`package.json`, exact) | MIT | The lab page's chart diagrams (`<scxml-view>` over a session that runs nothing); `site/stage-lab.mjs` copies its modules but the data models' engines |
| `@tinyactors/wasm` | 0.4.0 | MIT | The lab's engine, in its Worker |
| IBM Plex Sans, IBM Plex Mono, Newsreader (`lab/fonts/`) | from Google Fonts, via the Tinyactors design system | SIL Open Font License 1.1 | The lab page's type |

SCXMLJS comes from the exact npm tarball recorded in `inspector/data/visualization/vendor/scxmljs/provenance.json`. `scripts/vendor-scxmljs.py` verifies its pinned SHA512 before extracting files and records SHA256 for each distributed file. `python3 scripts/vendor-scxmljs.py --check` checks those bytes offline. Its upstream MIT license and third-party notices are preserved alongside the files, with XML copies for the hosted artifact publisher.

The visualization distribution contains upstream JS/CSS files with trailing whitespace normalized, but omits execution data-model engines, executable entry points, type declarations and source maps. The inspector supplies a non-executing model/session. It requires no CDN, dynamic engine, WebAssembly or external font at runtime.

Sources: https://scxmljs.tinyactors.dev/docs/view/ and https://scxmljs.tinyactors.dev/docs/bundling/ ; upstream repository https://github.com/tinyactors-dev/scxmljs . The pinned package's own license and notices are authoritative. The project owner's licensing for original provider source is separate from these third-party licenses.
