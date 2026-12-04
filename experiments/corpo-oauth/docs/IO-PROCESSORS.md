# Processor contract for embedders

The public composition points are exported by `provider.mjs`. The protocol is the SCXML in `charts/`, with pure guards and claim construction in `protocol/policy.js`. The host schedules actors and timers. Processors perform external operations; they do not decide whether a client, identity, grant or token is authorized.

`contracts/messages.xsd` is authoritative for exact event names, fields and replies: an XSD 1.1 type per message, over the message's `fn:json-to-xml` form (`docs/CONTRACTS.md` says how to read and write one). There is no JSON Schema projection. Implement the complete request/reply inventory for the selected profile, including maintenance and optional authentication when enabled; implementing only the four obvious storage operations is insufficient.

## Required guarantees

| Processor | Operations | Required behavior |
| --- | --- | --- |
| `urn:corpo:clock` | `now` | Trusted integer Unix seconds. Sample when handling the request, rather than returning a cached request-start value. Keep the runtime's monotonic scheduling clock separate from wall-clock validity. Never accept browser-supplied time as trusted. |
| `urn:corpo:crypto` | entropy, hash, JWT signing/verification, OIDC hashes, Request Object verification, key status/maintenance, key selection and public key sets (`select-key`, `public-key-set`), image signatures (`image-check`), client secret length (`secret-strength`) | CSPRNG output is 32 independent bytes per requested random value, canonically base64url encoded. Hash the full, unchanged opaque string. Enforce configured key purpose and algorithm, RSA size, JOSE encoding and signature verification. An unverified decode is never an authentication result. Keep private material out of replies, public JWKS and logs. |
| `urn:corpo:store` | get, insert, put, CAS, budget collection, list, client-family revocation | Durable namespace/key isolation. A get returns value and version from one snapshot. Insert has one winner. CAS atomically compares the exact supplied version and writes the new value with an incremented version; return false on conflict. Acknowledge only after commit. Apply list/revocation selectors precisely and preserve owner/issuer isolation. |
| `urn:corpo:http` | fetch, document/Request Object retrieval, forgetting a refused client metadata document (`http.document.forget`, so the next request fetches it again), parsing URIs into their components (`http.uris`, RFC 3986; charts never parse a URI), response, flow expiry | HTTPS with certificate and hostname verification for external requests. Bound body sizes, redirects, DNS resolution, time and concurrency. Do not resolve private destinations or leak credential references to arbitrary URLs. Emit each correlated HTTP response once; discard late responses after client disconnect/timeout. Render views with contextual escaping and no credential/referrer leakage. |
| `urn:corpo:audit` | acknowledged compatibility events | Answer `compatibility.applied.ok` only after the configured sink has accepted the event. The compatibility lifecycle fails closed on missing acknowledgement. Choose and document whether acceptance also means durable persistence. |
| `urn:corpo:authentication` (optional) | start/complete trusted authentication | Authenticate a real subject and attest issuer, stable subject, actual authentication time and genuine reauthentication. Never derive that attestation from arbitrary callback parameters or replace a missing authentication time with current time. |

The supplied Node processors use real cryptography, SQLite CAS and verified document retrieval. Prefer `createNodeProcessors` for service use: it requires durable storage/keys, uses real wall-clock time, forces `record:false` and cannot enable fixture Google authentication. Constructing raw `Adapters` directly requires explicitly supplying production time and disabling transcript recording. `testing/` contains deterministic stand-ins only: fixed keys, seeded entropy, logical time, in-memory CAS and explicit HTTP fixtures. Those fixtures are public test material and are not service processors.

## Asynchronous delivery and cancellation

A processor receives a request and may reply later. It may fail, return no reply, or complete after its actor has terminated. Preserve the original session, send ID, processor type and correlation; use the host's reply API rather than constructing an unrelated application event. Reply at most once. Never guess a target actor from an HTTP parameter.

The Node adapter interface is `perform(type, event, data, session, {signal})`. The fifth argument is optional for older adapters. A result is `[replyEvent, replyData]`; `null` means no reply. Rejecting signals an operation failure, not an absent record. Do not translate storage failure into `{found:false}`, entropy failure into a weak fallback, or signature failure into an unverified identity.

`idle()` drains runnable mailbox work and immediately ready completions. It does not promise that remote work has completed. Use `settle({timeoutMs:15000})` when a bounded integration operation must finish. Production hosts use real timers: `new EmbeddedHost(processors,{realClock:true})`. Simulated clocks are for deterministic tests.

`stop(session)` is idempotent, cancels invoked children and makes late replies inert. Cancellation is best effort at the processor boundary. A network or storage operation already committed cannot be rolled back by exiting a chart. Processors must have independent finite time/resource bounds and should honor `signal`; charts must remain safe if a reply is lost. Shutdown detaches outstanding work instead of waiting forever for a broken promise.

