# Deploying and embedding the provider

Use the canonical charts with the documented processors, or use the included Node service. Protocol decisions live in the charts; the processor and host contracts are the conditions under which their decisions are correct. [IO-PROCESSORS.md](IO-PROCESSORS.md) defines those conditions.

## Selected profiles

| Capability | `oauth21` | `oidc-dynamic` |
| --- | --- | --- |
| Issuer | OAuth-only, default | Separate OpenID issuer |
| Downstream scopes | `mcp:read` | `openid`, `mcp:read`, `offline_access` |
| Authorization response types | `code` | `code`, `id_token`, `id_token token` |
| S256 PKCE | Required for code flow | Required for code flow |
| Token endpoint grants | Code and rotating refresh | Code and rotating refresh |
| Client authentication | Public `none`, Basic, POST | Public `none`, Basic, POST |
| ID tokens / UserInfo | Not exposed | RS256 ID tokens / UTF-8 JSON UserInfo |
| Request Objects | Not offered | Registered `none` / RS256, inline or registered HTTPS URI |
| Subject type | Local account binding | Public subjects |
| Encryption / JWT client authentication / pairwise | Not offered | Not offered |
| Fresh authentication | Upstream login contract | Trusted authentication processor for full configured freshness semantics |

`authorization-profiles.xml` is the canonical capability definition. Optional features that are not offered are rejected or ignored according to their metadata rules; they are not secretly enabled by supplying a preference. Do not combine OAuth-only and Dynamic issuers under one identity. This implementation does not implement a resource-client SDK, optional client-configuration management, or every optional OpenID feature.

The Node service exposes MCP and enables its stricter HTTPS/localhost redirect policy by default. General reusable OAuth charts retain native custom-scheme behavior when the trusted `mcpRedirectPolicy` configuration is absent or false. A general OAuth deployment can explicitly disable the service MCP policy and must not claim MCP redirect-policy conformance for that mode.

## Node service

Install Node 24+ and dependencies, then run the explicit production entry point:

```sh
npm ci --omit=dev
NODE_ENV=production \
PUBLIC_ORIGIN=https://login.example.com \
GOOGLE_CLIENT_ID=your-registered-client-id \
GOOGLE_CLIENT_SECRET=from-your-secret-manager \
DATABASE=/var/lib/corpo/provider.sqlite \
KEY_DIRECTORY=/var/lib/corpo/keys \
AUTHORIZATION_PROFILE=oauth21 \
node examples/production-service.mjs
```

Supply secrets through the service manager/secret mechanism in real deployments, not checked-in files or shell history. The entry point binds the service to loopback. Put a trusted HTTPS frontend in front of it, with a certificate matching the exact public origin. Register the exact Google callback `PUBLIC_ORIGIN/login/google/callback`. Use a distinct origin for a Dynamic provider.

The public issuer must be an exact HTTPS origin, without a path, query, fragment, credentials or trailing slash. Its origin is trusted configuration, never inferred from an arbitrary Host or forwarded header. The TLS frontend must route every published endpoint consistently and prevent access to the backend hop from untrusted networks. Use TLS 1.2 or newer, current ciphers and verified upstream certificates. Set limits on connections, request bodies, request duration and registration traffic. Trust forwarded peer identity only from your explicitly trusted frontend.

Production startup rejects fixture Google authentication, an in-memory store, missing credentials, an insecure public origin or missing durable key directory. Do not expose `npm start`'s development fixture provider as authentication for a service.

The Google-only entry point above serves `oauth21`. Production `oidc-dynamic` requires a trusted freshness-capable authentication processor and fails startup without it. Compose `examples/production-authentication.mjs` with your own broker:

```js
import {startWithAuthenticationBroker} from './examples/production-authentication.mjs';
import {broker} from './your-service/authentication-broker.mjs';
const app=await startWithAuthenticationBroker({
  origin:'https://openid.example.com',database:'/var/lib/corpo/openid.sqlite',
  keyDirectory:'/var/lib/corpo/openid-keys',broker,
});
// Your service lifecycle must await app.close() on shutdown.
```

The broker must actually authenticate the subject and attest real authentication time and fresh reauthentication when requested. It must bind and consume state, honor cancellation, implement silent authentication without UI, and use the provided `/login/authentication/callback` URL. The example delegates to your trusted `begin`/`finish` implementation and supplies no fallback identity. `startServer` calls this implementation through its `authenticationProcessorImpl` option; raw Node processors instead name their constructor option `authenticationProcessor`. [IO-PROCESSORS.md](IO-PROCESSORS.md) gives the exact request/reply and failure contract. Google client credentials are not required for this broker path.

