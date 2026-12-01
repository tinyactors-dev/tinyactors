#!/bin/sh
# The oidc workstream's assessments (OpenID Connect Core 1.0). Run from the project
# directory after the stages in work/oidc-stages.json have written their evidence.
set -e
A="python3 scripts/assess.py"

# ---- Claims: scope values, the address Claim, the claims parameter, languages (OIDC Core 5) ----
$A --applicability openid-provider --claims oidc-core-b0434 oidc-core-b0435 oidc-core-b0436 oidc-core-b0437 \
  --reason "The profile, email, address and phone scope values release the Standard Claims the End-User's record holds: from UserInfo when an access token is issued, in the ID token otherwise (policy scopeClaimNames, oidcRelease, fixed at authorization in the authorize chart). A profile without those scopes releases the subject only." \
  --impl charts/authorize.scxml#releaseProfile charts/userinfo.scxml#released charts/oidc-issue.scxml#signIdentity charts/account.scxml#saveProfile protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-scope-claims
$A --applicability openid-provider --claims oidc-core-b0385 oidc-core-b0386 oidc-core-b0389 oidc-core-b0390 \
  --reason "The address Claim releases only the fields the End-User releases; without a formatted value one is composed from the components with newlines, so both represent the same address; multi-line values (CR LF or LF) are returned as held (policy addressClaim)." \
  --impl charts/authorize.scxml#releaseProfile protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-address-claim
$A --applicability openid-provider --claims oidc-core-b0445 oidc-core-b0447 oidc-core-b0451 oidc-core-b0453 oidc-core-b0455 oidc-core-b0458 oidc-core-b0460 oidc-core-b0462 oidc-core-b0464 oidc-core-b0468 oidc-core-b0470 \
  --reason "Behind the claims-parameter feature, the claims request's id_token and userinfo members add Claims to each destination; member values must be null or objects with a boolean essential and valid value/values (invalid_request otherwise); unknown members are ignored; absent Claims, Essential or not, are no error; Essential auth_time puts auth_time in the ID token. Off, the parameter is ignored and discovery says so." \
  --impl charts/authorize.scxml#validateClaims charts/authorize.scxml#releaseProfile charts/token.scxml#signIdentity charts/userinfo.scxml#released protocol/policy.js gateway.mjs \
  --tests scenarios/oidc-claims.xml#oidc-claims-parameter
$A --applicability openid-provider --claims oidc-core-b0463 oidc-core-b0465 oidc-core-b0466 \
  --reason "A Claim requested with value or values is returned only when equal to it (or one of them); a sub requested with another value fails the authentication with login_required (authorize released state, policy claimMatches, claimsSubjectAccepted)." \
  --impl charts/authorize.scxml#released protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-claims-values
$A --applicability openid-provider --claims oidc-core-b0452 \
  --reason "A claims request with a userinfo member and response_type id_token (no access token) is refused with invalid_request." \
  --impl charts/authorize.scxml#validateClaims protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-claims-userinfo-member
$A --applicability openid-provider --claims oidc-core-b0474 \
  --reason "An Essential acr whose value(s) the provider cannot meet (it performs context 0 only) is a failed authentication (access_denied); one it meets returns that acr; a Voluntary one never fails." \
  --impl charts/authorize.scxml#validateClaims protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-claims-acr
$A --applicability openid-provider --claims oidc-core-b0397 oidc-core-b0398 oidc-core-b0477 oidc-core-b0478 \
  --reason "Behind claims-languages, human-readable Claims are released in the language and script claims_locales or a tagged Claim Name asks for, under the tag's registered case; a Claim held in no requested language is returned with a language tag of its own language; non-human-readable Claims are never tagged (policy localizedClaim)." \
  --impl charts/authorize.scxml#releaseProfile protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-claims-languages

# ---- Aggregated and Distributed Claims (OIDC Core 5.6.2) ----
$A --applicability claims-provider --claims oidc-core-b0491 oidc-core-b0492 oidc-core-b0496 oidc-core-b0498 \
  --reason "The Claims Provider (claims-source chart, another issuer of the same charts) returns the Claims it holds as a JWT it signs, with its Issuer Identifier as iss and no sub." \
  --impl charts/claims-source.scxml#sign protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-claims-provider
