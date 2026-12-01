# tokens: 60 claims not built

## oauth21-13-b0055  (oauth21-13; set aside as downstream-client)
Heading: Access Token

> The string is considered opaque to the client, even if it has a structure. The client MUST NOT expect to be able to parse the access token value. The authorization server is not required to use a consistent access token encoding or format other than what is expected by the resource server.

Earlier assessment: The opacity prohibition addresses an OAuth client consuming its AS-issued access token. Corpo issues its own JWTs and verifies them in the resource-server role; its Google-login client consumes an ID token, not a parsed Google access token. Downstream MCP-client parsing behavior is outside this provider's implementation boundary.

## oauth21-13-b0079  (oauth21-13; set aside as optional-transport-extension)
Heading: Communication security

> Implementations MAY also support additional transport-layer security mechanisms that meet their security requirements.

Earlier assessment: This paragraph only permits additional qualifying transport-security mechanisms; it does not require one. The provider selects verified HTTPS/TLS for public protocol traffic and does not advertise an alternative transport mechanism. No optional-extension implementation is asserted and there is no additional executable obligation to pass.

## oauth21-13-b0091  (oauth21-13; set aside as editorial-normative-keywords)
Heading: Notational Conventions

> The key words "MUST", "MUST NOT", "REQUIRED", "SHALL", "SHALL NOT", "SHOULD", "SHOULD NOT", "RECOMMENDED", "NOT RECOMMENDED", "MAY", and "OPTIONAL" in this document are to be interpreted as described in BCP 14 [RFC2119] [RFC8174] when, and only when, they appear in all capitals, as shown here.

Earlier assessment: This is the draft's BCP 14 interpretation rule, not an independently executable provider behavior. The review applies uppercase MUST/SHOULD/MAY with their specified strengths to the following clauses. It is classified as an editorial normative-convention paragraph, with no protocol test or compliance pass manufactured for it.

## oauth21-13-b0153  (oauth21-13; set aside as optional-client-auth-extension)
Heading: Other Authentication Methods

> The authorization server MAY support any suitable authentication scheme matching its security requirements. When using other authentication methods, the authorization server MUST define a mapping between the client identifier (registration record) and authentication scheme.

Earlier assessment: This permits additional suitable authentication schemes and conditionally requires a client-record mapping if one is selected. The declared provider chooses only Basic, POST and none; private_key_jwt/mTLS and other extension schemes are rejected. No additional scheme is selected, so the conditional mapping branch is inapplicable, distinct from the separate asymmetric-authentication recommendation gap.

## oauth21-13-b0161  (oauth21-13; set aside as optional-grant-extension)
Heading: Protocol Endpoints

> Not every authorization grant type utilizes both endpoints. Extension grant types MAY define additional endpoints as needed.

Earlier assessment: This explanatory permission allows extension grants to add endpoints; it does not require all grants to use both standard endpoints. The provider advertises only its selected authorization-code/refresh capabilities plus separate OIDC implicit behavior and defines no extra grant endpoint. There is no unimplemented mandatory extension endpoint to credit or fail under this paragraph.

## oauth21-13-b0330  (oauth21-13; set aside as unselected-refresh-sender-constraint-alternative)
Heading: Token Endpoint Extension

> Sender-constrained refresh tokens: the authorization server cryptographically binds the refresh token to a certain client instance, e.g., by utilizing DPoP [RFC9449] or mTLS [RFC8705].

Earlier assessment: Historical Draft13 Token Endpoint Extension clause reviewed with the corresponding oauth21-17-b0345 requirement and its enclosing grant/role. This list item describes the sender-constrained refresh-token alternative. The selected public-client replay protection is refresh rotation with family reuse detection, not DPoP or mutual TLS; no sender-binding claim is made. The required alternative choice is established in the separately reviewed rotation requirements.

## oauth21-13-b0332  (oauth21-13; set aside as unsupported-self-contained-refresh-token)
Heading: Token Endpoint Extension

> Implementation note: the grant to which a refresh token belongs may be encoded into the refresh token itself. This can enable an authorization server to efficiently determine the grant to which a refresh token belongs, and by extension, all refresh tokens that need to be revoked. Authorization servers MUST ensure the integrity of the refresh token value in this case, for example, using signatures.