Both profiles offer registration, authorization, token, revocation and introspection endpoints; Dynamic adds OpenID discovery and UserInfo. Metadata publishes the configured endpoint URLs and public JWKS. `/mcp` is the included small protected-resource example; replace its application action handler for your service, preserving audience/scope enforcement. The example is not a claim to implement every MCP operation.

`/grants` provides browser-session/CSRF-protected owner grant inventory and revocation. Keep that management surface on the same trusted origin. Revocation must update the durable family state; deleting a browser cookie alone does not revoke a token. Protect owner identity in the store and reject forged cross-owner selectors.

## Existing service or custom processors

Import the public ESM entry point rather than generated internal factories:

```js
import {startServer,EmbeddedHost,providerConfig,createNodeProcessors} from './corpo-oauth/provider.mjs';
```

`examples/production-service.mjs` composes the complete supplied HTTP adapter. Route the published OAuth paths to its loopback listener from your existing service's trusted frontend. This preserves callback state routing, parser rules, browser binding, view escaping and response correlation.

`examples/embedded-ports.mjs` shows the lower-level composition seam. `createNodeProcessors({database,keyDirectory,...callbacks})` supplies the Node implementation with real wall-clock time, live upstream access and credential transcript recording disabled. Raw `Adapters` is also exported for explicit fixture/integration work; its defaults are not the production factory. Provide processors matching the canonical contracts, start an endpoint chart with `{cfg,req}`, and deliver its `urn:corpo:http` effects through your platform. Your boundary must normalize and validate raw HTTP parameters using the same rules as `transport.mjs`, install the response waiter before spawning/sending (completion may be immediate), mint internal request/flow identifiers, and bind browser callbacks/consent to their original actor. Untrusted endpoint parameters must never replace configuration, issuer, clock, key references or processor choices.

One browser authorization actor survives across redirects and consent. Route callbacks to that same transaction using an unpredictable state and the trusted browser binding. Stop/cancel on expiration and client disconnect, ignore late replies, and release completed actor handles. Start maintenance before accepting service traffic, and stop the runtime during orderly shutdown.

The supplied Node service uses one process with durable records and keys. Browser flow routing is in memory and fails closed after process restart. Deploy one worker per store/key set, or implement a tested durable router and coordinated key/maintenance ownership before using multiple workers. SQLite CAS protects shared record mutations but does not make in-memory browser routing or key rotation distributed.

## Data and credentials

Keep database and key files outside the release directory. Use a service account, restrictive directory/file permissions, encrypted backups and a documented restore process. Do not include production records, keys, credentials or runtime traces in the release or evidence bundle.

Access tokens are issuer-signed JWTs for the configured resource. Refresh tokens are opaque independent random strings, stored by digest and bound to client, family, scope and resource. Invalid client/verifier/binding attempts must not consume legitimate grants. A valid replay or refresh race can revoke a family; clients should serialize refreshes. Post-consumption failures fail closed and can require reauthorization.

Private keys remain processor-owned. Serve public JWKS only; retain verification keys through the token lifetime overlap. Audit compatibility changes without logging codes, tokens, secrets, raw browser bindings or full datamodel snapshots. The optional runtime inspector is credential-protected and returns a sanitized state view.

## Reproduce the evidence

The release contains canonical XML, current assessments, scenarios, tests, compiler inputs and evidence. Read `evidence/test-run.xml` for the full run and `evidence/focused-run.xml` for a focused run; inspect their fingerprint, stages and scope. A historic pass for another source hash is not current evidence. Green requires the exact declared scenario/runtime/profile matrix and current source integrity. Grey means no applicable implementation assertion, not a passing feature; yellow remains an explicit gap or unfulfilled acceptance condition.

For a clean verification checkout, install development dependencies plus the pinned CLI/XML tools:

```sh
npm ci
sh install-tinyactors.sh
sh install-sxml.sh
export TINYACTORS_BIN="$PWD/.tools/tinyactors"
export SXML_BIN="$PWD/.tools/sxml"
CORPO_DASHBOARD_PUBLISH=0 npm test
python3 validate-evidence.py
npm run inspect
```

