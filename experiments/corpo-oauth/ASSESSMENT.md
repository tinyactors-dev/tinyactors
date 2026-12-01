# Assessment, 2026-12-01

The state of the corpo OAuth provider when it moved into `tinyactors/experiments/`
from its 2026-11-27 export, measured in a cloud container with 4 CPUs, Node
24.22.3 and `@tinyactors/node` 0.4.0.

## What it is

An OAuth 2.1 / OIDC authorization server for an MCP resource. Its protocol
decisions run as SCXML charts (20 charts, 3,211 lines in `charts/`). Pure
guards live in `protocol/policy.js`, and every outside effect goes through an
asynchronous I/O processor (`urn:corpo:http`, `crypto`, `store`, `clock`,
`authentication`, `audit`). A claims ledger ties it to the standards: 23 specs
pinned (`specs/`), split into 1,601 normative paragraphs
(`claims/registry.xml`), each with a review decision
(`claims/assessments.xml`: 1,054 green, 543 grey, 4 yellow). Each decision
links to chart states and to scenarios (`scenarios/`). The inspector
(`inspector/`, `npm run inspect`) shows the ledger as a matrix and paints a
claim green only when a current test run backs it.

## What works

- **The fast suite passes functionally:** 30 of 30 suites on real tinyactors
  with deterministic processors. It is marked "failed" only because it takes
  4.3 s against its own 2.8 s timer (`fast-test.mjs`).
- **The inspector works.** `python3 build-progress.py` regenerates its data,
  and the page loads in about 1 s with no console errors.
- **The charts read like the specs.** Each check is a guarded transition, each
  effect is a `<send>` to a processor, and every request has a deadline.

## Why progress stalled

1. **The binding made every host slow, and the harness grew around that.**
   About 80 % of the fast suite's CPU time is in tinyactors' own native
   datamodel (`tinyactors-napi/src/datamodel/realm.js`, `declarations()`), not
   in the provider. Sixteen charts include `protocol/policy.js` (27 KB, 498
   distinct identifiers). To find a script's top-level declarations,
   `declarations()` re-parses the whole script two or three times per
   identifier. That costs about 390 ms for each chart attach and the same
   again at compile time. Measured here: compiling takes 945 ms, and starting
   a native `Host` and spawning one chart takes 570–900 ms. The same host on
   quickjs starts in 73–146 ms, but the whole suite then takes 7.6 s, because
   quickjs evaluates events more slowly. Codex did not find the cause. It
   built workarounds instead: a host pool, worker threads, a SharedArrayBuffer
   image, and a module-loader hook (`testing/fast-transform.mjs`) that
   rewrites the test files with regular expressions before they run. The
   fast path also runs a different datamodel (native) from the default one
   (quickjs). **This is a tinyactors bug worth fixing first.** Memoizing
   `declarations()` by source text (once per realm, or once per process),
   or finding declarations in one pass, should remove most of this cost. The
   390 ms is measured; the speed-up after a fix is unverified.

2. **Three runtimes multiply every test.** The same assertions run against the
   `tinyactors run` CLI over JSON-RPC (`CLIHost`), the embedded binding
   (`EmbeddedHost`), and XState machines compiled from the SCXML by an XQuery
   pass through sxml (`generated/`, 2.4 MB). `processor-work.mjs` adds its own
   settlement layer on top: an idle loop of up to 500 turns, and pruning ended
   actors by probing `actorState` for stale errors. That layer repeats work
   the binding already does. The open blocker in the handoff (a CLI stale
   envelope that `stale()` does not recognize) comes from this layer. Only the
   embedded host is the product; the other two runtimes are comparisons.

3. **The evidence gate is all-or-nothing.** A claim turns green only when
   every stage of a full run passed with today's source fingerprint
   (`build-progress.py`). Any edit invalidates every result, and one timing
   failure zeroes the board, which is why it shows 0 evidence-complete today.
   The agent could not see partial progress, so it kept rerunning,
   re-fingerprinting and writing handoff prose (the export holds about 40 KB
   of status and review documents).