Earlier assessment: Historical Draft13 Token Endpoint Extension clause reviewed with the corresponding oauth21-17-b0347 requirement and its enclosing grant/role. This implementation note conditionally requires integrity protection when grant information is encoded into the refresh token itself. Here randomRefresh obtains an opaque random processor value; hashNewRefresh/saveRefresh store the grant and family association server-side under its digest, and hashRefresh/loadRefresh look up that exact opaque value. The token does not encode client, family or scope data. Existing forgery controls reject modified strings, equivalent-decoding aliases, public identifiers and fabricated encoded grant data without consuming the legitimate grant. The conditional self-contained-token branch is not offered; generic refresh integrity and entropy obligations remain separate and applicable.

## oauth21-13-b0336  (oauth21-13; set aside as optional-application-security-event-policy)
Heading: Refresh Token Recommendations

> Authorization servers MAY revoke refresh tokens automatically in case of a security event, such as:

Earlier assessment: Historical Draft13 Refresh Token Recommendations clause reviewed with the corresponding oauth21-17-b0351 requirement and its enclosing grant/role. Automatic revocation on a listed security event is permitted, not mandatory. The implementation provides explicit family revocation and reuse detection; it does not expose a general password-change/logout event bus or claim that every application security event automatically revokes grants.

## oauth21-13-b0412  (oauth21-13; set aside as unselected-confidential-to-client-token-content)
Heading: Access token information disclosure

> If the client should be prevented from observing the contents of the access token, content encryption MUST be applied.

Earlier assessment: Historical Draft13 Access token information disclosure clause reviewed with the corresponding oauth21-17-b0428 requirement and its enclosing grant/role. The conditional branch is not selected: the supported access token contains an opaque local subject, registered scope and resource binding that the requesting client is permitted to observe. The profile does not promise confidential claims hidden from that client or offer encrypted access tokens. Applications requiring hidden token contents must select a suitable encrypted/opaque processor/profile rather than treating signed JWTs as encrypted.

## oauth21-13-b0438  (oauth21-13; set aside as unselected-platform-client-attestation)
Heading: Impersonation of Native Apps

> Measures such as claimed https scheme redirects MAY be accepted by authorization servers as identity proof. Some operating systems may offer alternative platform-specific identity features that MAY be accepted, as appropriate.

Earlier assessment: This paragraph permits the AS to accept an OS-claimed HTTPS redirect as client identity proof. The service validates redirect syntax and binding but does not integrate native OS app-link attestation, and does not claim that lexical HTTPS acceptance proves an external app identity.

## oauth21-13-b0446  (oauth21-13; set aside as unselected-pkce-omission-exception)
Heading: Countermeasures

> The client is a confidential client.

Earlier assessment: Historical Draft13 Countermeasures clause reviewed with the corresponding oauth21-17-b0462 requirement and its enclosing grant/role. These list entries describe exceptions that permit omission of PKCE only with additional client assurances. Both selected profiles require S256 for every authorization-code request and do not select these challenge-free exceptions, so no client-assurance claim is inferred from confidential registration alone.

## oauth21-13-b0447  (oauth21-13; set aside as unselected-pkce-omission-exception)
Heading: Countermeasures

> In the specific deployment and the specific request, there is reasonable assurance by the authorization server that the client implements the OpenID Connect nonce mechanism properly.

Earlier assessment: Historical Draft13 Countermeasures clause reviewed with the corresponding oauth21-17-b0463 requirement and its enclosing grant/role. These list entries describe exceptions that permit omission of PKCE only with additional client assurances. Both selected profiles require S256 for every authorization-code request and do not select these challenge-free exceptions, so no client-assurance claim is inferred from confidential registration alone.

## oauth21-17-b0056  (oauth21-17; set aside as oauth-client-not-exercised)
Heading: Access Token

> The string is considered opaque to the client, even if it has a structure. The client MUST NOT expect to be able to parse the access token value. The authorization server is not required to use a consistent access token encoding or format other than what is expected by the resource server.

Earlier assessment: The MUST NOT parse obligation addresses recipients of access tokens, not the issuing provider. The upstream Google adapter consumes the OIDC id_token for authentication and does not use or inspect a Google access_token; parsing corpo access tokens inside access-check is the intended resource-server operation, not a client violation.

## oauth21-17-b0081  (oauth21-17; set aside as optional-unselected-transport)
Heading: Communication Security

> Implementations MAY also support additional transport-layer security mechanisms that meet their security requirements.

Earlier assessment: This paragraph only permits additional transport security mechanisms. The profile selects TLS at its public boundary and does not claim another transport mechanism; there is no additional mandatory implementation branch to complete.