$A --applicability claims-provider --claims oidc-core-b0493 oidc-core-b0494 \
  --reason "The Claims Provider's endpoint returns the Claims as application/jwt to the bearer of its access token (RFC 6750); a relying party reads a distributed source with the access token UserInfo gives." \
  --impl charts/claims-source.scxml#returned charts/claims-source.scxml#access charts/oidc-rp.scxml#sourceFetch gateway.mjs \
  --tests scenarios/oidc-claims.xml#oidc-claims-provider scenarios/oidc-claims.xml#oidc-aggregated-distributed scenarios/oidc-rp.xml#oidc-rp-distributed-claims
$A --applicability openid-provider --claims oidc-core-b0490 \
  --reason "Behind aggregated-claims, UserInfo names requested Claims held by Claims Providers in _claim_names and the sources (an aggregated JWT, or an endpoint and access token) in _claim_sources, omitting unrequested ones (policy claimSources)." \
  --impl charts/authorize.scxml#releaseProfile charts/userinfo.scxml#released protocol/policy.js \
  --tests scenarios/oidc-claims.xml#oidc-aggregated-distributed
$A --applicability openid-relying-party --claims oidc-core-b0495 \
  --reason "The relying party resolves each source, verifies its JWT with the Claims Provider's keys and merges the Claims named for it; a Claim a source does not return is simply not returned, with no error." \
  --impl charts/oidc-rp.scxml#claimSources charts/oidc-rp.scxml#sourceSignature protocol/policy.js \
  --tests scenarios/oidc-rp.xml#oidc-rp-distributed-claims

# ---- The Hybrid Flow at the provider (OIDC Core 3.3) ----
$A --applicability openid-provider --claims oidc-core-b0321 oidc-core-b0359 \
  --reason "The complete profile offers code id_token, code token and code id_token token: the code is saved, then oidc-issue returns the ID token (with c_hash) and/or access token in the fragment; an issuer whose profile does not offer them answers unsupported_response_type." \
  --impl charts/authorize.scxml#issue charts/authorize.scxml#save charts/oidc-issue.scxml#codeHash charts/oidc-issue.scxml#identityStep \
  --tests scenarios/oidc-hybrid.xml#oidc-hybrid-response-types
$A --applicability openid-provider --claims oidc-core-b0322 oidc-core-b0355 \
  --reason "A nonce is required for code id_token and code id_token token and optional for code token; the ID token carries the request's nonce." \
  --impl charts/authorize.scxml#scopeGranted charts/oidc-issue.scxml#signIdentity \
  --tests scenarios/oidc-hybrid.xml#oidc-hybrid-nonce scenarios/oidc-hybrid.xml#oidc-hybrid-response-types
$A --applicability openid-provider --claims oidc-core-b0357 \
  --reason "An ID token issued with an access token from the Authorization Endpoint carries at_hash." \
  --impl charts/oidc-issue.scxml#accessHash charts/oidc-issue.scxml#signIdentity \
  --tests scenarios/oidc-hybrid.xml#oidc-hybrid-at-hash
$A --applicability openid-provider --claims oidc-core-b0337 \
  --reason "Hybrid Flow error responses, including access_denied, go in the fragment; a query response mode is refused." \
  --impl charts/authorize.scxml#protocolError charts/authorize.scxml#validateResponseType protocol/policy.js \
  --tests scenarios/oidc-hybrid.xml#oidc-hybrid-errors
$A --applicability openid-provider --claims oidc-core-b0369 oidc-core-b0371 \
  --reason "The Token Endpoint's ID token for a Hybrid Flow code has the same iss, sub and authentication Claims as the front channel's (both from the authorization's released subject); its access token is a new one, different from the front channel's." \
  --impl charts/token.scxml#signIdentity charts/oidc-issue.scxml#signAccess \
  --tests scenarios/oidc-hybrid.xml#oidc-hybrid-token-endpoint scenarios/oidc-rp.xml#oidc-rp-token-endpoint-id-token
$A --applicability openid-relying-party --claims oidc-core-b0370 \
  --reason "The relying party validates the Token Endpoint's ID token of the Hybrid Flow as an Authorization Code Flow ID token and checks its iss and sub equal the front channel's." \
  --impl charts/oidc-rp.scxml#tokenIdentity charts/oidc-rp-id-token.scxml#clock \
  --tests scenarios/oidc-rp.xml#oidc-rp-token-endpoint-id-token scenarios/oidc-hybrid.xml#oidc-hybrid-token-endpoint

