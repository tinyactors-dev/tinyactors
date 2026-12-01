#!/bin/sh
# Tokens stream: assessments for the token-side optional features. Run from the
# project directory: sh work/tokens-assess.sh
set -e
A="python3 scripts/assess.py"
F=scenarios/tokens-features.xml
L=scenarios/tokens-lab.xml

$A --claims oauth21-13-b0330 oauth21-17-b0345 rfc9700-b0395 \
 --reason "Sender-constrained refresh tokens by DPoP (feature dpop-refresh-binding, on in complete): the token chart checks a DPoP proof (dpop+jwt, RS256, public RSA jwk, htm/htu of the token endpoint, iat within 60 s, signature by the header key, jti used once) and binds the issued refresh token to the key's RFC 7638 thumbprint (cnf.jkt); refreshing needs a proof by the same key. The gateway passes only the DPoP header (a form field cannot stand in), and metadata advertises dpop_signing_alg_values_supported. A strict profile ignores the header." \
 --impl charts/token.scxml#dpopPolicy charts/token.scxml#dpopDecode charts/token.scxml#dpopReplay charts/token.scxml#refreshValidate protocol/policy.js gateway.mjs \
 --tests $F#dpop-refresh-binding $L#lab-dpop-header

$A --claims oauth21-13-b0332 oauth21-17-b0347 rfc9700-b0397 \
 --reason "Self-contained refresh tokens (feature self-contained-refresh-tokens): the refresh token encodes its grant, client and expiry in a JWS typed rt+jwt signed by the issuer; its signature, type, issuer and client are verified before any store lookup, so a token with a changed grant is refused without touching state, and the stored record must belong to the encoded grant. No other token of the issuer can stand in for it. Retired signing keys are kept for the refresh lifetime (maintenance-cycle) so integrity checks survive key rotation. Strict profiles keep opaque random refresh tokens." \
 --impl charts/token.scxml#refreshIntegrity charts/token.scxml#verifyRefresh charts/token.scxml#signRefresh charts/maintenance-cycle.scxml#maintain protocol/policy.js \
 --tests $F#self-contained-refresh-tokens

$A --claims oauth21-13-b0336 oauth21-17-b0351 rfc9700-b0398 \
 --reason "Automatic revocation on a security event (feature security-event-revocation): the security-event chart takes a password change, an account compromise or a logout for a subject and revokes every refresh token family of that subject (paged list, compare-and-swap per family, re-read on conflict), which also stops their access tokens; grant-management raises the logout event when the owner signs out. Other owners are untouched; a strict profile revokes nothing automatically." \
 --impl charts/security-event.scxml#policy charts/security-event.scxml#revoke charts/grant-management.scxml#logoutEvent \
 --tests $F#security-event-revocation

$A --claims oauth21-13-b0446 oauth21-13-b0447 oauth21-17-b0462 oauth21-17-b0463 rfc9700-b0112 rfc7636-b0154 \
 --reason "The PKCE exception for confidential OpenID clients that use the nonce (feature pkce-nonce-alternative): the authorization endpoint accepts a code request without a challenge only from a confidential client asking for openid with a nonce, and records the omission; the token endpoint then redeems that code only without a code_verifier (a verifier for a challenge-free code is a downgrade and fails), reverting to OAuth 2.0 for that client. Public clients, requests without a nonce or without openid, and every client of a strict profile still need S256." \
 --impl charts/authorize.scxml#validatePKCE charts/token.scxml#pkceOmitted protocol/policy.js \
 --tests $F#pkce-nonce-alternative

$A --claims oauth21-17-b0471 \
 --reason "Plain PKCE for clients still migrating (feature pkce-plain-migration): a client the deployment lists in plainPkceClients may send a plain challenge, redeemed with the verifier itself; its refresh tokens get an extended 90-day lifetime (30 for S256) while plain is supported, and metadata lists plain beside S256. Unlisted clients and strict profiles refuse plain." \
 --impl charts/authorize.scxml#validatePKCE charts/token.scxml#pkcePlain charts/token.scxml#createFamily protocol/policy.js gateway.mjs \
 --tests $F#pkce-plain-migration

