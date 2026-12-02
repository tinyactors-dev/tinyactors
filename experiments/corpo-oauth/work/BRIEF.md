# Building every unbuilt claim: the brief every workstream follows

The project (this directory, `experiments/corpo-oauth`, inside the tinyactors
repository) is an OAuth 2.1 / OpenID provider and its clients written as SCXML
statecharts that run on tinyactors. Every normative paragraph of the
specifications is a claim in `claims/registry.xml`; `claims/assessments.xml`
says how each is met. The goal is 100%: every claim built and proven. The end
goal is in `docs/PLAN.md` (read its decisions first); `ASSESSMENT.md` says how
the project works.

## What "built" means

A claim turns green only when:

1. its behaviour is in a chart (`charts/*.scxml`), a guard the charts call
   (`protocol/policy.js`), an I/O processor, or the HTTP boundary
   (`gateway.mjs`) — preferably a chart's states and transitions; and
2. a test exercises that behaviour and records passing evidence for named
   scenario cases at the current fingerprint; and
3. its assessment links the implementation and those cases.

Never mark a claim green without the behaviour and a test that would fail if
the behaviour were removed. Do not weaken, skip or delete an existing test or
check. If a claim cannot be built, say exactly why in your report; do not
fake it.

## Decisions already made (do not reopen)

- **Everything is built.** Optional features of a specification are built
  behind feature flags: `<p:feature>` in `authorization-profiles.xml`
  (`schemas/profiles.xsd` lists the names; add yours there), compiled by
  `node compile-profiles.mjs` into `cfg.features.optional`, checked in charts
  and `policy.js` with `offers(cfg, feature)`. The `complete` profile turns
  every feature on; `oauth21` and `oidc-dynamic` keep their current
  behaviour. Where a feature is optional, test both: on in `complete`, off
  (refused or not advertised, as the specification says) in a strict profile.
- **Both sides are charts.** Client-side claims (a client, a relying party, an
  MCP client, a native app, a resource client) are built as client charts
  that run in the lab's simulated world (`lab/world.mjs`), e.g.
  `charts/oauth-client.scxml`. A claim about another party (a native app's
  platform, a browser, an end user's agent) is built by simulating that party
  in the lab and proving the protocol's requirement holds there.
- **Upstream providers are this provider** (another issuer in the lab).
- **Specification links:** put `<h:aside class="specification-links">` with the
  spec section at the STATE level of the chart that implements a claim (not
  inside a transition: that produces compile warnings).
- **The loopback port exception stays** an accepted deviation.
- **Scenarios are XML** (`scenarios/*.xml`, validated with `schemas/features.xsd`).

## How to prove a claim (the pattern)

Provider side — copy `client-credentials-test.mjs` with
`scenarios/client-credentials.xml`: an XML scenario file declares cases, each
with the checks it asserts; the test runs the charts on deterministic
processors (`testing/deterministic-adapters.mjs`, `testing/scenario-config.mjs`;
`config(undefined, undefined, 'complete')` for the complete profile), asserts
every check, refuses an undeclared or undischarged check, and writes
`evidence/<name>.xml` with the fingerprint from `python3 fingerprint.py`,
`profile="complete"` and `engine="tinyactors-embedded"` per case.

Client side — copy `lab-client-test.mjs` (and `scenarios/lab-client.xml`):
build a `World` (`lab/world.mjs`), providers and clients, drive browsers or
agents, assert, write evidence the same way.

Run a test with `node <name>-test.mjs`. Compile check of all charts:
`.tools/tinyactors graph -f json charts/*.scxml >/dev/null` (or the test).
After changing `contracts/messages.xsd` run `node compile-contracts.mjs`
(it compiles the contracts; `docs/CONTRACTS.md` says how to write one);
after `policy.js` run `node compile-xstate.mjs`; after profiles
`node compile-profiles.mjs`.

## Shared files: rules for working beside three other agents

Four agents work in this directory at the same time, each owning a set of
claims. Some files are shared.

- **Never edit** `claims/assessments.xml`, `test-stages.json` or
  `evidence-producers.json`. Instead write, in `work/`:
  - `work/<stream>-assess.sh`: one `python3 scripts/assess.py ...` command per
    group of claims (`--claims ID... --reason "..." --impl HREF... --tests
    scenarios/x.xml#case... --applicability WHO`; `--profiles complete`
    default). Read `scripts/assess.py` for the arguments. The reason says, in
    a sentence or two, how the claim is met.
  - `work/<stream>-stages.json`: `{"stages": [["Stage name", "x-test.mjs"]],
    "producers": {"x.xml": "Stage name"}}` for each new test.
  The coordinator merges these.
- **Charts you own** (listed in your prompt) you may change freely. A chart you
  do not own, and the shared files `protocol/policy.js`, `gateway.mjs`,
  `contracts/messages.xsd`, `authorization-profiles.xml`,
  `schemas/profiles.xsd`, `testing/*`, `lab/*`, `adapters.mjs`: make small,
  additive edits with the Edit tool (it fails if the file changed since you
  read it: re-read and retry), never rewrite them whole, and keep existing
  behaviour.
- Name new files after your stream or feature, so they do not collide.
- Do not commit; do not run `git` commands that change anything.
- Before you finish, run your own tests and the existing tests that cover the
  charts and shared files you changed (find them in `test-stages.json`), and
  make sure they pass. Another agent's half-done edit can break a test
  transiently; if a failure is in code you did not touch, note it and move on.

## Your report (your final message)

- claims built, by group, with the test and cases proving them;
- claims not built, each with the reason;
- shared files you changed and how;
- anything the coordinator must do (a compile step, a merge note).