The deterministic actor path uses the actual TinyActors engine and stand-in processors. HTTP, durable storage, real crypto and independent conformance belong to the integration pass. External OIDF modules and manual/live identity-provider acceptance have their own visible results; a local pass is not an OIDF certification or a claim about unrelated deployment configuration.

Open a chart in the inspector to pan, zoom, fold states and navigate its canonical actions and source claims. The vendored SCXMLJS renderer receives an inert topology projection, no executable content, no I/O processors and a session whose execution methods are blocked. Opening or navigating a diagram never runs the OAuth system. The SVG and raw XML remain available offline.

## Selected security policy and upgrades

The selected profiles use signed, audience-restricted five-minute bearer access tokens, verified TLS, closed non-destructive read/OpenID scopes and rotating refresh tokens. They do not claim DPoP or mutual-TLS sender-constrained tokens. This is a deliberate interoperability decision for the supplied read-only resource profile. Adding write, financial or other high-impact scopes requires a separate sender-constraint and security review; do not expand the scope list and assume the same tradeoff remains valid.

Client-supplied names and links are self-asserted unless verified through a separate trusted process. The service displays their complete destinations and an unverified-client warning before issuance, makes no remote logo/content fetch, and uses noreferrer plus a no-referrer policy. The documented policy supports independently hosted client websites and legal pages; it does not silently certify those sites or their operator identity.

Web grants without approved offline access are browser-session-bound and end with logout/session revocation. Approved native/offline grants can outlive the browser according to their configured lifetime, but remain owner-revocable and refresh-rotated. Use the owner management flow and durable family state for logout/revocation; a UI-only sign-out is insufficient.

Before upgrading a pre-release deployment, stop issuance, back up the database and keys together, and inventory existing grant records. Legacy records lacking the new owner subject/session metadata must be revoked and reauthorized. In particular, legacy web/no-offline refresh records without sessionBinding/sessionEpoch fail closed; new authentication session identifiers are created from the trusted authorization flow, not inferred from existing browser input. Do not infer ownership from email, client names or unrelated historical records, and do not silently relabel old grants as offline access. The release does not perform an automatic destructive migration. Restore and migration procedures must preserve consumed codes, revoked families, versions and key-overlap metadata.

## Produce a clean release

After the final verification and commit, package the source/review distribution outside the source directory:

```sh
node scripts/validate-package.mjs
python3 scripts/vendor-scxmljs.py --check
python3 scripts/package-release.py --output ../corpo-oauth-actors.zip
```

The package validator checks that npm includes the complete public-entry import graph, no runtime import depends on TypeScript stripping inside node_modules, and production state/test processors are excluded from the runtime tarball. The release packager requires a clean committed tree and a passing report at the current source fingerprint. It copies source, scenarios, pinned standards, evidence and the offline inspector, with a release record and SHA256 file manifest. It excludes keys, databases, credential files, dependency caches and paused experiments from the current-source inventory. A release may also include separately labelled historical paused experiments and Git history with their own SHA256 manifest; those archival bytes are not current acceptance evidence. `--allow-dirty` produces an explicitly unverified preview only.

## Additional selected-profile decisions

Dynamic OIDC accepts the standard `page`, `popup`, `touch` and `wap` display preferences using one responsive full-page consent interface; it does not promise popup sizing or a separate WAP/device interface. Subjects are public; pairwise identifiers are deliberately unsupported and rejected. This read-only identity demonstration does not release a personal-profile scope; deployments needing cross-client unlinkability must implement and verify pairwise subject derivation before claiming it.

The selected authentication context is `acr=0`, without monetary-authorization or high-assurance guarantees. There is no built-in UserInfo access-history API; deploy an explicitly retained, privacy-reviewed audit facility if your service needs one. Owner grant management serves a different purpose. Cryptographic operations belong to processors and must use appropriate vetted constant-time primitives; public chart validation may reject malformed or semantically invalid input early to bound resource use.

Google issuer matching is exact and defaults to `https://accounts.google.com`. A trusted `startServer({googleIssuer:'accounts.google.com',...})` compatibility choice changes that upstream expected issuer only; it does not loosen downstream issuer/audience matching or accept arbitrary token-selected issuers.

The source/review ZIP and the npm runtime tarball serve different purposes. Use the complete source release to reproduce the evidence; use `npm pack` after the static package validation for installation into an existing Node service. Neither distribution includes production data or secrets. After unpacking the review bundle, run `sha256sum -c SHA256SUMS` from its `corpo-oauth/` directory to verify bytes.

