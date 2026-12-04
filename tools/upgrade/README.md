# The upgrader

`mise run upgrade -- PATH...` upgrades an application's code for the
releases of core 0.6, `@tinyactors/node` 0.5 and `tinyactors` 0.5. It
rewrites what can be rewritten without reading the program's intent, and
reports what needs a hand, with its place. Read the diff before you commit
it.

```bash
mise run upgrade -- --check ~/src/shop   # report, write nothing; exit 1 when there is something
mise run upgrade -- ~/src/shop           # rewrite, then report what needs a hand
mise run upgrade -- --test               # the rules' own tests
```

A path is read from the directory mise was run from, or `--cd` it to this
repository: `mise run --cd ~/src/tinyactors upgrade -- ~/src/shop`.

## What it does

The code is rewritten by ast-grep rules (`rules/`, each with a `note` saying
what changed and what the fix does, and a test in `tests/`):

| Rule | Language | Change |
|---|---|---|
| `c-add-image-input` | C | `ta_host_add_image(host, bytes, &segment)` takes `&(ta_host_image_input){bytes, 0}`; lend a `ta_buffer` instead of 0 to read why a chart cannot attach |
| `c-realm-shared` | C | `TA_DATAMODEL_ECMASCRIPT_REALM_AUTO` is `TA_DATAMODEL_ECMASCRIPT_REALM_SHARED` |
| `js-datamodel-native`, `ts-…` | JavaScript, TypeScript | `datamodel: 'native'` is `datamodels: { node: {} }`, and `datamodels: { browser: {} }` in a file that imports `@tinyactors/wasm` |
| `js-datamodel-quickjs`, `ts-…` | JavaScript, TypeScript | `datamodel: 'quickjs'` beside `quickjs: options` is `datamodels: { ecmascript: options }`, and `js-quickjs-options` removes the `quickjs` entry |
| `js-datamodel-quickjs-default`, `ts-…` | JavaScript, TypeScript | `datamodel: 'quickjs'` alone is `datamodels: { ecmascript: {} }` |
| `py-host-datamodels` | Python | a `Host(...)` or `Host.restore(...)` with no `datamodels=` gets `datamodels={"python": {}, "ecmascript": {}}`, the two it registered before |

Charts are XML, which ast-grep does not parse; the task reads each `.scxml`
under the paths and reports:

- a `def` in a `"python"` chart's `<script>`, inline or in its `.py` `src`:
  move the function to a module given with `Host(..., modules=...)`, with
  the session as its first parameter, and call it as `module.function(...)`;
- a top-level `function` in a `"node"` or `"browser"` chart's `<script>`:
  a script is a function body now, so the function is that run's own; move
  it to a module given with `new Host(charts, {modules})`, where `this` is
  the session during the call;
- each `"ecmascript"` chart of an application on `@tinyactors/node` that
  never chose QuickJS: it ran in the application's engine and runs on
  QuickJS now; keep it portable, or declare `datamodel="node"`, register
  `node`, and move its functions to modules;
- a `.mjs` module declared by a chart of a runtime datamodel (`"python"`,
  `"node"`, `"browser"`): modules in the image are a portable chart's.