$A --claims rfc9068-b0046 rfc9068-b0055 rfc9068-b0056 \
 --reason "RFC 9068 optional claims (features access-token-authentication-claims, access-token-authorization-attributes): access tokens carry acr and the verified auth_time of the authorization response, unchanged across refreshes since they come from the stored grant; and the owner's groups, roles and entitlements from the application's account-attributes record, encoded as RFC 7643 SCIM multi-valued attributes (value, display, type, \$ref, primary only). Client credentials tokens carry neither; strict profiles issue neither." \
 --impl charts/token.scxml#signAccess charts/token.scxml#authorizationAttributes protocol/policy.js \
 --tests $F#access-token-claims

$A --claims rfc7662-b0073 rfc7662-b0076 rfc7662-b0077 rfc7662-b0084 rfc7662-b0085 \
 --reason "Optional introspection members (feature introspection-optional-members): active answers carry iat, nbf (when the token has one) and jti of access tokens, the owner's human-readable username (the SCIM userName of the account record), and one service-specific member with a collision-resistant URN name (urn:corpo:introspection:grant_expires), which is not meant for use across domains and so needs no registration. Strict profiles answer with the registered members only." \
 --impl charts/introspect.scxml#account charts/introspect.scxml#introspected protocol/policy.js \
 --tests $F#introspection-members

$A --claims rfc7662-b0048 rfc7662-b0086 \
 --reason "Introspection context and per-resource views (features introspection-context, introspection-resource-views): a caller may name the resource it protects, and a token not issued for it is inactive there; other unknown parameters are ignored. A protected resource configured with a narrower view (introspectionScopeViews) sees only the scopes relevant to it. Strict profiles ignore the parameter and apply no view." \
 --impl charts/introspect.scxml#context protocol/policy.js protocol/parameters.xml \
 --tests $F#introspection-context-and-views

$A --claims rfc7662-b0087 rfc7662-b0167 \
 --reason "The protected resource caches the token state it obtained (feature resource-introspection-cache): active answers are kept for resourceCacheSeconds and never past the token's exp; within the period a revocation is not seen (the liveness trade-off), after it the state is asked again. Strict profiles keep no cache." \
 --impl charts/resource.scxml#cacheKey charts/resource.scxml#cacheLookup charts/resource.scxml#cacheStore \
 --tests $F#resource-cache --applicability resource-server

$A --claims oauth21-13-b0412 oauth21-17-b0428 \
 --reason "Encrypted access tokens (feature access-token-encryption): where the resource server registered an encryption key and algorithms (resourceEncryption), the signed access token is encrypted to it as a nested JWT (RSA-OAEP-256, A256GCM, cty JWT), so the client receives a JWE whose contents it cannot read. Strict profiles issue signed tokens only." \
 --impl charts/token.scxml#encryptAccess protocol/policy.js \
 --tests $F#access-token-encryption

$A --claims rfc9068-b0069 \
 --reason "The resource server decrypts an encrypted access token with the key and the algorithms it registered (any other algorithms are refused) and verifies the signed token inside; once encryption is negotiated it rejects tokens that are only signed, and it refuses a JWE where none was negotiated. Introspection and revocation decrypt the same way." \
 --impl charts/access-check.scxml#format charts/access-check.scxml#decrypt charts/introspect.scxml#decryptToken charts/revoke.scxml#decryptToken protocol/policy.js \
 --tests $F#access-token-encryption --applicability resource-server

$A --claims rfc7009-b0084 rfc7009-b0085 \
 --reason "JSONP revocation (feature revocation-jsonp): the gateway accepts GET /revoke with a callback parameter, and the revoke chart answers with application/javascript that calls the callback with nothing on success and with the error object otherwise; a callback that is not the qualified name of a function is refused without a script. Strict profiles answer 405 to GET." \
 --impl charts/revoke.scxml#validate charts/revoke.scxml#inactive protocol/policy.js gateway.mjs protocol/parameters.xml \
 --tests $L#revocation-jsonp

$A --claims rfc9700-b0196 \
 --reason "The fragment guard (feature fragment-reattachment-guard): query-mode authorization redirects end with the empty fragment #_, so a browser cannot reattach the request URL's fragment to the redirect; strict profiles add none." \
 --impl protocol/policy.js charts/authorize.scxml#authorized \
 --tests $F#fragment-guard $L#lab-fragment-guard

