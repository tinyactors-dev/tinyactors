#!/bin/sh
# Clients stream: assessments of the client-side claims, built as client charts
# in the lab's world. Run from the project directory: sh work/clients-assess.sh
set -e
A="python3 scripts/assess.py"
M=scenarios/lab-mcp-client.xml
O=scenarios/lab-oauth-client.xml
R=scenarios/lab-relying-party.xml
T=scenarios/tokens-lab.xml
MC=charts/mcp-client.scxml
OC=charts/oauth-client.scxml

# ---- MCP clients ----
$A --claims mcp-as-discovery-b0008 mcp-as-discovery-b0009 mcp-as-discovery-b0010 mcp-as-discovery-b0011 mcp-as-discovery-b0012 \
 --reason "The MCP client discovers its authorization server's metadata at each well-known URL in the MCP order: for an issuer with a path, OAuth metadata with path insertion, OpenID Connect discovery with path insertion, then with the path appended; without a path, OAuth then OpenID Connect. The first that answers with metadata is used; a server found at none is refused." \
 --impl $MC#discover $MC#adoptMetadata --applicability mcp-client \
 --tests $M#mcp-as-discovery-path $M#mcp-as-discovery-root $M#mcp-challenge-discovery

$A --claims mcp-auth-b0020 \
 --reason "An agent whose MCP server runs over STDIO does not follow the authorization specification: the local server is started through the platform with the credentials of the agent's environment, and no metadata, registration or authorization request is made." \
 --impl $MC#stdio lab/devices.mjs --applicability mcp-client --tests $M#mcp-stdio

$A --claims mcp-auth-b0038 mcp-auth-b0039 \
 --reason "Scope selection: the scope of the 401 challenge's WWW-Authenticate header; without it, every scope of the protected resource metadata's scopes_supported; without either, the scope parameter is omitted." \
 --impl $MC#adoptMetadata $MC#calling --applicability mcp-client --tests $M#mcp-scope-selection

$A --claims mcp-auth-b0040 mcp-auth-b0041 mcp-auth-b0042 mcp-security-b0012 \
 --reason "Authorization and token requests carry the resource parameter, the canonical URI of the MCP server the token is for (lowercase scheme and host, no default port, fragment or trailing slash), computed from the server URL the agent was asked to call." \
 --impl $MC#authorize $MC#exchange $MC#idle --applicability mcp-client --tests $M#mcp-resource-indicator

$A --claims mcp-auth-b0049 mcp-auth-b0050 oauth21-13-b0421 rfc6750-b0166 \
 --reason "The access token goes in the Authorization header of every request to the MCP server and never in a query string; it is sent only to the server it was issued for (a session asked to call another server refuses without a request), and the person's browser never receives a token." \
 --impl $MC#calling $MC#ready lab/processors.mjs --applicability mcp-client --tests $M#mcp-bearer

$A --claims mcp-auth-b0051 \
 --reason "The refresh token stays in the agent's actor and travels only to the token endpoint of the validated metadata, over TLS whose certificate chain the client processor checks; it never reaches the browser or the resource." \
 --impl $MC#refreshing $MC#exchange lab/processors.mjs --applicability mcp-client --tests $M#mcp-refresh-confidential $M#mcp-bearer

$A --claims mcp-auth-b0052 mcp-registration-b0013 mcp-registration-b0029 rfc7591-b0145 rfc7591-b0150 \
 --reason "Without pre-registered client information or Client ID Metadata Document support, the agent registers dynamically at the registration endpoint: a public client asking for the authorization_code and refresh_token grants, application_type web for a remote agent, with its software_id (the same for every instance) and the software_version of its release." \
 --impl $MC#dynamicRegistration $MC#register --applicability mcp-client --tests $M#mcp-dynamic-registration

$A --claims mcp-auth-b0053 \
 --reason "The agent adds offline_access to the requested scope when the authorization server's metadata lists it in scopes_supported." \
 --impl $MC#validateMetadata --applicability mcp-client --tests $M#mcp-offline-access

$A --claims mcp-auth-b0054 \
 --reason "The agent never assumes a refresh token: a token response without one is accepted, and when that access token expires the agent authorizes again instead of refreshing." \
 --impl $MC#calling $MC#exchange --applicability mcp-client --tests $M#mcp-no-refresh-assumed

