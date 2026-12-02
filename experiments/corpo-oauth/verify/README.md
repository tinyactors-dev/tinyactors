# oauth-verify

Point it at your own deployment of an OAuth 2.1 authorization server, OpenID
provider or protected resource (or at a client: an OAuth client, relying party,
MCP client or native app), and it tells you, claim by claim, whether the
deployment behaves as the specifications require. Each claim is a paragraph of
a specification (OAuth 2.1, RFC 9700, RFC 8414, RFC 9728, RFC 7636, RFC 7591,
RFC 7009, RFC 7662, RFC 9207, OpenID Connect Core and Discovery, the MCP
authorization profile, Client ID Metadata Documents, and the extensions in
`charts/`), and each verdict is one of:

- **passed**: what the deployment did meets the claim;
- **failed**, with the observation that failed it;
- **not-claimed**: the descriptor does not claim the feature the claim is about;
- **not-observable**, with the reason: it cannot be seen from outside (storage
  atomicity, say), or this run could not see it (no sign-in, an intercepted
  TLS path).

The verifier is a set of SCXML statecharts (`charts/`) that play the
counterparty: a server is checked by client-side charts, a client by
provider-side charts. They run on [tinyactors](https://www.npmjs.com/package/@tinyactors/node)
and reach the target only through real I/O (HTTPS, TLS handshakes, HTTPS
listeners for a client's redirects). Nothing in them knows the target's code:
what is particular to a target is its **descriptor** and its **bindings**.

The report never claims more than it ran: claims of the target's roles that no
chart judged are listed as unchecked.

## Safety: read this first

- **Run it against a test tenant, a staging deployment or your own instance,
  never against someone else's production service and never against real
  users' data.** Use test accounts and test clients only.
- **The run makes deliberately bad requests**: reused authorization codes,
  wrong PKCE verifiers, redirect URIs that are not registered, tokens in query
  strings, TLS 1.0 handshakes, unknown clients, malformed registrations. It
  registers clients when the target offers dynamic registration, and signs in
  and consents with the test account the bindings use. A web application
  firewall or abuse detection may notice; tell whoever runs the deployment.
- **Budgets.** Unless the descriptor says `<v:conduct kind="test"/>`, the
  target is treated as someone else's service: every request goes through the
  polite network, which sends a generic User-Agent
  (`oauth-conformance-verifier-pilot/0.1 ...`), at most one request a second to
  each host, at most 200 requests to each host (`budget`, per host with
  `<v:host name budget>`), only to the target's own hosts (its issuer,
  resources, addresses, the endpoints its metadata names, and the hosts the
  conduct lists), and stops the whole run when a host answers 429, a 503 with
  `Retry-After`, or a page asking automated clients to stop. Probes that would
  make the target fetch a private address (SSRF checks) are not sent unless
  `ssrf-probes="true"`. Every exchange is logged (method, URL with codes and
  tokens redacted, status, time) to `build/verify/<name>.network.jsonl` in the
  report directory, and every reply is recorded for `--replay`.
- **The TLS path check.** Before judging transport (TLS versions, ciphers,
  certificate), a production run checks whether the certificate it is shown
  chains to one of Node's built-in public roots. When it does not (a
  TLS-intercepting proxy between you and the target, or a private CA), the
  transport claims are judged not-observable (`server-path`) rather than judged
  on the wrong TLS stack. Give `--ca` for a private CA so requests work; the
  transport claims of such a deployment are judged only with
  `<v:conduct kind="test"/>`.
- Declare `kind="test"` only for a deployment you run for verification: then
  the verifier sends every probe, at full speed, with no budget.

## Requirements and install