## oauth21-17-b0096  (oauth21-17; set aside as normative-interpretation)
Heading: Notational Conventions

> The key words "MUST", "MUST NOT", "REQUIRED", "SHALL", "SHALL NOT", "SHOULD", "SHOULD NOT", "RECOMMENDED", "NOT RECOMMENDED", "MAY", and "OPTIONAL" in this document are to be interpreted as described in BCP 14 [RFC2119] [RFC8174] when, and only when, they appear in all capitals, as shown here.

Earlier assessment: This BCP 14 paragraph defines how uppercase normative words are interpreted. It supplies the review convention rather than an executable OAuth feature; the assessment preserves SHOULD/MAY distinctions and does not convert the terminology itself into runtime compliance.

## oauth21-17-b0136  (oauth21-17; set aside as optional-client-state-customization)
Heading: Registration Requirements

> The client MAY use the state request parameter to achieve per-request customization if needed rather than varying the redirect URI per request.

Earlier assessment: Per-request customization in state is a client MAY, not an AS requirement to implement a customization API. The upstream Google client chooses an opaque random state used only for transaction binding; downstream clients may choose their own state and the AS echoes it without imposing application semantics.

## oauth21-17-b0140  (oauth21-17; set aside as conditional-multi-issuer-client-not-used)
Heading: Preventing Mix-Up Attacks

> When an OAuth client can only interact with one authorization server, a mix-up defense is not required. In scenarios where an OAuth client interacts with two or more authorization servers, however, clients MUST prevent mix-up attacks. In order to prevent mix-up attacks, clients MUST only process redirect responses from the issuer to which they sent the respective request, and from the same user agent in which the authorization request was initiated.

Earlier assessment: The local OAuth client is fixed to a single Google authorization server, so the mandatory multi-AS mix-up branch is not exercised. It nevertheless checks the Google issuer, expected audience/nonce and the originating browser binding. This exclusion applies only to Corpo as client; downstream multi-AS clients retain their own mix-up duty.

## oauth21-17-b0148  (oauth21-17; set aside as unsupported-jwt-client-authentication)
Heading: Client Authentication

> When using JWT-based client authentication, clients and authorization servers MUST follow the updated guidance around aud values in [I-D.ietf-oauth-rfc7523bis].

Earlier assessment: The conditional JWT-based client authentication branch is not selected: neither private_key_jwt nor client_secret_jwt is accepted or advertised. RS256 Request Objects authenticate request content, not the token-endpoint client, and do not activate this aud-guidance obligation.

## oauth21-17-b0165  (oauth21-17; set aside as optional-unselected-authentication-extension)
Heading: Other Authentication Methods

> The authorization server MAY support any suitable authentication scheme matching its security requirements. When using other authentication methods, the authorization server MUST define a mapping between the client identifier (registration record) and the authentication scheme.

Earlier assessment: This MAY permits additional suitable authentication schemes, with a MUST to map them to a registration record if selected. The provider selects only the existing Basic/POST methods, each bound by token_endpoint_auth_method, and rejects all other schemes. No further extension-specific mapping obligation is activated.

## oauth21-17-b0173  (oauth21-17; set aside as optional-unselected-extension-endpoints)
Heading: Protocol Endpoints

> Not every authorization grant type utilizes both endpoints. Extension grant types MAY define additional endpoints as needed.

Earlier assessment: This paragraph explains that extension grants may add endpoints. The provider advertises authorization_code and optional refresh_token plus the separate OIDC implicit profile, and does not define a new extension grant. Additional endpoints such as revocation and introspection follow their own specifications rather than this permission.

## oauth21-17-b0345  (oauth21-17; set aside as unselected-refresh-sender-constraint-alternative)
Heading: Token Endpoint Extension

> Sender-constrained refresh tokens: the authorization server cryptographically binds the refresh token to a certain client instance, e.g., by utilizing DPoP [RFC9449] or mTLS [RFC8705].

Earlier assessment: This list item describes the sender-constrained refresh-token alternative. The selected public-client replay protection is refresh rotation with family reuse detection, not DPoP or mutual TLS; no sender-binding claim is made. The required alternative choice is established in the separately reviewed rotation requirements.

## oauth21-17-b0347  (oauth21-17; set aside as unsupported-self-contained-refresh-token)
Heading: Token Endpoint Extension