$A --claims mcp-auth-b0061 \
 --reason "Step-up: a 403 insufficient_scope challenge starts a new authorization for the union of the scopes requested before and the challenge's scope, so earlier permissions are kept; the call then succeeds and earlier tools keep working." \
 --impl $MC#calling --applicability mcp-client --tests $M#mcp-step-up

$A --claims mcp-registration-b0011 mcp-registration-b0026 \
 --reason "Client information pre-registered for an authorization server (a client_id hardcoded for it) is used first, and nothing is registered." \
 --impl $MC#register --applicability mcp-client --tests $M#mcp-preregistered

$A --claims mcp-registration-b0012 \
 --reason "When the authorization server advertises client_id_metadata_document_supported, the agent uses the URL of its Client ID Metadata Document as client_id (before dynamic registration); the server fetches the document from the agent and the flow completes." \
 --impl $MC#register charts/client-metadata-document.scxml#publishing --applicability mcp-client --tests $M#mcp-cimd

$A --claims mcp-registration-b0014 mcp-registration-b0027 \
 --reason "With no pre-registration, no metadata document support and no registration endpoint, the agent shows the person a form for the client information of a client they registered themselves, and uses what they enter." \
 --impl $MC#askClientInformation $MC#register --applicability mcp-client --tests $M#mcp-ask-person

$A --claims mcp-registration-b0028 \
 --reason "A native agent (a local app on a device) registers with application_type native." \
 --impl $MC#dynamicRegistration --applicability native-application --tests $M#native-registration

$A --claims mcp-security-b0016 mcp-security-b0017 \
 --reason "Authorization server metadata, OAuth or OpenID Connect, without code_challenge_methods_supported (or without S256) makes the agent refuse to proceed: no registration or authorization request follows." \
 --impl $MC#validateMetadata --applicability mcp-client --tests $M#mcp-pkce-required

$A --claims rfc7591-b0266 \
 --reason "Members of the registration response the client does not understand are ignored: it takes the client_id (and a secret) only, and proceeds." \
 --impl $MC#dynamicRegistration --applicability mcp-client --tests $M#mcp-registration-extensions

# ---- Protected resource and authorization server metadata, as a client ----
$A --claims rfc9728-b0079 rfc9728-b0080 \
 --reason "Protected resource metadata, fetched from the challenge's resource_metadata URL or from the well-known URL built from the resource, is used only when its resource is identical to the URL the client called; otherwise its data is not used." \
 --impl $MC#protectedResourceMetadata $MC#adoptMetadata --applicability mcp-client --tests $M#prm-validation $M#mcp-challenge-discovery

$A --claims rfc9728-b0118 \
 --reason "An impersonator publishing metadata that claims another protected resource's identifier is refused: the resource value must exactly match the resource the request was made for." \
 --impl $MC#adoptMetadata --applicability mcp-client --tests $M#prm-impersonation

$A --claims rfc9728-b0109 rfc9728-b0110 rfc9728-b0111 rfc9728-b0112 \
 --reason "The resource value is compared after JSON escapes are removed (JSON parsing), code point by code point, with no Unicode normalization: an escaped equal string is accepted, an NFKC-equal or combining-character variant is refused." \
 --impl $MC#adoptMetadata --applicability mcp-client --tests $M#prm-string-comparison

$A --claims rfc8414-b0121 \
 --reason "The client compares the issuer of authorization server metadata as a JSON string: escapes removed, code point equality, no normalization; a normalization-equal issuer is another issuer and its metadata is not used." \
 --impl $MC#validateMetadata --applicability mcp-client --tests $M#as-metadata-string-comparison

$A --claims rfc9728-b0117 \
 --reason "The client processor checks the TLS certificate chain (trusted root, name, revocation) before sending a protected resource metadata request; a DNS hijacker without a certificate for the host gets no request." \
 --impl lab/processors.mjs $MC#protectedResourceMetadata --applicability mcp-client --tests $M#prm-tls

$A --claims rfc8414-b0139 \
 --reason "The authorization server's certificate is checked when its metadata is requested; a hijacked name is refused before any request." \
 --impl lab/processors.mjs $MC#discover --applicability mcp-client --tests $M#as-metadata-tls