# ---- The relying party (charts/oidc-rp.scxml in the lab) ----
$A --applicability openid-relying-party --claims oidc-core-b0339 oidc-core-b0340 oidc-core-b0341 oidc-core-b0342 oidc-core-b0361 \
  --reason "The relying party validates a Hybrid Flow response: state and iss, the parameters the response type returns, in the fragment (Multiple Response Type Encoding, RFC 6749 4.2.2 and 10.12), then the ID token as the Implicit Flow's (signature with the provider's keys, iss, aud, exp, iat, nonce)." \
  --impl charts/oidc-rp.scxml#validateResponse charts/oidc-rp.scxml#frontToken charts/oidc-rp-id-token.scxml#verify protocol/policy.js \
  --tests scenarios/oidc-rp.xml#oidc-rp-hybrid-validation
$A --applicability openid-relying-party --claims oidc-core-b0344 oidc-core-b0347 oidc-core-b0351 \
  --reason "The relying party hashes the code and compares the left half with the ID token's c_hash; a swapped-in code is refused." \
  --impl charts/oidc-rp.scxml#codeHash charts/oidc-rp.scxml#codeHashCompute \
  --tests scenarios/oidc-rp.xml#oidc-rp-code-validation
$A --applicability openid-relying-party --claims oidc-core-b0343 oidc-core-b0244 \
  --reason "The relying party checks the access token against at_hash: required for code id_token token, and when the Token Endpoint's ID token carries one (the complete profile's id-token-at-hash)." \
  --impl charts/oidc-rp.scxml#accessHash charts/oidc-rp.scxml#tokenAccessHash charts/token.scxml#identityAccessHash \
  --tests scenarios/oidc-rp.xml#oidc-rp-access-token-validation
$A --applicability openid-relying-party --claims oidc-core-b0241 \
  --reason "A relying party that requested acr checks the asserted acr is one it finds appropriate and refuses the ID token otherwise." \
  --impl charts/oidc-rp-id-token.scxml#clock protocol/policy.js \
  --tests scenarios/oidc-rp.xml#oidc-rp-acr
$A --applicability openid-relying-party --claims oidc-core-b0230 oidc-core-b0137 \
  --reason "The relying party decrypts an encrypted ID token with its registered key and validates the signed token inside, rejects an unencrypted one when encryption was registered, and uses the inner JWS, or that JWS encrypted again to the provider's published key (which the provider decrypts), as id_token_hint." \
  --impl charts/oidc-rp-id-token.scxml#envelope charts/oidc-rp.scxml#hintStep charts/authorize.scxml#decryptHint \
  --tests scenarios/oidc-rp.xml#oidc-rp-encrypted-id-token
$A --applicability openid-relying-party --claims oidc-core-b0376 oidc-core-b0377 oidc-core-b0378 oidc-core-b0381 oidc-core-b0382 \
  --reason "Third-party initiated login: the issuer must be an https URL the client knows, login_hint is passed on, target_link_uri is followed only to the client's own pages (no open redirector), unknown parameters are ignored, and the client's login pages refuse framing (X-Frame-Options, frame-ancestors)." \
  --impl charts/oidc-rp.scxml#thirdParty charts/oidc-rp.scxml#challengeHash charts/oidc-rp.scxml#signedIn protocol/policy.js \
  --tests scenarios/oidc-rp.xml#oidc-third-party-login
$A --applicability openid-relying-party --claims oidc-core-b0613 oidc-core-b0615 oidc-core-b0616 oidc-core-b0617 oidc-core-b0618 oidc-core-b0619 oidc-core-b0620 oidc-core-b0622 \
  --reason "The relying party validates a Self-Issued ID token: iss https://self-issued.me (else as an OP's ID token), aud its redirect_uri, an RS256 signature with sub_jwk, sub the thumbprint of sub_jwk, exp, the request's nonce, and a nonce never seen before." \
  --impl charts/oidc-rp.scxml#siopDecode charts/oidc-rp.scxml#siopChecks charts/oidc-rp.scxml#siopThumbprint charts/oidc-rp.scxml#siopSignature charts/oidc-rp.scxml#siopTime charts/oidc-rp.scxml#siopReplay \
  --tests scenarios/oidc-rp.xml#oidc-self-issued-validation