4. **The code is written to be compact, not read.** Most modules are dense
   one-line statements (`hosts.mjs`, `server.mjs`, `build-progress.py`), and
   the tests sit as 66 files at the top level next to 86 modules. It is hard
   for a person, or for a later agent, to change it safely.

## What changed in this move

Nothing in the charts, policy, processors or tests changed.

- Moved to `_archive/` (ignored by git): the history bundle (48 commits,
  2026-11-26 to 27; `git clone _archive/corpo-oauth-history.bundle`), the
  paused performance experiments, the stale evidence of 2026-11-27, the
  handoff notes (`START-HERE.md`, `docs/HANDOFF.md`, `handoff/`), the export
  scripts, and nine dead generators (`build_v2`–`v4.py`, `build_charts.py`,
  `make_contracts.py`, and `make-assessments.py`, which would overwrite the
  reviewed `claims/assessments.xml`).
- Removed publishing to the old ChatGPT-hosted dashboard
  (`dashboard-publish.mjs`, `testing/fast-feedback.mjs`, the call in
  `test-runner.mjs`, the `dashboard:publish` script, and a copy to
  `/workspace/sites/...` in `build-progress.py`).
- Emptied `inspector/data/` (16 MB of generated copies), keeping
  `visualization/` (its code and the vendored scxmljs). `build-progress.py`
  rebuilds the rest. `.gitignore` now ignores the generated data, `evidence/`
  and `_archive/`.

## Recommended next steps

1. **Fix `declarations()` in tinyactors-napi**, with a test that measures
   attach cost against script size. Then delete the fast-suite apparatus
   (`fast-transform.mjs`, the host pool, the worker shards) and run the tests
   as plain `node --test` files on one compiled image.
2. **Keep one runtime: the embedded binding.** Drop `CLIHost` and the XState
   compiler (or keep XState as a separate, optional comparison), and remove
   the settlement layer in `processor-work.mjs` wherever the binding's
   `idle()`, `onDone` and `answer() → false` already cover it.
3. **Make evidence per test, not per run.** Record each scenario's result with
   the hash of the files it depends on (its chart, `policy.js`, its test), so
   the inspector paints claims green as their own tests pass, and an edit
   invalidates only what it touches.
4. **Then restructure:** `src/` (charts, policy, processors, server),
   `test/`, `ledger/` (specs, claims, scenarios), `inspector/`; one
   `mise.toml` with `test`, `inspect` and `build` tasks, matching the
   monorepo.
5. Decide which of the four yellow claims to accept (listed in
   `_archive/handoff/STATUS.json`).

Running it needs `npm ci` (Node 24) and, for `npm run build` and the CLI
runtime, the `tinyactors` CLI and `sxml` binaries (`install-*.sh`).

## Progress, 2026-12-01 (later the same day)

The dashboard is published as an artifact and updated after each step:
https://claude.ai/artifact/TZY9vpCqYrotkJwyTSVeTg

**How it is kept current.** `node run-stages.mjs` runs every stage of
`test-stages.json` in parallel (about two minutes) and records each one in
`evidence/stages.json` with the source fingerprint and its own file's hash; it
does not stop at a failure. `python3 build-progress.py` turns that into
`inspector/data/progress.xml`: a claim is green when its own scenarios passed
on the selected runtimes (`CORPO_RUNTIMES`, the embedded binding by default)
at the current source. `python3 scripts/stage-dashboard.py` stages the page for
publishing. The fingerprint (`fingerprint-inputs.json`) covers what can change
a result (charts, policy, processors, contracts, shared fixtures and
scenarios); a test file counts only for its own stage, and docs, reviews and
the inspector count for none.