$A --claims rfc9728-b0126 \
 --reason "SSRF: URLs taken from protected resource metadata are requested only at public addresses over https; an authorization server whose name resolves to an internal address (169.254.169.254, 10.x) is never requested." \
 --impl lab/processors.mjs $MC#adoptMetadata $MC#discover --applicability mcp-client --tests $M#prm-ssrf

$A --claims rfc9728-b0103 \
 --reason "A new 401 challenge naming the protected resource metadata makes the agent fetch and validate it again and use its new values, here a different authorization server, to authorize again." \
 --impl $MC#calling $MC#protectedResourceMetadata $MC#register --applicability mcp-client --tests $M#prm-refetch

$A --claims rfc9728-b0082 \
 --reason "Signed protected resource metadata is used only when signed by a key of an issuer the client trusts (the key from that issuer's JWKS) and its signature validates; its values then take precedence and are validated like plain ones. An untrusted issuer or a bad signature is an error." \
 --impl $MC#signedMetadata $MC#decodeSigned $MC#signerKeys $MC#checkSigned $MC#adoptMetadata --applicability mcp-client --tests $M#prm-signed

# ---- Bearer token senders and TLS ----
$A --claims oauth21-13-b0422 oauth21-13-b0423 oauth21-17-b0438 rfc6750-b0167 rfc6750-b0168 rfc6750-b0155 \
 --reason "Bearer tokens travel over https only, and the client processor validates the certificate chain, including the certificate revocation list, before sending a request: a DNS hijacker or a revoked certificate gets no request and no token; an http server is refused before any request. (Token encryption is the authorization server's measure for clients that may not observe tokens; this client may.)" \
 --impl lab/processors.mjs $MC#calling $MC#idle --applicability oauth-client --tests $M#bearer-tls

$A --claims oauth21-13-b0363 rfc6750-b0077 rfc6750-b0091 \
 --reason "A client that has the Authorization header uses it, though the resource also accepts the token in form-encoded content or the query; the other methods are chosen only when the header is unavailable." \
 --impl $OC#signedIn $OC#chooseTransport --applicability oauth-client --tests $O#bearer-header-preferred $O#bearer-query

$A --claims oauth21-13-b0355 oauth21-13-b0357 oauth21-13-b0358 oauth21-13-b0360 oauth21-13-b0361 rfc6750-b0062 rfc6750-b0072 \
 --reason "A client without the header sends the token as access_token in single-part application/x-www-form-urlencoded content, with POST only, the other parameters separated by &; with GET it never uses this method." \
 --impl $OC#signedIn $OC#chooseTransport $OC#calling lab/processors.mjs --applicability oauth-client --tests $O#bearer-form-body $O#bearer-form-ascii

$A --claims oauth21-13-b0359 rfc6750-b0071 \
 --reason "Content that is not entirely ASCII is never sent with the token in form-encoded content: the call is refused before any request, or the query is used when allowed." \
 --impl $OC#signedIn $OC#chooseTransport lab/processors.mjs --applicability oauth-client --tests $O#bearer-form-ascii $O#bearer-query

$A --claims rfc6750-b0082 rfc6750-b0090 \
 --reason "Only when neither the header nor the content can carry it does the client put the token in the query, separated from the other parameters by &, with Cache-Control: no-store; the resource answers success with Cache-Control: private." \
 --impl $OC#chooseTransport $OC#calling lab/processors.mjs lab/agents.mjs --applicability oauth-client --tests $O#bearer-query

# ---- Clients of several authorization servers: mix-up ----
$A --claims oauth21-13-b0498 rfc9700-b0244 \
 --reason "For each authorization request the client stores the issuer it went to, bound to the browser session (the session's actor), and sends the code to that issuer's token endpoint only." \
 --impl $OC#begin $OC#exchange --applicability oauth-client --tests $O#mixup-issuer-binding $O#mixup-distinct-redirects