> Implementation note: the grant to which a refresh token belongs may be encoded into the refresh token itself. This can enable an authorization server to efficiently determine the grant to which a refresh token belongs and, by extension, all refresh tokens that need to be revoked. Authorization servers MUST ensure the integrity of the refresh token value in this case, for example, by using signatures.

Earlier assessment: This implementation note conditionally requires integrity protection when grant information is encoded into the refresh token itself. Here randomRefresh obtains an opaque random processor value; hashNewRefresh/saveRefresh store the grant and family association server-side under its digest, and hashRefresh/loadRefresh look up that exact opaque value. The token does not encode client, family or scope data. Existing forgery controls reject modified strings, equivalent-decoding aliases, public identifiers and fabricated encoded grant data without consuming the legitimate grant. The conditional self-contained-token branch is not offered; generic refresh integrity and entropy obligations remain separate and applicable.

## oauth21-17-b0351  (oauth21-17; set aside as optional-application-security-event-policy)
Heading: Refresh Token Recommendations

> Authorization servers MAY revoke refresh tokens automatically in case of a security event, such as:

Earlier assessment: Automatic revocation on a listed security event is permitted, not mandatory. The implementation provides explicit family revocation and reuse detection; it does not expose a general password-change/logout event bus or claim that every application security event automatically revokes grants.

## oauth21-17-b0428  (oauth21-17; set aside as unselected-confidential-to-client-token-content)
Heading: Access Token Information Disclosure

> If the client should be prevented from observing the contents of the access token, content encryption MUST be applied.

Earlier assessment: The conditional branch is not selected: the supported access token contains an opaque local subject, registered scope and resource binding that the requesting client is permitted to observe. The profile does not promise confidential claims hidden from that client or offer encrypted access tokens. Applications requiring hidden token contents must select a suitable encrypted/opaque processor/profile rather than treating signed JWTs as encrypted.

## oauth21-17-b0462  (oauth21-17; set aside as unselected-pkce-omission-exception)
Heading: Countermeasures

> The client is a confidential client.

Earlier assessment: These list entries describe exceptions that permit omission of PKCE only with additional client assurances. Both selected profiles require S256 for every authorization-code request and do not select these challenge-free exceptions, so no client-assurance claim is inferred from confidential registration alone.

## oauth21-17-b0463  (oauth21-17; set aside as unselected-pkce-omission-exception)
Heading: Countermeasures

> In the specific deployment and the specific request, there is reasonable assurance by the authorization server that the client implements the OpenID Connect nonce mechanism properly.

Earlier assessment: These list entries describe exceptions that permit omission of PKCE only with additional client assurances. Both selected profiles require S256 for every authorization-code request and do not select these challenge-free exceptions, so no client-assurance claim is inferred from confidential registration alone.

## oauth21-17-b0471  (oauth21-17; set aside as unselected-legacy-client-migration-policy)
Heading: PKCE "plain" Code Challenge Method

> Deployments with existing clients that cannot support S256 SHOULD issue extended-lifetime refresh tokens before discontinuing support for legacy authorization methods, as the refresh token grant ([refreshing-an-access-token]) does not require PKCE.

Earlier assessment: The service is not migrating an existing population of plain-only PKCE clients. Both profiles require S256; ordinary rotating refresh is available, but no special migration-time extended lifetime policy is offered or claimed.

## oauth21-17-b0761  (oauth21-17; set aside as editorial-change-history)
Heading: Document History

> Changed "MAY" to "may" in the client impersonation subsections, since they describe inputs to a decision made only by the authorization server

Earlier assessment: This is an editorial changelog note describing a wording change in client-impersonation guidance, not a new protocol operation. The substantive client-risk/registration policy paragraphs are assessed separately; no runtime test is manufactured for the change-log sentence.

## rfc6750-b0049  (rfc6750; set aside as bearer-request-sending-client-not-implemented)
Heading: 

> This section defines three methods of sending bearer access tokens in resource requests to resource servers. Clients MUST NOT use more than one method to transmit the token in each request.

Earlier assessment: The MUST NOT is addressed to a client transmitting a bearer token. The implemented Google RP uses an authorization-code exchange and verified ID-token identity; it checks the presence of the returned Google access token but neither forwards it nor makes a protected-resource bearer request. Downstream bearer-request senders are external consumers of this server. The server separately rejects mixed bearer transports, but that receiver behavior is not promoted as proof that an external client obeys its sending obligation. This scope distinction is specific to bearer-resource requests, not a blanket exclusion of the real Google client role.