Node.js 24. Nothing else at run time: the XML documents (descriptors,
contracts, charts) are read with [`@tinyactors/sxml`](https://www.npmjs.com/package/@tinyactors/sxml)
(sxml compiled to WebAssembly, in process), the charts run on
`@tinyactors/node`, and the test certificates the client verifier serves are
made in process (`certificates.mjs`). No openssl, no sxml binary, no Python.

The package is not published (docs/PLAN.md, decision 11: not before it has
verified two independent providers signed in). From a checkout:

```sh
npm install            # in the project directory, for @tinyactors/node and @tinyactors/sxml
npx ./verify --help    # or: node verify/cli.mjs --help
```

## Command line

```
oauth-verify <target.xml> [options]
oauth-verify init <issuer-url> [--out FILE] [--ca FILE] [--connect A=B]
```

| Option | What it does |
|---|---|
| `--report DIR` | where to write `evidence/verify-<name>.xml` (the verdicts, in the project's evidence format) and `build/verify/<name>.html` (a readable report), the network log and the recording; default `./oauth-verify-report` |
| `--junit FILE` | also write the verdicts as JUnit XML: one test case per claim, failed claims as failures, not-claimed and not-observable as skipped (with the reason), contract violations as errors |
| `--replay FILE` | judge a recorded production run again (`DIR/build/verify/<name>.recording.json`), sending nothing: for a judgement changed after a run |
| `--json` | print the report as one JSON object on stdout |
| `--ca FILE` | a PEM trust anchor for the target's certificates (repeatable) |
| `--connect A=B` | dial `host:port` B for `host:port` A, keeping the URL, the Host header and the TLS server name (like curl's `--connect-to`) |
| `--charts A,B` | run only these charts of the plan |

**Exit codes**: `0` no claim failed; `1` a claim failed; `2` a contract
violation (a processor or binding sent or answered a message outside its
contract) or the run could not complete (a descriptor that is not valid, a
binding that does not load, a run the target stopped, a chart that did not
finish). In CI, treat 1 as a finding and 2 as a broken setup.

`init <issuer-url>` writes a descriptor from the issuer's discovery metadata
(RFC 8414 and OpenID Connect Discovery; given a protected resource's URL, its
RFC 9728 metadata first), declaring only what it advertises, with
`<v:conduct kind="production">` and the hosts its endpoints name. It refuses an
issuer that is not https, or metadata whose `issuer` is not the URL it was
fetched for. Add test credentials and bindings to it before a run that signs in.

## The target descriptor

A descriptor (`schemas/target.xsd`; examples in `targets/`) says what the
target is and how to reach it:

```xml
<v:target xmlns:v="urn:corpo:verify" name="my-staging" version="1">
  <v:description>Our staging authorization server</v:description>
  <v:role>authorization-server</v:role>
  <v:role>resource-server</v:role>
  <v:issuer>https://auth.staging.example</v:issuer>
  <v:resource>https://api.staging.example/mcp</v:resource>
  <v:profile>OAuth 2.1 with MCP</v:profile>
  <v:features>
    <v:feature name="authorization-server-metadata"/>
    <v:feature name="authorization-code"/>
    <v:feature name="pkce"/>
    <v:feature name="refresh-tokens"/>
  </v:features>
  <v:scope purpose="resource">mcp:read</v:scope>
  <v:credentials>
    <v:account login="verifier-test@staging.example" password="..."/>
    <v:client purpose="public" id="verifier-public" auth-method="none" redirect-uri="https://verifier.test/callback"/>
  </v:credentials>
  <v:trust ca-file="staging-ca.pem"/>
  <v:conduct kind="production" budget="200" interval-ms="1000"/>
  <v:bindings>
    <v:binding name="sign-in" module="./my-sign-in.mjs"/>
  </v:bindings>
</v:target>
```

- **role**: `authorization-server`, `openid-provider`, `resource-server` (a
  server: the server charts) or `oauth-client`, `relying-party`, `mcp-client`,
  `native-application` (a client: the client charts). One kind per descriptor.
- **issuer**, **resource**, **address** (by purpose): where the target is.
  `<v:address purpose="redirect-uri">` is the redirect URI the verifier
  registers its clients with (dynamic registration): give one a person's
  browser can come back to when a person signs in (manual sign-in); a sign-in
  binding may name one instead (its `redirectURI`). Without either, clients are
  registered with `https://verifier.example/callback`, a host that does not
  exist, which only a binding that never follows the redirect can use (this
  project's tests).
- **features**: what the target claims, in the verifier's vocabulary (the names
  in `targets/corpo-complete.xml`, the most complete example). A chart whose
  feature is absent judges its claims not-claimed: claim only what you mean.
- **scope** (by purpose: `resource`, `openid`, `refresh`): scope values the
  verifier may request.
- **credentials**: test accounts and pre-registered test clients (by purpose).
- **trust**: PEM trust anchors, relative to the descriptor.
- **conduct**: `test` or `production` (the default), as above.
- **bindings**: a module, relative to the descriptor, for each binding.

## Bindings

A binding is what the verifier needs to drive the target and cannot know in
general: how a person signs in at its pages, how a test client is registered
where there is no dynamic registration, how a client under test is told to
start a flow. Each is an I/O processor whose messages are specified in
`contracts/processors.xsd`, as XSD 1.1 types over the JSON message's XML form
(`docs/CONTRACTS.md` in the project); write a binding against those messages
and nothing else. Every message a binding
answers is checked against its contract, and one outside it is a contract
violation (exit code 2).

A binding module exports `createBinding`. For a server target the runner calls
`createBinding(name, {target, network})`, where `network.request(spec)` is the
only way to reach the target (it is the polite network for a production target);
for a client target `createBinding({role, target, listeners, pki, options})`.
It returns an object with `perform(event, data, context)` returning
`[replyEvent, replyData]`, `context.deliver(event, data)` for events, and an
optional `close()`.

| Binding | Requests | Replies | What it does |
|---|---|---|---|
| `sign-in` | `sign-in.authorize {url, consent: approve\|deny, account?, label?}` | `sign-in.navigated {url, method: GET\|POST\|MESSAGE, form?, pages}`, `sign-in.failed {reason, url?, status?}` | a user agent at the target's pages: opens the authorization request, signs in as the test account, approves or denies at consent, and returns the navigation that leaves the target (without following it), with the target's pages on the way (status, cookies, security headers) |
| `provisioning` | `provisioning.client {purpose, metadata}`, `provisioning.permit`, `provisioning.software-statement` | `provisioning.provisioned {client_id, token_endpoint_auth_method, client_secret?, redirect_uris?, ...}`, `provisioning.permitted`, `provisioning.software-statement.ok`, `provisioning.refused` | a test client the target registers out of band (an admin API, a console), and permissions such as an introspection caller |
| `client-driver` | `client-driver.command {action: start-flow\|refresh\|call-resource\|log-out\|..., ...}` | `client-driver.reported {action, ok, report}` | tells a client under test to act; the client verifier's charts are its authorization server and resource, served on HTTPS listeners |
| `manual-sign-in` | `manual-sign-in.device`, `.browser`, `.ask` | `.shown`, `.returned`, `.answered`, `.failed`; event `.outcome` | a person signs in on their own device and reports back (the pilot's phase B, `pilot/PHASES.md`); `bindings/pilot-manual-sign-in.mjs` is a terminal implementation |

The bindings in `bindings/` are examples: `server-corpo.mjs` (sign-in and
provisioning for this project's provider), `server-oidc-provider.mjs`
(oidc-provider's development pages), `client-oauth4webapi.mjs` and
`client-lab.mjs` (client drivers).

## A worked example: a local provider

This project's provider, behind TLS with a private CA (as
`verify-tool-test.mjs` runs it):

```sh
# Start the provider at https://localhost:9443 behind a TLS frontend, with ca.pem its CA
# (verify-tool-test.mjs does this with server.mjs and verify/testing/verify-server-deployments.mjs).

node verify/cli.mjs init https://localhost:9443 --out local.xml --ca ca.pem
# local.xml: authorization-server at https://localhost:9443; features authorization-server-metadata ...

node verify/cli.mjs local.xml --ca ca.pem --report report --junit junit.xml --charts server-transport,server-discovery
# localhost: {"passed":43,"not-claimed":29,"not-observable":26}, ... report in report
echo $?   # 0
```

The descriptor is `production` (init's default), so the run is polite and
checks the path first; the private CA is not a public root, so `server-transport`
becomes `server-path` and the transport claims are not observable. Change the
conduct to `<v:conduct kind="test"/>`, add `<v:binding name="sign-in"
module="bindings/server-corpo.mjs"/>` (with a provisioning binding for
introspection), and the whole plan runs, signing in, as `targets/corpo-strict.xml`
does in `verify-server-test.mjs`.

## What it checks

The server plan (`run.mjs`, `PLANS.server`): transport (TLS versions, ciphers,
certificate validation, no cleartext), discovery and metadata, registration,
the authorization endpoint (PKCE, redirect URI matching, error responses, iss),
the token endpoint (codes, reuse, client authentication, cache headers),
the resource server's challenges, introspection, refresh and rotation,
revocation, OpenID's ID token, UserInfo and request objects, then each
optional feature the descriptor claims (CIMD, client credentials, implicit and
hybrid, claims, encryption, pairwise subjects, client configuration, software
statements, signed metadata, WebFinger, JWT client authentication, DPoP,
ES256, the device grant, ...). The client plan (`run-client.mjs`) runs one
chart per client role. Each chart state links the claims it judges
(`<h:aside class="specification-links">`); `work/*-verify-coverage.xml` in the
project lists, for every claim of a role, which chart and state checks it or why
none can.

## Files

`cli.mjs` (the command), `run.mjs` and `run-client.mjs` (the runners),
`init.mjs`, `junit.mjs`, `documents.mjs` (descriptors and chart claims, with
sxml), `contract.mjs` (the contracts), `probes.mjs` and `client-probes.mjs`
(http, tls, crypto, clock, listener), `certificates.mjs` (test certificates),
`pilot/network.mjs` (the polite network and replay), `charts/`, `contracts/`,
`schemas/`, `targets/` (examples), `bindings/` (examples).