$A --claims oauth21-13-b0507 oauth21-13-b0508 oauth21-17-b0528 oauth21-17-b0529 rfc9700-b0252 rfc9700-b0253 rfc9700-b0107 \
 --reason "A client of several issuers registers a distinct redirect URI per issuer. Where the iss parameter is unavailable it checks that the response arrived at the redirect URI of the issuer the session went to and aborts on a mismatch: an attacking server forwarding the request to the honest one learns no code." \
 --impl $OC#awaitingCallback $OC#begin lab/world.mjs --applicability oauth-client --tests $O#mixup-distinct-redirects

$A --claims oauth21-13-b0511 oauth21-17-b0532 rfc9700-b0256 rfc9700-b0250 \
 --reason "The distinct redirect URI defense is chosen only when the server does not provide the iss parameter; otherwise the iss value is evaluated as RFC 9207 says, and a response naming another issuer is refused." \
 --impl $OC#begin $OC#awaitingCallback --applicability oauth-client --tests $O#mixup-iss-preferred

$A --claims rfc9207-b0045 \
 --reason "Local policy decides about responses without iss: a client configured to require it rejects them; one that accepts them signs in, relying on its distinct redirect URIs." \
 --impl $OC#awaitingCallback --applicability oauth-client --tests $O#iss-required-or-not

$A --claims rfc9207-b0047 \
 --reason "A client configured as not supporting RFC 9207 ignores the iss parameter, whatever its value, and relies on its distinct redirect URI." \
 --impl $OC#awaitingCallback $OC#begin --applicability oauth-client --tests $O#iss-unsupported-ignored

# ---- Browser-based applications ----
$A --claims oauth21-17-b0596 \
 --reason "A backend for frontend is a confidential client: it authenticates to the token endpoint (client_secret_basic) and uses the authorization code grant; without credentials it refuses to start; the browser holds only a session cookie and gets no token." \
 --impl $OC#idle $OC#exchange $OC#signedIn --applicability oauth-client --tests $O#bff-confidential

$A --claims oauth21-17-b0599 \
 --reason "A token-mediating backend is a confidential client of the authorization code grant; it hands its frontend the access token and never the refresh token; without credentials it refuses to start." \
 --impl $OC#idle $OC#signedIn --applicability oauth-client --tests $O#token-mediating-confidential

$A --claims oauth21-17-b0614 \
 --reason "No token is stored with cookies: the backend keeps tokens in its actor, the token-mediating frontend gets the access token in a response body, and the browsers' cookies hold session identifiers only." \
 --impl $OC#signedIn lab/world.mjs --applicability oauth-client --tests $O#browser-token-storage

$A --claims oauth21-17-b0610 oauth21-17-b0611 \
 --reason "In-browser communication by web message: the authorization server posts the response only to the origin of the registered redirect URI (never *), the browser delivers it only to that origin, and the client takes messages only from the authorization server's origin, compared exactly, then applies every check of a redirect response." \
 --impl $OC#awaitingCallback gateway.mjs --applicability oauth-client --tests $T#web-message-both-ends

$A --claims rfc9068-b0082 \
 --reason "The client treats the access token as opaque: it never decodes it (no JWT effect), and it works unchanged when the server switches to opaque handles." \
 --impl $OC#calling $OC#exchange --applicability oauth-client --tests $O#opaque-access-token

$A --claims oidc-core-b0549 \
 --reason "The client passes its Request Object (with the Claims it requests) by reference at a registered request_uri of 256 random bits; it serves it to the authorization server only, once, and removes it after use or after a minute." \
 --impl $OC#challengeHash $OC#awaitingCallback lab/world.mjs --applicability relying-party --tests $O#request-uri-confidential $O#request-uri-removed

$A --claims oauth21-13-b0464 oauth21-17-b0484 \
 --reason "The provider's login service protects people's passwords against guessing: after five wrong passwords the account is locked for fifteen minutes, whatever password comes next, while others sign in normally." \
 --impl lab/world.mjs --applicability authorization-server --tests $O#credential-guessing

# ---- Native apps ----
$A --claims oauth21-13-b0523 oauth21-17-b0546 oauth21-13-b0526 oauth21-17-b0549 oauth21-13-b0527 oauth21-17-b0550 \
 --reason "A native agent opens the authorization request through its platform in an external user agent, the default system browser where no in-app tab exists; the person signs in there, never in the app, and the response comes back to the app at its redirect URI." \
 --impl $MC#sendRequest $MC#openNative lab/devices.mjs --applicability native-application --tests $M#native-external-agent