## rfc7009-b0056  (rfc7009; set aside as optional-token-hint-extension-author)
Heading: 

> Specific implementations, profiles, and extensions of this specification MAY define other values for this parameter using the registry defined in Section 4.1.2.

Earlier assessment: This paragraph permits authors to register additional token_type_hint values. The implementation defines no values beyond the standard access_token and refresh_token vocabulary and ignores unrecognized hints while checking supported token representations. Accepting and ignoring an unknown hint is not advertised as creating a new registered hint extension; the optional extension-author feature is not counted as implemented.

## rfc7009-b0084  (rfc7009; set aside as optional-feature-not-implemented)
Heading: 

> In addition, for interoperability with legacy user-agents, it MAY also offer JSONP (Remote JSON - JSONP) [jsonp] by allowing GET requests with an additional parameter:

Earlier assessment: The optional legacy JSONP feature is not implemented. A GET carrying a callback name returns 405 and never emits a JavaScript callback response; revocation remains POST-only. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7009-b0085  (rfc7009; set aside as optional-feature-not-implemented)
Heading: 

> callback OPTIONAL. The qualified name of a JavaScript function.

Earlier assessment: The optional callback parameter belongs to the unimplemented JSONP extension. Supplying callback on GET does not enable it, and the response neither echoes nor executes the supplied function name. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7636-b0154  (rfc7636; set aside as optional-legacy-compatibility)
Heading: 

> Server implementations of this specification MAY accept OAuth2.0 clients that do not implement this extension. If the "code_verifier" is not received from the client in the Authorization Request, servers supporting backwards compatibility revert to the OAuth 2.0 [RFC6749] protocol without this extension.

Earlier assessment: Backward compatibility without PKCE is an optional server feature. This implementation chooses not to provide it: missing challenge requests and stored legacy grants without PKCE are rejected. This is an explicit unselected option, not an untested fallback success.

## rfc7636-b0173  (rfc7636; set aside as registry-registration)
Heading: 

> Code Challenge Method Parameter Name: The name requested (e.g., "example"). Because a core goal of this specification is for the resulting representations to be compact, it is RECOMMENDED that the name be short -- not to exceed 8 characters without a compelling reason to do so. This name is case-sensitive. Names may not match other registered names in a case-insensitive manner unless the Designated Expert(s) states that there is a compelling reason to allow an exception in this particular case.

Earlier assessment: This paragraph governs applicants and designated experts registering new code-challenge method names. This project registers no new challenge method; S256 case-sensitive request handling is tested separately and does not establish registry compliance.

## rfc7636-b0199  (rfc7636; set aside as conditional-plain-stateless-server)
Heading: 

> If the code challenge method is "plain" and the code challenge is to be returned inside authorization "code" to achieve a stateless server, it MUST be encrypted in such a manner that only the server can decrypt and extract it.

Earlier assessment: The conditional encryption requirement applies to plain challenges embedded in stateless authorization codes. Both provider profiles reject plain and store S256 bindings server-side; the triggering configuration is not implemented.

## rfc7662-b0048  (rfc7662; set aside as optional-feature-not-implemented)
Heading: 

> The introspection endpoint MAY accept other OPTIONAL parameters to provide further context to the query. For instance, an authorization server may desire to know the IP address of the client accessing the protected resource to determine if the correct client is likely to be presenting the token. The definition of this or any other parameters are outside the scope of this specification, to be defined by service documentation or extensions to this specification. If the authorization server is unable to determine the state of the token

Earlier assessment: Additional introspection context such as caller IP is an optional extension, not an implemented authorization input. Supplying an extra client_ip field for an unknown token still returns only active:false. This is not proof of a context-sensitive protected-resource authorization model. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0073  (rfc7662; set aside as optional-feature-not-implemented)
Heading: 

> username OPTIONAL. Human-readable identifier for the resource owner who authorized this token.

Earlier assessment: The username response member is optional. Actual active HTTP responses on both profiles omit username; no human-readable identifier is promised and no username semantics are claimed. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0076  (rfc7662; set aside as optional-feature-not-implemented)
Heading: 

> iat OPTIONAL. Integer timestamp, measured in the number of seconds since January 1 1970 UTC, indicating when this token was originally issued, as defined in JWT [RFC7519].

Earlier assessment: The iat introspection response member is optional and is not emitted by this implementation. Active HTTP responses are checked for its absence; this does not claim validation of a field the response never includes. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0077  (rfc7662; set aside as optional-feature-not-implemented)
Heading: 