$A --applicability openid-provider --claims oidc-core-b0816 \
  --reason "Behind token-response-binding, the Token Endpoint's ID token carries c_hash of the code it answers, and the relying party refuses an answer for another code: the mechanism the specification names for bindings that cannot bind token responses to requests." \
  --impl charts/token.scxml#identityCodeHash charts/oidc-rp.scxml#tokenCodeHash \
  --tests scenarios/oidc-rp.xml#oidc-token-response-binding scenarios/oidc-hybrid.xml#oidc-hybrid-token-endpoint

# ---- The Self-Issued OpenID Provider (OIDC Core 7) ----
$A --applicability self-issued-openid-provider --claims oidc-core-b0584 oidc-core-b0586 oidc-core-b0592 oidc-core-b0593 oidc-core-b0594 oidc-core-b0595 oidc-core-b0596 oidc-core-b0597 oidc-core-b0598 oidc-core-b0600 oidc-core-b0601 \
  --reason "The Self-Issued OP (self-issued chart) requires scope openid, response_type id_token and the redirect URI as client_id, accepts an optional registration object, an id_token_hint and a Request Object by value (never encrypted), returns the claims parameter's Claims in the ID token, ignores other parameters and refuses URLs over 2048 characters." \
  --impl charts/self-issued.scxml#validate charts/self-issued.scxml#requestObject charts/self-issued.scxml#hint charts/self-issued.scxml#consent protocol/policy.js \
  --tests scenarios/oidc-rp.xml#oidc-self-issued-request
$A --applicability self-issued-openid-provider --claims oidc-core-b0604 oidc-core-b0610 oidc-core-b0611 \
  --reason "The Self-Issued ID token carries the device key as a bare JWK in sub_jwk, its RFC 7638 thumbprint as sub, and every Claim returned; no access token is returned." \
  --impl charts/self-issued.scxml#key charts/self-issued.scxml#thumbprint charts/self-issued.scxml#sign \
  --tests scenarios/oidc-rp.xml#oidc-self-issued-response scenarios/oidc-jose.xml#oidc-self-issued-device-key

# ---- Pairwise subjects (OIDC Core 8) ----
$A --applicability openid-provider --claims oidc-core-b0630 oidc-core-b0635 oidc-core-b0636 oidc-core-b0637 \
  --reason "Behind pairwise-subjects, a pairwise client's sub is SHA-256 of its Sector Identifier, the local subject and a secret salt the provider keeps in its store: deterministic, distinct per sector, not reversible by anyone else; the ID tokens, UserInfo and id_token_hint use it." \
  --impl charts/authorize.scxml#pairwiseSalt charts/authorize.scxml#pairwiseHash charts/authorize.scxml#released \
  --tests scenarios/oidc-jose.xml#oidc-pairwise-subjects
$A --applicability openid-provider --claims oidc-core-b0631 oidc-core-b0632 oidc-core-b0633 \
  --reason "The Sector Identifier is the host of the https sector_identifier_uri, or of the client's one redirect host; a pairwise client with several redirect hosts and no sector_identifier_uri, or a non-https one, gets no subject. (The sector document's contents are checked at registration, by the registration workstream.)" \
  --impl charts/authorize.scxml#pairwiseSubject protocol/policy.js \
  --tests scenarios/oidc-jose.xml#oidc-pairwise-sector

# ---- Signing and encryption (OIDC Core 5.3.2, 6, 10) ----
$A --applicability openid-provider --claims oidc-core-b0674 oidc-core-b0684 oidc-core-b0686 oidc-core-b0687 \
  --reason "Behind id-token-encryption, ID tokens (Token Endpoint and front channel) are signed then encrypted (a Nested JWT, cty JWT) with the client's registered alg and enc, to an encryption key the client publishes (kid named among several; signing keys never used), with RSA-OAEP-256 or ECDH-ES (an ephemeral epk); on WebCrypto (protocol/jose-encryption.mjs)." \
  --impl charts/oidc-encrypt.scxml#selectKey charts/oidc-encrypt.scxml#encrypt charts/oidc-issue.scxml#encryptIdentity charts/token.scxml#encryptIdentity protocol/jose-encryption.mjs protocol/policy.js \
  --tests scenarios/oidc-jose.xml#oidc-id-token-encryption scenarios/oidc-jose.xml#oidc-userinfo-jwt