**Where things stand:** 69 of 70 stages pass (the 70th, CLI replay, runs only
with `CORPO_RUNTIMES=cli`). 993 claims are evidence complete, 65 are gaps, 543
do not apply to the selected profiles. Of the 1,058 implemented claims, 794
are captured in a chart (719 before this work), 42 only in a guard function,
70 in an I/O processor, 136 at the HTTP boundary and 16 as deployment duties.

**What changed:**
- Tests run on the embedded binding by default (`actorRuntimes`, opt in to
  `cli` and `xstate` with `CORPO_RUNTIMES`). The CLI runtime still fails the
  `oidc-dynamic` profile (the handoff's stale-envelope blocker).
- Tests updated where the charts had deliberately changed: an unauthenticated
  authorization error is a manual continuation page (`testing/http-navigation.mjs`
  for HTTP tests), a browser binding mismatch is 400, and a web refresh token
  without a browser session is refused.
- Fixed: signing in again in the same browser started a new browser session
  and so killed every refresh token bound to the old one
  (`authorize.scxml`, `sessionTime`). The grant-management store namespace was
  missing from the processor contract.
- Into charts: the authorization request's rules (`authorize.scxml`,
  `validate`, one state per rule group, replacing `authorization()` in
  `policy.js`); client metadata (`client-metadata.scxml`, invoked by `register`
  and `client-resolve`, replacing `normalizeClient()`); the refresh and code
  redemption checks in `token.scxml` (`refreshValidate`, `codeValidate`). A
  client ID metadata document the chart refuses is dropped from the HTTP
  processor's cache with the new `http.document.forget` message.

**Next:**
1. The 61 gaps besides the four reviewed yellows are mostly registration
   scenarios recorded as `shared` while their test runs them under one
   profile (`registration-compliance-test.mjs`): run each case under both
   profiles, or record the profile it ran.
2. The four yellows are decisions for the maintainer (see `_archive/handoff/STATUS.json`).
3. The 42 guard-only claims: ID token issuance and Google ID token checks
   (`googleClaims`, `requestObjectClaims` in `policy.js`) into
   `oidc-issue.scxml` and `google-login.scxml`.
4. The native datamodel's `declarations()` in tinyactors-napi (above).

## Progress, 2026-12-01 (afternoon)

- The dashboard has a live layer: the artifact's database holds `live/status`
  (every claim's status and where it is implemented, the stage counts and the
  current activity) and `log` (what changed). `scripts/live-status.py` writes
  the status document; open pages update without a reload.
- The page reads on the claude.ai host (explicit dark theme on `html` and
  `body`), works at 720 px (the sidebar becomes a top bar below 900 px), and
  explains grey: every not-applicable reason with its count, each a filter.
- Into charts: Google ID token validation (`google-login.scxml`,
  `identityClaims`: OIDC Core 3.1.3.7 item by item, replacing `googleClaims`);
  the choice between redirecting an authorization error and showing the manual
  page (`authorize.scxml`, `protocolError`).
- The registration suite runs once per issuer profile and records the profile
  of each result (it recorded `shared`), which closed 61 gaps.
- The four open decisions: the native loopback port exception is the
  maintainer's accepted deviation (green, its reason on the claim); the CIMD
  Service the drafts recommend is built as `cimd-service.scxml` (POST /cimd
  provisions `<issuer>/cimd/<id>`, valid for a week; GET serves it or 404),
  exempt from the MCP redirect restriction, read by `client-resolve` from the
  store. Its stage is `cimd-service-test.mjs`.
- Filed: tinyactors:tinyactors:16, the native datamodel's `declarations()`.

**Where things stand:** 70 of 71 stages pass (CLI replay skipped). 1,063
claims evidence complete, 0 gaps, 538 not applicable. Of the implemented
claims, 832 are in a chart, 10 in guard functions only, 70 in I/O processors,
136 at the HTTP boundary, 15 deployment duties. The guard and boundary ones
are discovery documents, parameter parsing, headers (CSP, CORS, caching) and
HTML rendering: the HTTP processor's work.