> nbf OPTIONAL. Integer timestamp, measured in the number of seconds since January 1 1970 UTC, indicating when this token is not to be used before, as defined in JWT [RFC7519].

Earlier assessment: The nbf introspection response member is optional and is omitted from active HTTP responses. Token not-before validity is enforced separately; no optional response-field semantics are advertised. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0084  (rfc7662; set aside as optional-feature-not-implemented)
Heading: 

> jti OPTIONAL. String identifier for the token, as defined in JWT [RFC7519].

Earlier assessment: The jti introspection response member is optional and is omitted from the observed active response. Access tokens may still contain their own internal jti, which is not automatically exposed by introspection. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0085  (rfc7662; set aside as optional-extension-not-implemented)
Heading: 

> Specific implementations MAY extend this structure with their own service-specific response names as top-level members of this JSON object. Response names intended to be used across domains MUST be registered in the "OAuth Token Introspection Response" registry defined in Section 3.1.

Earlier assessment: Active responses contain exactly the registered active, aud, client_id, exp, iss, scope, sub and token_type members. No new cross-domain response names are introduced by this implementation, so the conditional registration duty for such extension names is not activated. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0086  (rfc7662; set aside as optional-resource-specific-response-view)
Heading: 

> The authorization server MAY respond differently to different protected resources making the same request. For instance, an authorization server MAY limit which scopes from a given token are returned for each protected resource to prevent a protected resource from learning more about the larger network than is necessary for its operation.

Earlier assessment: This paragraph permits, rather than requires, different or reduced introspection views for different protected resources. The service does not offer a configurable per-resource scope projection. Its existing client ownership restriction is not presented as a complete protected-resource authorization model or as implementing that optional feature; rfc7662-b0153 remains partial. No optional per-resource response feature is counted as a compliance pass.

## rfc7662-b0087  (rfc7662; set aside as protected-resource-cache-consumer-out-of-scope)
Heading: 

> The response MAY be cached by the protected resource to improve performance and reduce load on the introspection endpoint, but at the cost of liveness of the information used by the protected resource to make authorization decisions. See Section 4 for more information regarding the trade off when the response is cached.

Earlier assessment: This paragraph grants a protected resource the option of caching and warns of stale results. The shipped server does not implement an introspection-consuming cache and emits no-store; its live revocation behavior is verified. Behavior of an external protected resource cache is a consumer responsibility, not an authorization-server pass. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc7662-b0167  (rfc7662; set aside as protected-resource-cache-consumer-out-of-scope)
Heading: 

> the response contains the "exp" parameter (expiration), the response MUST NOT be cached beyond the time indicated therein.

Earlier assessment: The MUST NOT cache beyond exp requirement applies to the protected resource consuming an introspection response. No such caching consumer is implemented here; the server emits no-store and is verified to return immediate revocation state. This exclusion does not certify any third-party cache expiration behavior. Observations come from actual HTTP handlers with real production processors on TinyActors embedded and XState, across both issuer profiles; the Google login itself uses the documented local signed fixture.

## rfc9068-b0046  (rfc9068; set aside as unselected-access-token-authentication-context-claims)
Heading: Authentication Information Claims

> The claims listed in this section MAY be issued in the context of authorization grants involving the resource owner and reflect the types and strength of authentication in the access token that the authentication server enforced prior to returning the authorization response to the client. Their values are fixed and remain the same across all access tokens that derive from a given authorization response, whether the access token was obtained directly in the response (e.g., via the implicit flow) or after one or more token exchanges (e.g., obtaining a fresh access token using a refresh token or exchanging one access token for another via [RFC8693] procedures).

Earlier assessment: The authentication-context access-token claims in this section are optional. The selected JWT access token contains issuer, audience, subject, client identifier, token/family identifiers, scope and time bounds, without acr/amr/auth_time. ID-token authentication evidence is a separate OpenID output and is not misrepresented as implementing optional access-token context claims.

## rfc9068-b0055  (rfc9068; set aside as optional-authorization-attributes-not-issued)
Heading: Claims for Authorization Outside of Delegation Scenarios

> An authorization server wanting to include such attributes in a JWT access token SHOULD use the "groups", "roles", and "entitlements" attributes of the "User" resource schema defined by [RFC7643]) as claim types.

