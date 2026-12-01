# Plan: an OAuth 2.1 lab on statecharts

The maintainer's goal (2026-12-01): a provably correct, simulatable and
visualizable control flow for a complete OAuth 2.1 implementation, linked to the
specifications, that supports special casing of provider–client pairs; then a
lab to play with scenarios: browser tabs as clients, agents as MCP clients, and
upstream providers, so the MCP server is a provider to its clients and a client
of an upstream provider such as Google or GitHub. It is a demonstration of XML
for ad hoc structures and of SCXML statecharts as universal control flow.

## Decisions

1. **Complete means OAuth 2.1 and its companion specifications**: the OAuth 2.1
   drafts, the security BCP (RFC 9700), metadata (RFC 8414, RFC 9728), PKCE,
   registration (RFC 7591, client ID metadata documents), revocation,
   introspection, resource indicators, bearer tokens, JWT access tokens,
   RFC 9207, and the MCP authorization profile, beside the OpenID Connect
   already implemented. OpenID's optional extras (Self-Issued OP, JWE, aggregated
   claims) wait behind the feature flags; they are not on the critical path.
2. **Every optional feature is a flag** in an issuer's profile
   (`authorization-profiles.xml`); `complete` turns them all on.
3. **Both sides are charts.** The client obligations of the specifications are
   implemented as charts too: a browser OAuth client, an MCP client agent, and
   the upstream login the provider performs as a client. A claim addressed to a
   client turns green when the client chart meets it under test.
4. **One gateway, two transports.** The HTTP boundary's routing (which chart a
   request starts or continues, browser binding, flows) lives in a
   transport-independent gateway. Node's HTTP server and the lab's simulated
   network both call it, so the lab runs the code the tests prove.
5. **One engine everywhere.** The lab runs the same charts on tinyactors
   compiled to WebAssembly (`@tinyactors/wasm`, the same API as
   `@tinyactors/node`), with deterministic processors written to the processor
   contract (`contracts/messages.xml`) on WebCrypto, so they run in Node's tests
   and in the browser alike.
6. **Upstream providers are this provider.** A GitHub-like or Google-like
   upstream in the lab is another instance of the same charts under another
   issuer and profile (plain OAuth, or OpenID), so composition is shown, not
   mocked.
7. **Scenarios are XML**: the cast (issuers and their profiles, clients,
   agents, browser tabs), provider–client compatibility overrides, and the
   steps, validated by a schema and replayed deterministically.
8. **Provider–client special cases** stay explicit compatibility profiles
   (`compatibility.xml`, `compatibility-policy.scxml`): selected by a pair, with
   a reason and an expiry, never making the strict claim green; the lab shows
   when one applies.
9. **The charts verify deployments** (the maintainer, 2026-12-01). Some claims
   are implementation defined (TLS 1.2 or later, certificate validation, cache
   headers at the edge) and every claim is a promise a running deployment
   either keeps or breaks. The project also ships *verifier charts*: for each
   role, the counterparty's charts, which drive a real, deployed implementation
   over real I/O and judge what it does against the claims. A server (an
   authorization server, OpenID provider, resource server) is verified by
   client-side charts; a client (an OAuth client, relying party, MCP client) by
   provider-side charts it is pointed at. What is particular to a target (its
   addresses, the features it claims, how a person signs in at its pages, how a
   client under test is told to start a flow) is a *binding*: an I/O processor
   whose messages are specified as schemas in `contracts/`, so a binding for a
   new target is written against the schema and nothing else. The verdict is
   evidence in the ledger's format, per claim: passed, failed, not claimed by
   the target, or not observable from outside (with the reason). The verifier
   is proven by passing this project's own deployment, and by failing
   deliberately broken ones.

## Order

1. The gateway, extracted from `server.mjs`; the simulated network.
2. The client charts and their claims: browser OAuth client, MCP client, upstream
   login generalized to OpenID and plain OAuth providers.
3. The lab page: scenario XML, the cast, step and run, a message sequence, each
   party's chart with its active states.
4. The remaining optional server features of the OAuth family, each behind a flag.
5. The verifier: counterparty charts, processor and binding schemas, and a
   verdict for any deployed server or client.
