# Compliance status: not yet established

Version 0.4.0 implements separate OAuth 2.1 and OIDC Dynamic profiles from the same canonical SCXML actors. It is **not certified** and is **not represented as fully specification compliant**. An implementation can pass all tests written here and still violate requirements that those tests do not exercise.

The first revision was a vertical slice, not a nearly complete provider. Its six charts and 42 assertions did not justify a conformance claim. This revision fixes material protocol gaps and adds independent interoperability tests. The acceptance gates below remain authoritative.

## Assessment

- Architecture: 8/10. Explicit transaction ownership, the same executable charts in test/server, independent upstream and downstream authorization contexts, and durable atomic grant consumption are strong foundations.
- Original implementation as a deployable identity provider: 4/10. Registration defaults, client authentication, protocol errors, OIDC behavior, refresh/revocation, HTTP parsing and external validation were incomplete.
- Current implementation: substantially broader; no numerical score substitutes for the missing provider-plan results and production review.

Running SCXML is an executable state-machine model, not a mathematical proof of OAuth correctness. Pure guard/claim code in `protocol/policy.js` is part of the model. The trusted base also includes TinyActors, SQLite atomicity/durability, parsers, TLS, DNS checks, and signature primitives. These must be included in validation, not dismissed as mechanical adapters.

## Declared target

| Component | Target |
| --- | --- |
| OAuth | Authorization code + S256 PKCE, public and confidential clients, rotating refresh tokens; RFC 9700 security baseline |
| OIDC | Core 1.0 errata set 2; separate Dynamic profile with code, id_token and id_token token, registered Request Object URIs; public subjects, RS256, JSON UserInfo |
| Discovery | RFC 8414 and OIDC Discovery 1.0 |
| Registration | RFC 7591 and supported OIDC registration metadata; pre-registration and URL-based client metadata |
| Resource binding | RFC 8707, RFC 9728, RFC 9207 |
| Token lifecycle | RFC 7009 revocation, RFC 7662 introspection, RFC 9068 JWT access tokens |
| MCP | Authorization integration; the demonstration tool endpoint remains on 2025-11-25 wire semantics |

OAuth 2.1 and Client ID Metadata Documents are drafts. A release must pin their revisions and review differences against the chosen MCP revision. The artifact does not treat a mutable `latest` URL as a permanent compatibility promise.

The OAuth 2.1 issuer excludes implicit. The separate OIDC Dynamic issuer advertises its required implicit response types and unsecured/RS256 Request Objects. Hybrid, password and client-credentials grants, private_key_jwt, JARM, PAR, DPoP, mTLS, pairwise subjects, encrypted ID tokens, signed/encrypted UserInfo, logout and OpenID Federation protocols are not advertised. Excluding optional features is compatible with defining a profile; it does not excuse missing mandatory requirements within that profile.

## Requirement and evidence map

This is a reviewed coverage map, not an exhaustive extraction of every MUST/SHOULD in the referenced documents.