Earlier assessment: The preceding source paragraph describes authorization attributes outside delegation, including roles, groups and entitlements. This AS emits none of those attributes: both access-token signing charts construct a closed claims object containing the delegated scope, issuer/resource/subject/client identifiers, token dates and token/family identifiers. Thus the condition of wanting to include such non-delegation authorization attributes is not selected, and the recommendation to use SCIM groups/roles/entitlements names has no emitted field to govern. This is not a claim of SCIM authorization-attribute support.

## rfc9068-b0056  (rfc9068; set aside as optional-authorization-attributes-not-issued)
Heading: Claims for Authorization Outside of Delegation Scenarios

> Authorization servers SHOULD encode the corresponding claim values according to the guidance defined in [RFC7643]. In particular, a non-normative example of a "groups" attribute can be found in [RFC7643]. No specific vocabulary is provided for "roles" and "entitlements".

Earlier assessment: In the full section context, corresponding claim values refers to the optional SCIM groups, roles and entitlements attributes described immediately before this paragraph. Neither code/refresh nor implicit access-token issuance includes those attributes. The SCIM encoding recommendation is consequently an inactive optional branch; delegated scope enforcement does not substitute for or claim a SCIM value encoder.

## rfc9068-b0069  (rfc9068; set aside as unselected-encrypted-access-token-mode)
Heading: Validating JWT Access Tokens

> If the JWT access token is encrypted, decrypt it using the keys and algorithms that the resource server specified during registration. If encryption was negotiated with the authorization server at registration time and the incoming JWT access token is not encrypted, the resource server SHOULD reject it.

Earlier assessment: The two obligations are conditional on encrypted input and previously negotiated encrypted-token delivery. This shipped AS/RS configuration selects signed RS256 compact JWS access tokens only; it has no resource-server access-token encryption negotiation, agreed decryption key/algorithm configuration or encryption-mode requirement. The token charts request signing, and the verifier supports that declared JWS profile and rejects unsupported encodings. Therefore no negotiated encryption branch is active. This is an explicit applicability exclusion, not a claim that rejecting five-part data implements JWE decryption, and not a yellow gap caused solely by an unsupported optional mode.

## rfc9207-b0041  (rfc9207; set aside as optional-additional-issuer-delivery-mechanism)
Heading: Providing the Issuer Identifier

> Authorization servers MAY additionally provide the issuer identifier to clients by any other mechanism, which is outside of the scope of this specification.

Earlier assessment: Additional issuer-delivery mechanisms are optional. The service supplies the standard iss response parameter and OpenID ID tokens where that profile is selected; it does not offer another private issuer-identification protocol to assess here.

## rfc9700-b0112  (rfc9700; set aside as unselected-pkce-omission-alternative)
Heading: Authorization Code Grant

> With additional precautions, described in [nonce_as_injection_protection], confidential OpenID Connect [OpenID.Core] clients MAY use the nonce parameter and the respective Claim in the ID Token instead.

Earlier assessment: This is the confidential OpenID client exception that can replace PKCE with nonce plus additional precautions. The issuer requires S256 for every code request and the internal Google client uses PKCE as well as nonce/state. The challenge-free alternative is deliberately not selected.

## rfc9700-b0142  (rfc9700; set aside as unselected-web-message-response-mode)
Heading: Other Recommendations

> If the authorization response is sent with in-browser communication techniques like postMessage [WHATWG.postmessage_api] instead of HTTP redirects, both the initiator and receiver of the in-browser message MUST be strictly verified as described in [rec_ibc].

Earlier assessment: No postMessage/web-message authorization response transport is offered. The service uses query, fragment or form_post according to its declared profile, with exact registered redirect matching. Conditional initiator/receiver origin validation for in-browser messages is not an implemented feature or a reason to use wildcard origins.

## rfc9700-b0196  (rfc9700; set aside as optional-fragment-reattachment-mitigation)
Heading: Countermeasures

> Browsers reattach URL fragments to Location redirection URLs only if the URL in the Location header does not already contain a fragment. Therefore, servers MAY prevent browsers from reattaching fragments to redirection URLs by attaching an arbitrary fragment identifier, for example #_, to URLs in Location headers.

Earlier assessment: Adding a sentinel fragment to prevent browser fragment reattachment is optional. The strict profile does not issue bearer tokens in front-channel URLs, while selected implicit responses already have an explicit fragment. The implementation does not claim a separate arbitrary-fragment suppression feature for every external client redirect.

## rfc9700-b0198  (rfc9700; set aside as unselected-request-integrity-redirect-exception)
Heading: Countermeasures