$A --applicability openid-provider --claims oidc-core-b0692 \
  --reason "The provider reads a client's JWK Set again for every JWE, so a key rotated at jwks_uri is used at once; its own JWK Set publishes its decryption key with a Cache-Control max-age." \
  --impl charts/oidc-encrypt.scxml#fetchKeys gateway.mjs \
  --tests scenarios/oidc-jose.xml#oidc-encryption-key-rotation scenarios/oidc-rp.xml#oidc-rp-encrypted-id-token
$A --applicability openid-provider --claims oidc-core-b0418 oidc-core-b0419 \
  --reason "Behind userinfo-signing and userinfo-encryption, UserInfo is returned as application/jwt: signed with iss and aud, encrypted without signing, or signed then encrypted (Nested JWT)." \
  --impl charts/userinfo.scxml#sign charts/userinfo.scxml#encrypt charts/userinfo.scxml#jwtResponse \
  --tests scenarios/oidc-jose.xml#oidc-userinfo-jwt
$A --applicability openid-provider --claims oidc-core-b0528 oidc-core-b0566 oidc-core-b0567 \
  --reason "Behind request-object-encryption, a Request Object JWE is decrypted with the provider's published key and then processed as signed or unsigned; one that does not decrypt (wrong key, tampered) is invalid_request_object; off, an encrypted one is refused." \
  --impl charts/request-resolve.scxml#envelope charts/request-resolve.scxml#decrypt gateway.mjs \
  --tests scenarios/oidc-jose.xml#oidc-request-object-encryption
$A --applicability openid-provider --claims oidc-core-b0680 oidc-core-b0688 oidc-core-b0831 \
  --reason "Behind client-secret-jose, a client registered for HS256 gets MAC-signed ID tokens keyed by its client_secret's UTF-8 octets, and dir encryption derives the content key from the left-most bits of the SHA-256 (or SHA-512) hash of the client_secret; a secret shorter than the key is never used." \
  --impl charts/oidc-issue.scxml#macIdentity charts/token.scxml#macIdentity charts/oidc-encrypt.scxml#encryptDirect protocol/jose-encryption.mjs protocol/policy.js \
  --tests scenarios/oidc-jose.xml#oidc-client-secret-jose

# ---- JWT client authentication (OIDC Core 9; the registration workstream's chart) ----
$A --applicability openid-provider --claims oidc-core-b0650 oidc-core-b0651 oidc-core-b0652 oidc-core-b0653 oidc-core-b0654 oidc-core-b0655 oidc-core-b0656 oidc-core-b0657 oidc-core-b0658 oidc-core-b0659 \
  --reason "client_secret_jwt: an HS256 assertion keyed by the client_secret, sent as client_assertion with the jwt-bearer type, whose iss and sub are the client_id, aud this server, jti used once, exp checked, iat optional and unknown Claims ignored; off where jwt-client-authentication is not offered." \
  --impl charts/client-auth.scxml#checkMethod charts/client-auth.scxml#assertionClaims charts/client-auth.scxml#mac charts/client-auth.scxml#replay \
  --tests scenarios/oidc-client-auth.xml#oidc-client-secret-jwt scenarios/oidc-client-auth.xml#oidc-jwt-client-authentication-not-offered
$A --applicability openid-provider --claims oidc-core-b0660 oidc-core-b0661 oidc-core-b0662 oidc-core-b0663 oidc-core-b0664 oidc-core-b0665 oidc-core-b0666 oidc-core-b0667 oidc-core-b0668 oidc-core-b0669 \
  --reason "private_key_jwt: an RS256 assertion signed with the client's registered key, with the same Claim and parameter requirements, verified by the client-auth chart." \
  --impl charts/client-auth.scxml#checkMethod charts/client-auth.scxml#assertionClaims charts/client-auth.scxml#signature charts/client-auth.scxml#replay \
  --tests scenarios/oidc-client-auth.xml#oidc-private-key-jwt

# ---- OIDC Registration 2, initiate_login_uri (taken from the registration stream at the coordinator's request) ----
$A --applicability openid-relying-party --claims oidc-registration-b0068 \
  --reason "The relying party's login initiation endpoint accepts GET and POST, understands iss and login_hint and supports target_link_uri (followed only to its own pages); the oidc-rp chart decides, the site passes either method's parameters." \
  --impl charts/oidc-rp.scxml#thirdParty \
  --tests scenarios/oidc-rp.xml#oidc-third-party-login