A consumed code or rotated refresh token is not rolled back when signing or delivery later fails. The safe recovery is reauthorization. Do not retry a non-idempotent mutation by inventing a new correlation after an ambiguous failure. Preserve the documented CAS/insert outcome and reconcile state first.

## Trusted authentication provider

Set `cfg.authenticationProcessor='urn:corpo:authentication'` to use the optional provider, with `cfg.authenticationIssuer` for the expected attesting issuer. The authentication child owns its unpredictable state and the parent owns the browser/flow binding and total interaction deadline.

At the complete Node HTTP service boundary, pass the implementation object as `startServer({authenticationProcessorImpl:{start,complete},authenticationIssuer,...})`. The server constructs the chart configuration and callback URL. At the lower-level processor boundary, pass the same implementation as `new Adapters({authenticationProcessor:{start,complete},...})` or `createNodeProcessors({authenticationProcessor:{start,complete},...})`, and configure the chart's `cfg.authenticationProcessor` URI separately. These implementation objects are trusted host configuration, never DCR metadata or incoming request parameters.

`authentication.start` receives state, request/flow/browser binding, prompt, optional maxAge, requireAuthTime, issuer, optional UI locales/login hint, and callbackUri. It returns either `{state,redirect_uri}`, a direct trusted completion `{state,ok:true,issuer,subject,auth_time,reauthenticated}`, or a failure `{state,ok:false,error}`. Silent authentication must return the appropriate failure when it would need UI. The HTTP service should return the redirect promptly; a native interaction may complete asynchronously within its host/authorize interaction budget. Do not keep an HTTP request open for a human interaction behind a shorter gateway timeout.

`authentication.complete` receives `{state,callback}` and returns the trusted completed attestation. Redirected integrations use the configured `/login/authentication/callback` route. The chart checks exact issuer, subject, state, browser binding and current freshness. `prompt=login` and zero-age authentication additionally require `reauthenticated:true` with an authentication time no earlier than the interaction's required freshness point. Returning the same old session with a new timestamp is invalid.

The Google-only adapter remains available when this processor is not configured. Its upstream provider controls which authentication-time and fresh-login guarantees can be attested. Unsupported freshness must fail closed; it must not be advertised as fabricated successful reauthentication. Supply the trusted authentication processor when those Dynamic-profile semantics are required.

## Processor replacement and crypto agility

The current algorithm policy is RS256. A `keyRef` or credential reference is an allowlisted capability, not an instruction to read an arbitrary path or accept the JWT's `alg` as policy.

To change algorithms, make one coordinated release: update the explicit profile/processor allowlists, crypto implementation, message contracts, registration/discovery metadata and key publication together. Add vectors proving the intended algorithm succeeds and attacker-selected, wrong-key, cross-purpose and retired algorithms fail. Keep old verification keys for the longest valid token plus documented clock skew; issue only with the new active signing key, then retire old verification material after the overlap. Rebuild projections and run the complete acceptance pass before changing the advertised policy. Replacing a processor does not by itself enable arbitrary algorithm negotiation.

Store and key backups must be mutually consistent. Restoring old token-family state can resurrect revoked credentials; restoring a missing key can invalidate legitimate tokens. Protect files, backups, secrets and audit sinks with the same issuer/tenant access boundary as the running service.

## Normative service preconditions

These are requirements on a conforming service integration, not a demand for live-provider certification of the charts. Library conformance is evaluated under these explicit processor/host contracts:

- The incoming HTTPS edge MUST use TLS 1.2 or newer with a valid certificate for the fixed public issuer. It MUST protect tokens, codes, client credentials and browser bindings in transit.
- Every outgoing HTTPS processor MUST validate the certificate chain and hostname. An `https:` URL or a successful mock response does not replace this implementation requirement.
- The proxy/backend hop MUST be private and authenticated to the intended service boundary, with sanitized forwarded metadata. Enforce proxy identity through an authenticated channel or strict same-host/container isolation excluding untrusted callers; do not expose the plain backend listener to an untrusted network.
- The configured public HTTPS issuer MUST remain fixed and MUST NOT be replaced by endpoint data, arbitrary Host headers, forwarded addresses or callback parameters.
- The store/key/credential/audit implementations MUST enforce issuer/owner isolation, restrictive permissions and equivalent backup protection. Recovery MUST preserve revocation, consumption, versions and key overlap. Tests with stand-ins do not supply those operator controls.

A service that violates these preconditions is outside the reviewed implementation contract. The included adapters and acceptance tests show concrete realizations of applicable mechanics; operators remain responsible for binding them to the actual service boundary.