> If the origin and integrity of the authorization request containing the redirection URI can be verified, for example, when using [RFC9101] or [RFC9126] with client authentication, the authorization server MAY trust the redirection URI without further checks.

Earlier assessment: The optional exception allowing a trusted signed/PAR request to bypass ordinary redirect checks is not selected. Even registered signed Request Objects must satisfy the same exact redirect policy. PAR is not offered; no weaker implicit trust is inferred from a valid request signature.

## rfc9700-b0395  (rfc9700; set aside as unselected-refresh-sender-constraint-alternative)
Heading: Recommendations

> Sender-constrained refresh tokens: the authorization server cryptographically binds the refresh token to a certain client instance, e.g., by utilizing [RFC8705] or [RFC9449].

Earlier assessment: This is the sender-constrained refresh-token alternative in a two-option replay defense. The selected implementation uses rotation with retained family state and revokes the family on valid reuse. It does not claim a DPoP/mTLS proof binding for refresh tokens.

## rfc9700-b0397  (rfc9700; set aside as unsupported-self-contained-refresh-token)
Heading: Recommendations

> Implementation note: The grant to which a refresh token belongs may be encoded into the refresh token itself. This can enable an authorization server to efficiently determine the grant to which a refresh token belongs, and by extension, all refresh tokens that need to be revoked. Authorization servers MUST ensure the integrity of the refresh token value in this case, for example, using signatures.

Earlier assessment: The conditional integrity rule for grant information encoded inside a refresh token is not selected. Refresh values are opaque independent random strings, while client/scope/resource/family state is stored server-side under an exact digest lookup. Generic refresh forgery and entropy protections remain separately applicable and tested.

## rfc9700-b0398  (rfc9700; set aside as optional-application-security-event-policy)
Heading: Recommendations

> Authorization servers MAY revoke refresh tokens automatically in case of a security event, such as:

Earlier assessment: Automatic revocation for an application security event is permitted. The library provides explicit family revocation and reuse handling but does not claim a universal password-change/logout event integration for applications that have not configured such a lifecycle.

## rfc9700-b0420  (rfc9700; set aside as unselected-web-message-response-mode)
Heading: Recommendations

> When comparing client receiver origins against pre-registered origins, authorization servers MUST utilize exact string matching as described in [iuv_countermeasures]. Authorization servers MUST send postMessages to trusted client receiver origins, as shown in the following, non-normative example:

Earlier assessment: No postMessage/web-message authorization response transport is offered. The service uses query, fragment or form_post according to its declared profile, with exact registered redirect matching. Conditional initiator/receiver origin validation for in-browser messages is not an implemented feature or a reason to use wildcard origins.

## rfc9700-b0421  (rfc9700; set aside as unselected-web-message-response-mode)
Heading: Recommendations

> Wildcard origins like "*" in postMessage MUST NOT be used, as attackers can use them to leak a victim's in-browser message to malicious origins. Both measures contribute to the prevention of leakage of authorization codes and access tokens (see [insufficient_uri_validation]).

Earlier assessment: No postMessage/web-message authorization response transport is offered. The service uses query, fragment or form_post according to its declared profile, with exact registered redirect matching. Conditional initiator/receiver origin validation for in-browser messages is not an implemented feature or a reason to use wildcard origins.

## rfc9700-b0422  (rfc9700; set aside as unselected-web-message-response-mode)
Heading: Recommendations

> Clients MUST prevent injection of in-browser messages on the client receiver endpoint. Clients MUST utilize exact string matching to compare the initiator origin of an in-browser message with the authorization server origin, as shown in the following, non-normative example:

Earlier assessment: No postMessage/web-message authorization response transport is offered. The service uses query, fragment or form_post according to its declared profile, with exact registered redirect matching. Conditional initiator/receiver origin validation for in-browser messages is not an implemented feature or a reason to use wildcard origins.

## rfc9700-b0423  (rfc9700; set aside as unselected-web-message-response-mode)
Heading: Recommendations

> Since in-browser communication flows only apply a different communication technique (i.e., postMessage instead of HTTP redirect), all measures protecting the authorization response listed in [rec_redirect] MUST be applied equally.

Earlier assessment: No postMessage/web-message authorization response transport is offered. The service uses query, fragment or form_post according to its declared profile, with exact registered redirect matching. Conditional initiator/receiver origin validation for in-browser messages is not an implemented feature or a reason to use wildcard origins.