| Requirement area | Implementation | Evidence / status |
| --- | --- | --- |
| Public/confidential registration defaults | `register`, `client-metadata` | Profile and independent HTTP tests |
| Exact redirect binding and no fragments/wildcards | Pure policy guards | Positive and negative profile tests; Expanded XML malformed-URI tests; further normative review continues |
| Native loopback port exception | Pure policy guard | Profile test |
| Basic and POST client authentication | `client-auth` / transport parser | Actor tests; independent Basic and POST HTTP exchanges |
| Secret handling | Hash stored, cleartext returned once; server transcript recording disabled | Profile inspection test |
| State/nonce separation across federation | `authorize` / `google-login` | Original scenario tests |
| Google signature and claim validation | Crypto primitive + `googleClaims` | Signed local fixture; live Google not tested |
| Validated callback error redirects | `authorizationResponse` | Unsupported-response/error tests |
| Local error for invalid client/callback | Authorization actor | Profile tests |
| S256, verifier syntax and binding | Token actor | Original scenarios and independent OAuth client |
| Code expiry and one-use consumption | CAS in token actor | Sequential, concurrent and restart tests |
| Code replay revokes issued family | Durable families | Scenario and restart tests |
| Registered scope/resource binding | Pure policy + grants | Code and refresh negative tests |
| Optional code-flow nonce and OAuth state | Pure policy / claim construction | Profile test |
| ID-token subject/audience/nonce/times | Token chart | Independent oauth4webapi validation |
| Access-token type/claims/signature | Token + access-check | Independent RFC 9068 validation |
| `prompt=none` login_required/consent_required | Session + consent states | Profile tests |
| `prompt=login` / max_age / auth_time | Upstream max_age and verified auth_time; local session checks | Local fixture test; Google deployment compatibility pending |
| Session and consent reuse | SQLite records + authorization actor | Silent authorization test |
| UserInfo subject binding and transports | UserInfo actor + HTTP parser | Independent OAuth client; header GET/POST and form POST; duplicate/combined/query token rejection |
| Refresh rotation and reuse family revocation | Token actor + CAS | Profile tests |
| Scope narrowing during refresh | Token guards | Positive and escalation tests |
| Revocation / unknown-token idempotence | Revocation actor | Profile tests |
| Introspection authorization / inactive token privacy | Introspection actor | Profile tests |
| URL-based client metadata | Client-resolve actor | Local document fixture; identifier mismatch test |
| Metadata SSRF protection | DNS address classification + pinned HTTPS lookup, no redirects, size/time limits | Address-filter tests; Verified-TLS local peer tests cover DNS pinning, private addresses, redirects, malformed UTF-8/JSON, size limits and deadlines |
| Duplicate JSON/form fields and invalid UTF-8/encoding | Transport parsers | HTTP negative tests |
| Discovery/JWKS | Server projection of configured capabilities | Independent discovery/signature tests |
| MCP initialization/ping/tools list | Resource actor | Three official suite scenarios through bearer-injecting test proxy |
| Full OIDF provider conformance | External suite | Incomplete; expanded automated selection plus explicit manual/optional inventory; full applicable plans remain an acceptance gate |
| Full latest MCP authorization-role suite | External suite | NOT RUN; published suite used here does not certify the authorization server |

## Remaining acceptance gates

1. Enumerate and review all applicable normative clauses, including parser/URI edge cases, response semantics, OIDC request/client preferences and interactions between RFCs and pinned drafts. The table above is not that exhaustive review.
2. Run the OpenID Foundation provider plans for the declared code-flow profile. Resolve failures in the implementation; do not baseline mandatory failures as passes. Include public, Basic and POST clients, registration, nonce/no-nonce, prompt/max_age and supported response modes.
3. Run authorization-role MCP tests for the pinned target revision, plus adversarial CIMD HTTP/DNS/cache tests. The three official MCP tests already run are resource wire checks, not authorization-server certification.
4. Exercise the deployed Google client and its actual authentication-time behavior. Local signed fixtures cannot establish Google interoperability.
5. Complete production review: bounded client/session/token storage and registration abuse policy; key rotation and overlap are now chart-controlled and restart-tested, registration abuse policy, effect cancellation/timeouts, browser-flow restart policy, HTTPS/proxy configuration and operational monitoring. In-flight browser routing remains process-local and fails closed after restart.

## OpenID suite execution status

The official OpenID Foundation suite 5.3.5 was built locally with Maven/JDK 21, run with MongoDB, and exercised over verified test TLS. Query-response PKCE flows passed with public, Basic and POST client authentication. The full Basic code plan was also executed: most older positive modules omit PKCE and fail under the strict policy; skips and harness-incomplete cases remain recorded. These results do not establish certification.

The discovery module identified Core §15.2 obligations for Dynamic OpenID Providers. Version 0.4 implements `id_token`, `id_token token`, fragment/form_post responses and registered Request Objects by URI under a separate `oidc-dynamic` issuer. The strict `oauth21` issuer keeps authorization code plus S256. Both issuers share account identities while isolating protocol state and signing keys.

