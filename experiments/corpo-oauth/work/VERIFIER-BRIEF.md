# The verifier: charts that check a deployed implementation

Read `docs/PLAN.md` decision 9 first, then `work/BRIEF.md` (its rules on shared
files, no commits and reports hold here too), `docs/IO-PROCESSORS.md`,
`contracts/messages.xml` (how processor messages are specified today) and
`ASSESSMENT.md`.

## The goal

Point the verifier at an actual deployed and running implementation, a server
or a client, and it says, claim by claim, whether that implementation behaves
as the specifications require. The verifier is a set of SCXML charts that play
the counterparty (a server is checked by client-side charts; a client by
provider-side charts), running on tinyactors, talking to the target through I/O
processors over real I/O: HTTPS, TLS handshakes, DNS, a browser-like user
agent. Nothing in it may import this project's provider code to judge a
target: the target is a black box reached only through the network and its
binding.

Implementation-defined requirements (TLS 1.2 or later, certificate validation,
no cleartext endpoints, `Cache-Control: no-store`, HSTS where the spec asks,
cookie flags, redirect handling, rate limits where observable) are checked the
same way: a chart drives a probe processor (for example a `tls` processor that
attempts handshakes at given protocol versions and reports what the server
accepted and which certificate it presented) and judges the replies.

## Its parts

- `verify/charts/*.scxml`: the verifier charts. One chart per claim group or
  flow, each state carrying `<h:aside class="specification-links">` to the claim
  IDs it checks (state level). A chart ends in a verdict per claim: `passed`,
  `failed` (with the observation that failed it), `not-claimed` (the target's
  descriptor does not claim the feature), or `not-observable` (the requirement
  cannot be seen from outside, such as storage atomicity; say why).
- `verify/contracts/processors.xml`: every processor the verifier uses, its
  messages and their schemas, in the style of `contracts/messages.xml`
  (generated JSON Schema allowed). Two kinds, kept apart:
  - **probes**, generic and shipped with the verifier: `http` (a request and
    its full response, no automatic redirects, TLS details), `tls` (handshake
    at a protocol version and cipher set, certificate chain, validation result),
    `clock`, `crypto` (verify a JWS/JWE with a JWK set, compute PKCE and
    thumbprints), `listener` (for client verification: an HTTPS endpoint the
    verifier serves, delivering each request to the chart and sending the
    chart's response);
  - **bindings**, particular to a target, specified by schema only: `sign-in`
    (complete an end user's login and consent at the target's pages, given the
    page the user agent landed on; returns the next navigation), `client-driver`
    (tell a client under test to start a flow, refresh, call a resource, log out;
    returns what the client reports), `provisioning` (register a test client or
    test account when the target has no dynamic registration).
- `verify/targets/*.xml` and `verify/schemas/target.xsd`: the target
  descriptor: role (authorization-server, openid-provider, resource-server,
  oauth-client, relying-party, mcp-client), base addresses, the features and
  profile it claims, test credentials or how to obtain them, which bindings it
  uses.
- `verify/run.mjs`: `node verify/run.mjs verify/targets/x.xml` runs the charts
  for the target's role on `@tinyactors/node`, with the real probe processors
  and the target's bindings, and writes `evidence/verify-<target>.xml` in the
  ledger's evidence format plus a readable summary (`build/verify/<target>.html`
  or XML transformed). Claims not checked by any verifier chart are listed as
  such: the report never claims more than it ran.

## How it is proven

1. **This project's own deployment passes**: start `server.mjs` behind real TLS
   (a test CA, `openssl` as `metadata-network-test.mjs` does) in its strict and
   complete profiles, and run the verifier against it as a black box through
   its bindings (the `sign-in` binding for our pages fills our login form; the
   `client-driver` binding for our client charts drives the lab client). Every
   claim the verifier checks must pass, or the report names a real bug in our
   implementation (then report it; do not hide it).
2. **Broken deployments fail**: a set of mutants (a TLS terminator that accepts
   TLS 1.0, a token endpoint without `no-store`, a server that accepts a reused
   code, a redirect URI matched by prefix, a client that skips `state` or PKCE,
   a client that sends the token in the query, ...) each run through the
   verifier, and the claims they break must come out `failed`, the others
   unaffected. A mutant is a small proxy or configuration around the real
   server or client, not a fork of it.
3. **An independent implementation**: the client verifier is also run against
   a client written with `oauth4webapi` (already a dependency), and the server
   verifier against whatever independent server is installable from npm offline
   (`oidc-provider` if it installs; if not, say so).

Tests: `verify-server-test.mjs` / `verify-client-test.mjs` running 1 to 3, writing
evidence with scenario cases in `scenarios/verify-*.xml` as the other tests
do. Assessments: the verifier does not make a claim green by itself (the claim
is about the provider and is proven by its own tests); record in
`work/<stream>-assess.sh` only claims that are implementation-defined and were
not built before (`implemented-in="deployment"`, e.g. TLS 1.2+): those become
green through the verifier's check of our TLS deployment. Also write
`work/<stream>-verify-coverage.xml`: for every claim of your role, which
verifier chart and state checks it, or why none can (not observable from
outside, or not built yet).

## Scope and order

Aim for coverage of every externally observable claim of the role. Work in
this order, keeping the tests green at each step: the processors and their
schemas and the target descriptor; the runner and the evidence; TLS and
transport; then the flows (discovery and metadata, authorization code with
PKCE, token, refresh, revocation, introspection, registration, the resource
server's challenges, OpenID's ID token and UserInfo, then each optional
feature the target claims); then mutants and the independent implementation.

Put verifier files under `verify/` and name tests and scenarios after your
stream. Use node 24 through `mise exec --`. Do not edit `charts/` (the
implementation) except to fix a bug the verifier found, and say so in your
report.
