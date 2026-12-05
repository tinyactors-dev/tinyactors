# The corpus

Real programs Tinyscript is measured on: the libraries the real-code gate
runs (zod, xstate, @xstate/store, Pi's packages), their selected tests, and
the programs of the other corpus projects. `selection.xml` names them;
`selection.xsd` says what each element means.

## Layout

- `upstream/`: the corpus projects' sources at their pinned commits.
- `vendor/NAME@VERSION/`: packages as npm publishes them, from the tarball
  `selection.xml` records (with its integrity and sha256): every file but
  the declarations, source maps and README.
- `node_modules/`: one link per vendored package, by its name
  (`node_modules/@earendil-works/pi-ai` to
  `vendor/@earendil-works/pi-ai@1.8.0`). A program in the corpus resolves
  bare specifiers through it as Node does, in the CLI and in the replays.
- `programs/`, `transcripts/`, `shims/`, `tools/`: the selected programs,
  their recorded runs, the test harness's stand-ins and the tools that make
  them.

## Transcripts

A transcript is compiled to replay data by `tests/transcripts/compile.xq`,
and each engine replays it:

- **Tinyscript** gets the entry alone and resolves every other module
  itself, by its own rules (relative, `#` and bare specifiers through
  `node_modules`, CommonJS), as the CLI does. Each module is named by its
  path below the tinyscript directory (`corpus/vendor/zod@4.6.7/index.js`),
  and its text is the file as written. Only a test program's specifiers that
  the transcript's import map redirects (the harness's `vitest` and `node:`
  shims, a library source redirected to its published build) are rewritten,
  to relative paths; a vendored package is never touched. The replay driver
  (`tests/replay.c`) serves the replay's own texts by path and reads any
  other file from the checkout, so a replay runs from the tinyscript
  directory.
- **QuickJS-ng** gets the graph `compile.xq` resolved, every module named
  flat (`m0-main.ts`, `m1-vitest.js`, ...) with its specifiers rewritten to
  those names and TypeScript's types erased.