$A --claims oauth21-13-b0438 \
 --reason "A claimed https redirect as a native app's identity (feature claimed-https-identity): a native client whose redirects are all https URLs, which the platform delivers only to the app owning the domain, is accepted as identified like a web client, so its earlier consent is reused; strict profiles ask again." \
 --impl protocol/policy.js charts/authorize.scxml#consentPolicy \
 --tests $F#claimed-https-identity

$A --claims oauth21-13-b0153 oauth21-17-b0165 \
 --reason "Another authentication method beside the secrets (private_key_jwt, feature jwt-client-authentication): the client's registration record names its token_endpoint_auth_method, and client authentication accepts only that method for it: a private_key_jwt client authenticates with its signed assertion (audience the issuer identifier), never with a secret, and a secret client never with an assertion. Strict profiles refuse to register private_key_jwt." \
 --impl charts/client-auth.scxml protocol/policy.js \
 --tests $F#other-authentication-methods

$A --claims rfc9207-b0041 \
 --reason "Beside the iss authorization response parameter, the issuer identifier reaches clients by other mechanisms: the protected resource's 401 challenge names its RFC 9728 metadata, which lists the authorization server's issuer, and the RFC 8414 and OpenID discovery documents carry it." \
 --impl gateway.mjs charts/resource.scxml#unauthorized \
 --tests $L#issuer-other-mechanisms

$A --claims rfc9700-b0420 rfc9700-b0421 \
 --reason "Authorization responses by web message (feature web-message, response_mode=web_message): the response is posted only to the origin of the redirect URI, which was compared with the registered ones by exact string matching, never to *; a redirect URI that does not match gets no message at all. Strict profiles neither list nor accept the mode." \
 --impl protocol/policy.js charts/authorize.scxml#validateResponseType gateway.mjs \
 --tests $L#web-message-server $L#web-message-strict

$A --claims rfc9700-b0142 \
 --reason "Both ends of the web message are verified: the authorization server targets the registered origin only, and the client chart takes an authorization message only from the authorization server's origin, compared exactly." \
 --impl protocol/policy.js charts/authorize.scxml#validateResponseType charts/oauth-client.scxml#awaitingCallback gateway.mjs \
 --tests $L#web-message-server $L#web-message-both-ends $L#web-message-strict

$A --claims rfc9700-b0422 \
 --reason "The client chart (oauth-client) refuses a message whose origin is not exactly the authorization server's origin (another site, a look-alike host, plain http), so injected messages are never processed." \
 --impl charts/oauth-client.scxml#awaitingCallback \
 --tests $L#web-message-both-ends --applicability oauth-client

$A --claims rfc9700-b0423 \
 --reason "A web message accepted from the right origin is handed to the same callback handling as a redirect response: state bound to the session, the iss mix-up check, error handling and the PKCE-bound code exchange all apply equally." \
 --impl charts/oauth-client.scxml#awaitingCallback charts/oauth-client.scxml#exchange \
 --tests $L#web-message-same-protections --applicability oauth-client

$A --claims oauth21-13-b0055 oauth21-17-b0056 \
 --reason "The client chart never parses its access token: it stores the token response and sends access_token as an opaque string; in the lab it works unchanged when the authorization server's access tokens are opaque handles." \
 --impl charts/oauth-client.scxml#exchange charts/oauth-client.scxml#calling \
 --tests $L#client-opaque-token --applicability oauth-client

$A --claims rfc6750-b0049 \
 --reason "The client chart sends the access token in the Authorization header only; the observed resource request carries no access_token in the query or the body." \
 --impl charts/oauth-client.scxml#calling \
 --tests $L#client-one-bearer-method --applicability oauth-client

$A --claims oauth21-17-b0140 \
 --reason "A client application of two authorization servers (one oauth-client actor per browser session, remembering the issuer it asked): a response naming another issuer is refused as a mix-up, and a response delivered to another browser than the one that sent the request is not processed (no session, or a state of another session)." \
 --impl charts/oauth-client.scxml#awaitingCallback \
 --tests $L#client-two-servers $L#client-mix-up-two-servers --applicability oauth-client

$A --claims oauth21-17-b0136 \
 --reason "The client chart customizes a request through state, not the redirect URI: a local page to return to is appended to the random state, comes back with the response and is where the person lands; the redirect URI never varies." \
 --impl charts/oauth-client.scxml#idle charts/oauth-client.scxml#begin \
 --tests $L#client-state-customization --applicability oauth-client
