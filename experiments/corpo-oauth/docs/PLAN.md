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
   contract (`contracts/messages.xsd`) on WebCrypto, so they run in Node's tests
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
10. **The ledger holds the specifications of what is built** (2026-12-01, the
    maintainer delegated the call). Device authorization (RFC 8628), DPoP
    (RFC 9449), mutual TLS (RFC 8705), JWT-secured authorization requests
    (RFC 9101), JWT client authentication and grants (RFC 7523) and
    attestation-based client authentication (the pinned IETF draft) join
    `specs/catalog.xml`; their paragraphs become claims, built and proven like
    the rest. Token exchange (RFC 8693), pushed authorization requests
    (RFC 9126), JARM and OpenID's session and logout specifications stay out:
    nothing here offers them and neither OAuth 2.1 nor MCP requires them. They
    are the next candidates, not gaps.
11. **The verifier becomes a tool** (`verify/`, command `oauth-verify`): one
    package that needs only Node and `@tinyactors/sxml` (sxml compiled to
    WebAssembly: its contracts are XSD, decision 17), with its test
    certificates made in process, exit codes and JUnit output for CI, and
    the polite network and the TLS path check for every target that is not
    declared a test. It is not published until it has verified at least two
    independent providers signed in.
12. **An error at the authorization endpoint goes back to the client after
    the user is signed in** (amended the same day, after the triage). Once the
    client and its redirect URI are known and valid, an error is sent to that
    redirect URI (RFC 6749 4.1.2.1, OAuth 2.1 4.1.2.1), but only after the user
    has authenticated (OAuth 2.1 7.12.2, oauth21-17-b0517: "MUST always
    authenticate the user first ... before redirecting the user"; RFC 9700
    4.11.2), so a client registered by anyone cannot turn the issuer into an
    open redirector with one bad request. The error is held across the
    sign-in. A silent request (`prompt=none`) is answered at once, as it can
    show no page. An unknown client or an invalid redirect URI gets an error
    page and is never redirected. Tests that expected an error before any
    sign-in are changed to sign in first; that is the cost of keeping both
    rules.
13. **A public verifier host.** A second exe.dev VM, `ta-oauth-public`, is
    public: it serves a test provider with an MCP server (fixture sign-in, a
    test tool, no real data), client metadata documents the pilots need, and
    redirect URIs that receive a pilot's authorization codes, so a signed-in
    pilot needs from the maintainer only a sign-in at the third party. The lab
    site stays private on `ta-oauth-lab`.
14. **Every processor message is checked against its contract where it is
    exercised**: the provider's in the I/O contract test, the lab platform's in
    the lab tests (under Node; in the browser the check is off, since it would
    add sxml's 7.7 MB module to the lab page).
15. **One lab staging**: `site/stage-lab.mjs` replaces `scripts/stage-lab.py`
    (whose inline islands cannot hold a chart that contains `</script`); the
    artifact and the VM publish the same build.
16. **Findings about other projects are written down, not filed.** The
    repository is public, so `docs/FINDINGS.md` holds findings about this
    provider and about open-source projects (oidc-provider, oauth4webapi,
    scxmljs's diagram view), each with the specification text and how to
    reproduce it. Findings about other companies' production services (the
    Amp and Claude pilots) stay out of git: in the run's evidence and the
    private site's owner-only page. Filing anything upstream is the
    maintainer's step.
17. **Contracts are XSD** (the maintainer, 2026-12-01). A message crosses a
    processor boundary as JSON; its contract is an XSD 1.1 type over the
    message's `fn:json-to-xml` form (the W3C's lossless XML for JSON), with
    conditional type assignment by key and assertions where a field depends
    on another. Every contract (`contracts/`, `verify/contracts/`) is checked
    with sxml, in process through `@tinyactors/sxml`: one schema language for
    everything here (scenarios, profiles, compatibility, targets and messages)
    and one validator. JSON Schema is no longer written by hand; an outside
    consumer gets it as a projection generated from the XSD, where that is
    exact, or not at all.
18. **The attestation draft's last five** (2026-12-01): the resource server's
    `use_attestation_challenge` (b0096, a MUST), a client instance tracking
    which key each bound artifact belongs to (b0179) and using a separate
    attestation and key per server (b0195) are built; replay detection (b0203)
    is met by two of its recommended options, the jti list and the challenge
    endpoint. The trie it recommends for seen values (b0184) is an accepted
    deviation: a SQLite B-tree index in production and a hash map in the test
    stores give exact lookup and purge by expiry, which a test proves.
19. **RFC 9101 applies where OpenID does not decide** (2026-12-01): only a
    Request Object's own parameters are used, and it must be signed, for
    requests that are not OpenID requests and for clients or deployments that
    require signed objects; other OpenID requests keep OIDC Core 6.3.3's
    merging. RFC 9101 is the later text, but OIDC Core governs OpenID
    requests and its relying parties depend on the merge.

## Order

1. The gateway, extracted from `server.mjs`; the simulated network.
2. The client charts and their claims: browser OAuth client, MCP client, upstream
   login generalized to OpenID and plain OAuth providers.
3. The lab page: scenario XML, the cast, step and run, a message sequence, each
   party's chart with its active states.
4. The remaining optional server features of the OAuth family, each behind a flag.
5. The verifier: counterparty charts, processor and binding schemas, and a
   verdict for any deployed server or client.
6. The ledger for what is built (decision 10), the verifier as a tool (11), the
   public verifier host and signed-in pilots (13).
7. Contracts as XSD (decision 17), before the verifier is a tool (11).