## Authorizing introspection callers

The service has one configured protected resource. Introspection authority is a separate privileged ACL, `cfg.introspectionClientIds`, and defaults to deny. Merely registering a confidential client or owning the token being queried does not grant that authority. Configure the allowed resource principal IDs through trusted service configuration, or use `app.authorizeIntrospection(clientId)` from privileged local bootstrap code after provisioning the principal. There is no unauthenticated DCR metadata flag that enables it.

Protect and audit changes to this ACL, and restore trusted configuration on restart. The allowed caller must still authenticate with its registered supported confidential-client method; request-supplied resource/context parameters cannot expand the configured authority. This permission does not confer browser grant-management rights or cross-issuer access.

## Threat model and edge admission

The library treats clients, browser parameters, callbacks, token strings and remotely hosted metadata as untrusted. The charts enforce redirect binding, authorization state, issuer/audience/scope checks, one-time grant consumption and refresh-family replay handling. Processors, host configuration, the local service account and its clock/key/store custody are trusted computing components. Correct processors must prevent metadata SSRF, authenticate upstream peers and preserve durable atomicity. A compromised host, signing key, browser or identity provider needs incident response beyond chart protocol checks. TLS protects network traffic; application-layer replay defenses remain necessary even with TLS.

Bound connection counts, concurrent requests, header/body sizes and header/body/response time at the public edge. Preserve a request-line capacity of at least 8,000 bytes, with sufficient header allowance, so valid authorization requests are not rejected by an undersized proxy. Reject oversized input explicitly, without truncation or parser disagreement. Registration has separate peer/rate/concurrency admission controls; apply broader resource budgets before expensive JSON, remote metadata, password/secret or cryptographic work. A trusted proxy must sanitize forwarded identity rather than letting callers select the rate-limit bucket. Rate limits are availability controls and do not grant authorization.

Issued values are case-sensitive opaque strings. The supplied entropy processor emits 32 random bytes as 43 unpadded base64url characters; current locally registered client IDs add `client_` (50 characters), and generated secrets/codes/refresh values use the full entropy string. URL-based client IDs and signed JWTs have variable lengths. Consumers must preserve complete values and must not allocate fixed buffers based on these current lengths. Schema, HTTP and storage bounds must accommodate the selected profile's documented full values, including complete URLs, claims and signing-key identifiers; never truncate credentials to fit a deployment limit.

Do not expose a public HTTP alias for OAuth endpoints. If the public hostname is nevertheless reachable over HTTP, accidental `/revoke` submissions must go to non-advertised revocation handling rather than a normal HTTPS redirect that can leave a disclosed token usable. This conditional edge responsibility does not make HTTP a supported or advertised transport; clients must use the published HTTPS endpoint.

## Confidential-client authentication decision

The selected compatibility profile supports registered `client_secret_basic` (the default) and explicit `client_secret_post`, as well as public clients using `none`. It deliberately does not implement `private_key_jwt` or mutual-TLS client authentication. This is a separate decision from the bearer-token policy: shared-secret methods interoperate with existing clients, with independently generated high-entropy secrets, hash-only server storage, verified TLS, explicit registered-method enforcement and bounded authentication admission. A request cannot choose a weaker method than its registration. Avoid credential transcripts and restrict secret delivery/storage to the client and trusted service custody.

Asymmetric authentication reduces the consequences of a verifier-side shared-secret disclosure and is preferable where client and operator capabilities permit it. The shared-secret compatibility decision accepts that residual risk; it is not a claim that Basic or POST provides asymmetric key possession. High-impact or key-capable deployments should add an asymmetric method through a coordinated profile, metadata, message-schema, processor/key-management and conformance-test change before relying on it. Do not advertise or accept an unimplemented method, and do not silently reinterpret a shared secret as a signing key.

## Silent authorization errors

Explicit `prompt=none` requests must not trigger an interaction UI. A silent error may return only to the exact validated preregistered redirect URI, contains no authorization code, access token, ID token or refresh credential, and uses no-store/no-referrer protections. Returned `state` is caller input and `iss` is public issuer information. Unknown or invalid targets are denied locally. Other errors for untrusted destinations use a manual continuation labelled with the complete destination. This narrow protocol exception preserves silent OpenID error semantics; it neither verifies the client's publisher identity nor grants general trust to arbitrary destinations.