`conformance/run-oidf.py` selects automated cases from `scenarios/oidf.xml` against both runtimes. The catalog includes the complete module inventory of the official Implicit plan for `id_token` and `id_token token`, alongside code/PKCE variants and discovery. Automated checks cover signature/nonce, display/locales/hints, repeat authorization, `max_age=10000`, ACR preferences, inline/URI Request Objects, missing response types and all three UserInfo transports. The latest run records the actual selected count; this is not execution of an entire certification plan.

Twenty Implicit module/variant cases have explicit pending classifications: six require screenshot review (`prompt=login`, `max_age=1`, unregistered redirect URI); twelve test unadvertised optional profile/email/address/phone scopes or alternate registration; two request an optional `name` claim that this provider does not supply. They are excluded from the automated pass gate, retained in the catalog and dashboard, and can be exercised with `OIDF_INCLUDE_PENDING=1`. Skips, warnings and incomplete screenshot review are never counted as passing tests. Use `OIDF_CASE_FILTER` and `OIDF_ENGINES` for focused diagnosis; a filtered run does not replace the full automated gate.

The provider advertises authentication context `0` and reports it in ID tokens; unknown `acr_values` preferences do not reject an otherwise valid request. UserInfo accepts GET/POST bearer headers and POST form tokens, rejects duplicate or combined credentials and never accepts query tokens. The driver maintains provider cookies only from provider responses, preventing the suite's cookies from corrupting repeat-login tests. Historical JSON and XML evidence are both labeled stale when their fingerprints differ.

The suite uses isolated MongoDB and temporary verified TLS credentials. The browser driver handles query redirects, implicit fragments, consent and automatic form_post. Its exact-origin test fixture supplies the suite's loopback Request Objects; production metadata fetching retains private-address rejection. Tests never disable certificate verification.

Use the current [OIDF build/run instructions](https://gitlab.com/openid/conformance-suite/-/wikis/Developers/Build-&-Run) and [certification instructions](https://openid.net/certification/instructions/). Configure the suite against a reachable test deployment using the local Google fixture first, then repeat applicable interoperability checks with the real Google client. Select actual plan/variant IDs from the suite version in use; do not infer certification from the independent tests in this package.

## Reproduction

`npm test` runs the shared CLI/embedded scenarios, expanded profile cases, real HTTP/parser tests, restart checks, independent oauth4webapi tests and selected official MCP wire checks. Machine-readable outputs are under `evidence/`.

`python validate-evidence.py` validates application I/O payloads and extracts replay inputs. `tinyactors run` replays the recorded primitive answers without external services. See README for the exact command.


## Inspectability and current evidence

SXML imports 23 pinned source revisions into addressable XML. The 1,601 automatically selected normative paragraphs remain candidates until their obligations and applicability are reviewed. Assessment and current evidence counts are generated in inspector/data/progress.xml. Reviews that identify gaps or exclusions remain distinct from evidence-complete claims; none of these counts is an exhaustive coverage claim. XHTML links are literal `h:` elements in charts and scenarios.

The same provider charts execute under TinyActors CLI, embedded TinyActors and XState. Generated XState models are checked against the canonical chart, policy and model hashes. Tests cover signing-key rotation/overlap/restart/retirement, durable authentication budgets, maintenance retry, inspection redaction and production startup guards.

`npm test` updates the hosted dashboard as a side effect. Old evidence becomes stale when source or test fingerprints change. A source change requires current source-integrity and the completed producer stages for each claim; unrelated integration stages remain separate gates.

Set `CORPO_DASHBOARD_PUBLISH=0` to run `npm test` without publishing any dashboard artifacts. Local evidence and the local progress projection still update.

The current run, complete stage list and exact fingerprint are in evidence/test-run.xml and test-stages.json. Passing-run claim counts and changes are recorded automatically in evidence/claim-history.xml. The same run updates the dashboard. Stale, failed or incomplete evidence cannot promote its claim; a completed producer can support its claims while an unrelated stage is still running. Twenty official catalog cases retain explicit pending classifications.
