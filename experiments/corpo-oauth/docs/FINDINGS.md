# Findings

What the verifier (`verify/`) and the test runs found, in this provider and in
open-source projects it was run against. Each finding gives the requirement's
text, what was observed and how to reproduce it. Findings about other
companies' production services are not kept here (docs/PLAN.md, decision 16).

## This provider

Found by the full test runs of 2026-12-01 and by the server verifier; each is
fixed, and a test fails without the fix.

- **An essential `auth_time` asked for through the `claims` parameter was
  ignored** (OIDC Core 5.5.1). `charts/authorize.scxml`: its onexit ran before
  the claims validation. Found by the server verifier, complete profile.
- **Refreshed ID tokens carried the `nonce`** (OIDC Core 12.2, oidc-core-b0715:
  a refreshed ID token SHOULD NOT have a nonce, and the RP MUST NOT require
  one). `charts/token.scxml`. Found by the server verifier.
- **ES256 was advertised but not signed by the production processors.**
  `adapters.mjs` signed RS256 only, so a client registering
  `id_token_signed_response_alg: ES256` got RS256. It now keeps a P-256 key
  beside the RSA keys and refuses an ES256 request for any other key.
- **Contracts lagged the charts**: the `legacy-assertion-audience`
  compatibility behaviour, the `complete` profile and twelve store namespaces
  were missing from `contracts/messages.xml`, so the I/O contract test refused
  real records. The Self-Issued OP's device configuration (`cfg.profile`)
  collided with the provider's profile name; it is now `cfg.person`.
- **A client assertion's audience** (RFC 7523bis; OAuth 2.1 draft 17): the
  token endpoint URL was accepted, as OIDC Core 9 allows. The complete profile
  now accepts only the issuer, with a dated, per-client compatibility override
  for clients that follow OIDC Core 9.

## oidc-provider 9.16.0 (panva)

Run as an independent server: 503 passed, 20 failed. The failures are five
findings about its defaults, judged against OAuth 2.1 and RFC 9700, which it
does not claim strictly:

- POST at the authorization endpoint returns 404 (`enableHttpPostMethods` is
  off by default); OIDC Core 3.1.2.1 requires GET and POST.
- Its development sign-in pages send no frame protection (RFC 9700 4.16).
- A refreshed ID token carries the `nonce` (as this provider did, above).
- Registration accepts an `http` redirect URI and an `http` `jwks_uri`.

Reproduce: `node verify-server-test.mjs` with network access (it installs
oidc-provider into `build/verify-server/independent/`).

## oauth4webapi 3.8.9 (panva)

Run as an independent client: 50 passed, 2 failed.

- **The metadata issuer is compared after URL normalization** (RFC 8414 3.3,
  rfc8414-b0123 and b0124: the issuer MUST be identical to the one the client
  used to build the metadata URL). `processDiscoveryResponse` compares
  `new URL(json.issuer).href`, so metadata whose issuer differs only in the
  host's case was accepted and an authorization request was built from it. Its
  later `iss` check stopped the flow before a code was exchanged.

Reproduce: `node verify-client-test.mjs` (target `client-oauth4webapi`, round
`metadata-issuer-case`).

## scxmljs's diagram view (`<scxml-view>`)

- **Transition labels are drawn over state names and collapse buttons on dense
  charts.** On `charts/token.scxml` and `charts/authorize.scxml` the first
  state name and the first collapse control cannot be clicked: a transition's
  edge label (`span.chip.ev-chip.portal`, e.g. `transaction.expired →
  expired`) intercepts the pointer. Reproduce: open the inspector at
  `#view=chart&chart=token` and click the first `[part~="state-name"]`;
  `inspector-diagram-test.mjs` now clicks the first control a person can reach.