$A --claims oauth21-13-b0528 oauth21-17-b0551 \
 --reason "Where the platform supports in-app browser tabs, the request opens in one, which shares the browser's cookies." \
 --impl $MC#openNative lab/devices.mjs --applicability native-application --tests $M#native-in-app-tab

$A --claims oauth21-13-b0533 oauth21-17-b0556 \
 --reason "Where the operating system has verified the app's claim on an https link, the app uses that claimed https redirect URI over its private-use scheme; the OS hands the response to the app without the network." \
 --impl $MC#platformCapabilities lab/devices.mjs --applicability native-application --tests $M#native-claimed-https

$A --claims oauth21-13-b0544 oauth21-17-b0568 \
 --reason "The private-use URI scheme is the reverse of a domain name the app controls (lab.mobile.app for app.mobile.lab); the OS hands its URL to the app that registered it." \
 --impl $MC#platformCapabilities lab/devices.mjs --applicability native-application --tests $M#native-private-scheme

$A --claims oauth21-13-b0538 oauth21-17-b0561 oauth21-17-b0587 oauth21-13-b0540 oauth21-17-b0564 oauth21-17-b0585 oauth21-17-b0586 \
 --reason "A desktop agent without claimed links or schemes uses loopback: it opens the port only when the request starts and closes it once the response comes, binds the loopback interfaces of IPv4 and IPv6 only (unreachable from the network) and uses whichever is available, and names the IP literal, never localhost, in its redirect URI." \
 --impl $MC#listen $MC#closePort $MC#platformCapabilities lab/devices.mjs --applicability native-application --tests $M#native-loopback

# ---- Client ID Metadata Document publishers ----
$A --claims cimd-00-b0010 cimd-03-b0021 cimd-03-b0023 cimd-03-b0027 cimd-03-b0030 cimd-03-b0032 mcp-registration-b0015 mcp-registration-b0018 \
 --reason "The client publishes its Client ID Metadata Document with the client-metadata-document chart: at a short, stable https URL with a path and no query, naming exactly that URL as client_id, served with 200 and a JSON media type; a document with client_secret, client_secret_expires_at, private key members or another client_id, or a URL that is long, not https or carries a query, is never published." \
 --impl charts/client-metadata-document.scxml#check charts/client-metadata-document.scxml#publishing --applicability client-metadata-publisher \
 --tests $M#cimd-publish $M#cimd-publish-refused $M#cimd-fixed-content

$A --claims cimd-03-b0048 \
 --reason "The document's content comes from the publisher's configuration only: the request's query, headers, cookies and requester are not read, and the document is the same over time and across a restart." \
 --impl charts/client-metadata-document.scxml#publishing --applicability client-metadata-publisher --tests $M#cimd-fixed-content

# ---- OpenID relying party ----
$A --claims oidc-discovery-b0023 \
 --reason "A relying party configured with the issuer skips issuer discovery and fetches the provider configuration directly." \
 --impl charts/rp-discovery.scxml#idle --applicability relying-party --tests $R#rp-issuer-known

$A --claims oidc-discovery-b0030 \
 --reason "The identifier form carries a CSRF token bound to the session; a submission without it is refused and discovery does not start." \
 --impl charts/rp-discovery.scxml#token charts/rp-discovery.scxml#askIdentifier --applicability relying-party --tests $R#rp-identifier-csrf

$A --claims oidc-discovery-b0031 \
 --reason "Issuer discovery is a GET to the host's WebFinger endpoint with the normalized resource and rel http://openid.net/specs/connect/1.0/issuer; the issuer link names the provider used." \
 --impl charts/rp-discovery.scxml#webfinger --applicability relying-party --tests $R#rp-webfinger

$A --claims oidc-discovery-b0036 oidc-discovery-b0038 oidc-discovery-b0042 oidc-discovery-b0044 oidc-discovery-b0051 oidc-discovery-b0069 \
 --reason "Identifier normalization: e-mail-like input is an acct URI at its host (without RFC 5322 quoted strings, comments or display names; an inner @ percent-encoded); input without a scheme is an https URL; a scheme with a rootless path is used as that URI; fragments are removed; input without an authority is refused; XRIs, a type this relying party has no extension for, are refused." \
 --impl charts/rp-discovery.scxml#askIdentifier --applicability relying-party \
 --tests $R#rp-identifier-normalization $R#rp-identifier-authority $R#rp-identifier-types

