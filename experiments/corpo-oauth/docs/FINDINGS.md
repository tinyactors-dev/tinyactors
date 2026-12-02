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

### The site's phase A run, triaged by decision 12

The site's phase A run (`site/verifier/run-target.mjs`: no sign-in, the
polite network, the client Claude's metadata document URL) against this
provider gave 7 failed claims. Reproduced locally against
`startServer({authorizationProfile: 'complete'})` behind a TLS frontend, as
verify-server-test does: the same 7. The control request (a well-formed request
of that client) went on to sign-in, so the provider had fetched the document:
the client and its redirect URI were known and valid. Decision 12 (RFC 6749
4.1.2.1, OAuth 2.1 4.1.2.1: "If the resource owner denies the access request
or if the request fails for reasons other than a missing or invalid redirect
URI, the authorization server informs the client by adding the following
parameters to the query component of the redirect URI"; and "If the request
fails due to a missing, invalid, or mismatching redirect URI, or if the client
identifier is missing or invalid, the authorization server SHOULD inform the
resource owner of the error and MUST NOT automatically redirect the user agent
to the invalid redirect URI") decides each:

| Request | Claims | Observed | Verdict |
|---|---|---|---|
| no `code_challenge` | oauth21-17-b0287, oauth21-17-b0268, rfc7636-b0132 | HTTP 200, a page "Authorization could not continue" with a link to the client | **provider wrong** |
| `code_challenge_method=plain` | oauth21-17-b0288, rfc7636-b0137 | the same page | **provider wrong** |
| `response_type=token` | oauth21-17-b0251 | the same page | **provider wrong** |
| a token request with no parameters | oauth21-17-b0196 | HTTP 400 `invalid_client` | **verifier wrong** |

The "three more" are the second and third claim of the request without
`code_challenge` (b0268, rfc7636-b0132) and the second of the `plain` one
(rfc7636-b0137): one request each, judged against every claim it shows.

- **The provider answered the errors of a known client with an error page.**
  `charts/authorize.scxml` sent an authorization error back by redirect only
  to a silent request (`prompt=none`) or after a sign-in to a client whose
  consent could be reused; every other went to a page that names the
  destination and waits for the user (`authorizationErrorPage`, the gateway's
  `authorization_error` view). Decision 12 (as amended) keeps both rules that
  bear on this: the error goes back to the client (RFC 6749 4.1.2.1, OAuth 2.1
  4.1.2.1), and the user is authenticated before any redirect (OAuth 2.1
  7.12.2, RFC 9700 4.11.2, oauth21-17-b0517: "The authorization server MUST
  always authenticate the user first and, with the exception of the silent
  authentication use case, prompt the user for credentials when needed, before
  redirecting the user"; b0518: "SHOULD only automatically redirect the user
  agent if it trusts the redirect URI"). Fixed: `protocolError`, reached only
  after the client and its redirect URI were validated, redirects a silent
  request's error at once; any other error is held (`pendingError`) while the
  user signs in, with the request's `prompt` and `max_age` set aside (they may
  be what was wrong), and is redirected with `error`, `state` and `iss` at
  `consentPolicy`, before any consent; an error after a sign-in attempt
  (`signInAttempted`) or with a session goes at once. An unknown client or an
  invalid redirect URI still gets an error page (`invalid`, `invalidClient`)
  and is never redirected. The page is gone from the chart and
  `protocol/policy.js` (the gateway still renders the view; nothing sends it).
  Tests that fail without the fix: `scenarios/authentication.xml`, scenario
  `authorization-error-navigation` ("a bad request of a known client is not
  redirected to it before the user is authenticated", "interactive request
  errors reach the client by redirect after the user signed in, with state and
  iss", "invalid mixed silent prompts cannot bypass sign-in before their error
  redirect"). The tests that expected an error before any sign-in now sign in
  first (`signInFirst` in `testing/authorization-navigation.mjs`, which also
  asserts that nothing was redirected to the client before the sign-in) and
  check the same error, `state` and `iss` after it. The reasons of b0517 and
  b0518 are rewritten in `work/verifier-tool-assess.sh`.
- **The verifier's judgement of these errors** now follows the same rule
  (`verify/pilot/charts/pilot-common.js`, `judgeErrorResponse`,
  `judgeAuthenticateFirst`; `verify/charts/server-authorization.scxml`,
  `errorDirectJudged`): an error redirect after the sign-in passes; an error
  page for a known client fails; a redirect to the client before any sign-in
  fails oauth21-17-b0517; in phase A, with no sign-in, the error claims are
  `needs-sign-in`. Against this provider the phase A run now has no failure.
  The same check finds that oidc-provider 9 (below) redirects an erroneous
  request (`code_challenge_method=plain`) to the client before any sign-in
  (HTTP 303 with `error=invalid_request`): oauth21-17-b0517 fails there, as
  `verify-server-test.mjs` now expects.
- **The verifier required 401 for `invalid_client`.** OAuth 2.1 3.2.4 (RFC
  6749 5.2): "invalid_client: Client authentication failed ... The
  authorization server MAY return an HTTP 401 (Unauthorized) status code ...
  If the client attempted to authenticate via the Authorization request header
  field, the authorization server MUST respond with an HTTP 401". The empty
  request carried no Authorization header, so 400 is right.
  `verify/pilot/charts/pilot-endpoints.scxml` (`judgeTokenErrors`) now accepts
  `invalid_client` with 400 or 401.
- **The verifier judged the error form without knowing the client.** When a
  target cannot fetch the client's metadata document, the client is unknown,
  and an error page is the right answer to every request of it.
  `verify/pilot/charts/pilot-common.js` now reads the control request:
  refused in place (or unanswered), the client is unknown, and the PKCE and
  response type claims are `not-observable` with that reason
  (`clientKnown`, `clientUnknownVerdict`); with a known client an error page
  fails them outright, no longer marked debatable (decision 12 settles the
  reading). Shown by a run with a client whose document cannot be fetched
  (`https://client.invalid/...`): those claims come out not observable.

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