$A --claims oidc-discovery-b0137 \
 --reason "The provider configuration request checks the TLS certificate (trusted root, name, revocation): a hijacked provider name gets no request." \
 --impl charts/rp-discovery.scxml#configuration lab/processors.mjs --applicability relying-party --tests $R#rp-configuration-tls

$A --claims oidc-discovery-b0138 \
 --reason "The configuration is used only when its issuer exactly matches the issuer it was fetched for, and the ID tokens must name that issuer too (oidc-rp's ID token validation): an impersonating configuration or an ID token with another iss is refused." \
 --impl charts/rp-discovery.scxml#configuration charts/oidc-rp-id-token.scxml --applicability relying-party --tests $R#rp-configuration-issuer

$A --claims oidc-core-b0283 oidc-core-b0284 oidc-core-b0285 \
 --reason "The relying party validates an Implicit Flow response: it must conform to the response type's encoding (in the fragment, with access_token and token_type for id_token token), carry this session's state and the issuer's iss; otherwise it is refused." \
 --impl charts/oidc-rp.scxml#awaitingCallback charts/oidc-rp.scxml#validateResponse --applicability relying-party \
 --tests $R#rp-implicit $R#rp-implicit-conformance $R#rp-implicit-oauth

$A --claims oidc-core-b0286 oidc-core-b0301 oidc-core-b0303 \
 --reason "The Implicit Flow's ID token is validated as in the code flow: signature by the provider's keys with the header's algorithm (an unsigned or altered token is refused), audience, expiry, issuer." \
 --impl charts/oidc-rp.scxml#frontToken charts/oidc-rp-id-token.scxml --applicability relying-party --tests $R#rp-implicit $R#rp-implicit-id-token

$A --claims oidc-core-b0304 \
 --reason "The ID token's nonce must be the one the request sent; a replayed response is refused." \
 --impl charts/oidc-rp.scxml#frontToken charts/oidc-rp-id-token.scxml charts/oidc-rp.scxml#signedIn --applicability relying-party --tests $R#rp-implicit-nonce $R#rp-implicit-replay

$A --claims oidc-core-b0287 oidc-core-b0289 oidc-core-b0293 \
 --reason "With an access token from the authorization endpoint, the left half of its SHA-256 must equal the ID token's at_hash, or the response is refused; with response_type id_token there is no access token to validate." \
 --impl charts/oidc-rp.scxml#accessHash charts/oidc-rp.scxml#accessHashCompute --applicability relying-party \
 --tests $R#rp-implicit-at-hash $R#rp-implicit-id-token-only $R#rp-implicit

$A --claims oidc-core-b0409 oidc-core-b0410 \
 --reason "UserInfo is requested with GET and the access token as a Bearer token in the Authorization header." \
 --impl charts/oidc-rp.scxml#userinfo --applicability relying-party --tests $R#rp-userinfo-request

$A --claims oidc-core-b0416 oidc-core-b0423 \
 --reason "The UserInfo response is validated: a sub that is not the ID token's makes it unused; a signed response's issuer, audience and signature are checked." \
 --impl charts/oidc-rp.scxml#userinfo charts/oidc-rp.scxml#userinfoSigned --applicability relying-party --tests $R#rp-userinfo-sub $R#rp-userinfo-signed

$A --claims oidc-core-b0427 \
 --reason "A signed UserInfo response (application/jwt) is validated with the provider's keys before use; one whose signature does not verify is not used." \
 --impl charts/oidc-rp.scxml#userinfoSigned --applicability relying-party --tests $R#rp-userinfo-signed

$A --claims rfc9207-b0054 \
 --reason "An authorization response carrying several issuer identifiers (the iss parameter and the ID token's iss) is rejected when they do not match: both must equal the issuer the request went to, and a response whose ID token names another issuer is refused though its signature verifies." \
 --impl charts/oidc-rp.scxml#validateResponse charts/oidc-rp-id-token.scxml --applicability relying-party --tests $R#rp-configuration-issuer
