#!/bin/sh
# Ledger stream (docs/PLAN.md, decision 10): the claims of the specifications of
# features already built: RFC 8628 (device authorization grant), RFC 9449
# (DPoP), RFC 8705 (mutual TLS), RFC 9101 (JAR), RFC 7523 (JWT client
# authentication and the JWT bearer grant) and
# draft-ietf-oauth-attestation-based-client-auth-12. Every claim is new, so each
# command adds its assessments (--add). Run from the project directory:
#   sh work/ledger-assess.sh                      (claims/assessments.xml)
#   ASSESSMENTS=/path/to/copy.xml sh work/ledger-assess.sh
set -e
FILE=${ASSESSMENTS:-claims/assessments.xml}
A="python3 scripts/assess.py --add --file $FILE"
L=scenarios/ledger.xml
LAB=scenarios/lab-ledger.xml
FF=scenarios/final-flows.xml
LFF=scenarios/lab-final-flows.xml
FT=scenarios/final-transport.xml
TLS=scenarios/final-transport-tls.xml
TF=scenarios/tokens-features.xml
RO=scenarios/request-object-compliance.xml
LOC=scenarios/lab-oauth-client.xml
CONTEXT="$A --status grey"

# ======================= Context: no code can satisfy these =======================
$CONTEXT --claims rfc7523-b0038 rfc8628-b0058 rfc8705-b0060 rfc9101-b0082 rfc9449-b0063 client-attestation-12-b0029 --applicability normative-keyword-definition \
 --reason "The paragraph defines how the specification's capitalized requirement words are read (BCP 14); the review applies those strengths to the other paragraphs. It is no protocol behaviour."
$CONTEXT --claims rfc8628-b0150 rfc8628-b0212 rfc8705-b0097 --applicability informational-or-permission \
 --reason "The paragraph permits a deployment choice the specification leaves out of its scope (a return channel or another way to transmit the user code; TLS terminated at an intermediary): it states no behaviour of its own to build or test."
$CONTEXT --claims rfc8705-b0087 --applicability informational-or-permission \
 --reason "A permission: a server that wants to keep mutual TLS away from its other clients MAY publish mtls_endpoint_aliases. This deployment requests a client certificate on every TLS connection and lets the charts decide (mtls.mjs), so it isolates nothing and publishes no aliases; the paragraph requires nothing of it."
$CONTEXT --claims rfc9449-b0152 rfc9449-b0155 client-attestation-12-b0091 client-attestation-12-b0142 client-attestation-12-b0205 --applicability informational-or-permission \
 --reason "A permission the server does not use: the DPoP challenge carries no realm or error_description (RFC 9449 7.1 makes both optional); challenges are given only with use_attestation_challenge and by the challenge endpoint, the error code is the general invalid_client, and PoP freshness is checked by iat and the challenge store, not by timestamps inside challenges. Nothing is required."
$CONTEXT --claims rfc9449-b0197 rfc9449-b0198 rfc9449-b0199 --applicability extension-author-unselected \
 --reason "DPoP with pushed authorization requests (RFC 9126). PAR is not offered here and stays out of the ledger (docs/PLAN.md, decision 10: the next candidate, not a gap), so these rules for a server that supports PAR and DPoP have nothing to apply to."
$CONTEXT --claims rfc9101-b0149 rfc9101-b0150 rfc9101-b0181 rfc9101-b0182 --applicability extension-author-unselected \
 --reason "Request Object URIs handed out by the authorization server itself (in exchange for a Request Object, as PAR does) or by a trusted third-party service. Neither service exists in this deployment: clients host their own Request Objects at registered request_uris."
$CONTEXT --claims client-attestation-12-b0057 client-attestation-12-b0211 client-attestation-12-b0212 client-attestation-12-b0213 client-attestation-12-b0214 client-attestation-12-b0215 client-attestation-12-b0192 client-attestation-12-b0193 --applicability extension-author-unselected \
 --reason "Rules for the authors of other specifications and profiles of attestation-based client authentication (other proof mechanisms, profile-specific typ, sub or refresh binding, and the key resolution mechanisms an ecosystem may adopt). This deployment follows the draft without a profile and resolves attester keys by kid in pre-shared JWK Sets."
$CONTEXT --claims client-attestation-12-b0322 --applicability registry-registration \
 --reason "An entry of the IANA registry the draft establishes (the proof of possession method none). It registers a name; the server's use of it is client-attestation-12-b0153."
$CONTEXT --claims client-attestation-12-b0422 --applicability editorial-change-history \
 --reason "A line of the draft's document history. The requirement it records (iat of the Client Attestation REQUIRED) is client-attestation-12-b0044, which is built and tested."
$CONTEXT --claims rfc9101-b0177 --applicability specification-context \
 --reason "Privacy guidance on how much personal data a client collects within applicable law, under the specification's privacy considerations: a policy of the application that operates the client, not a protocol behaviour."

# ======================= RFC 7523 =======================
$A --claims rfc7523-b0047 rfc7523-b0067 rfc7523-b0071 rfc7523-b0072 rfc7523-b0075 rfc7523-b0076 rfc7523-b0077 rfc7523-b0081 rfc7523-b0082 rfc7523-b0083 rfc7523-b0084 rfc7523-b0085 rfc7523-b0087 rfc7523-b0088 \
 --reason "The JWT bearer authorization grant (RFC 7523 2.1, 3, 3.1) is built behind jwt-bearer-grant: the token endpoint takes grant_type urn:ietf:params:oauth:grant-type:jwt-bearer from a client registered for it (authenticated or identified first, so credentials it sends are validated) and hands the assertion to jwt-bearer-grant.scxml, which requires a single signed JWT (never unsecured, no MAC, no unknown critical header) from an issuer the deployment trusts (iss compared as a simple string), with sub, an audience naming this server's issuer or token endpoint (simple string comparison), an exp in the next hour, nbf and iat not in the future and iat not older than a day, verifies it with the issuer's key, and uses a jti once. Other claims are ignored. Any failure is invalid_grant. A strict profile offers no such grant." \
 --impl charts/jwt-bearer-grant.scxml#single charts/jwt-bearer-grant.scxml#claims charts/jwt-bearer-grant.scxml#signature charts/jwt-bearer-grant.scxml#replay charts/jwt-bearer-grant.scxml#invalidGrant charts/token.scxml#jwtBearerGrant charts/token.scxml#dispatch protocol/policy.js \
 --tests $L#rfc7523-jwt-bearer-grant
$A --claims rfc7523-b0062 rfc7523-b0074 rfc7523-b0101 \
 --reason "JWT client authentication (RFC 7523 2.2, 3, 3.2; jwt-client-authentication): client_assertion must be one JWT, its sub (and iss) exactly the client_id; an assertion that holds more than one JWT, names another subject or otherwise fails is invalid_client." \
 --impl charts/client-auth.scxml#checkMethod charts/client-auth.scxml#assertionDecode charts/client-auth.scxml#assertionClaims protocol/policy.js \
 --tests $L#rfc7523-client-assertion
$A --claims rfc7523-b0067 rfc7523-b0071 rfc7523-b0072 rfc7523-b0075 rfc7523-b0076 rfc7523-b0077 rfc7523-b0081 rfc7523-b0082 rfc7523-b0083 rfc7523-b0084 rfc7523-b0085 \
 --reason "Both uses of a JWT are checked by RFC 7523 3: for client authentication (client-auth.scxml) and for the authorization grant (jwt-bearer-grant.scxml) the JWT must be signed and verify, with iss, sub, this server as audience (simple string comparisons), an unexpired exp, nbf and iat not in the future; a jti is used once; other claims are ignored; anything else is refused (invalid_client, invalid_grant)." \
 --impl charts/client-auth.scxml#assertionClaims charts/client-auth.scxml#signature charts/client-auth.scxml#replay charts/jwt-bearer-grant.scxml#claims charts/jwt-bearer-grant.scxml#signature charts/jwt-bearer-grant.scxml#replay protocol/policy.js \
 --tests $L#rfc7523-client-assertion $L#rfc7523-jwt-bearer-grant

# ======================= RFC 8705 =======================
$A --claims rfc8705-b0063 rfc8705-b0077 rfc8705-b0103 rfc8705-b0109 \
 --reason "Mutual-TLS client authentication runs over a real TLS handshake in which the client presents its certificate and proves its key (Node's TLS, OpenSSL, with requestCert): mtls.mjs reports the certificate as Node's X509Certificate reads it, its x5t#S256 the base64url SHA-256 of its DER without padding. Only the client CA the deployment configures is a trust anchor: a self-signed certificate with the same subject is refused." \
 --impl mtls.mjs charts/client-auth.scxml#mutualTLS protocol/policy.js server.mjs \
 --tests $TLS#mtls-over-https $L#rfc8705-mutual-tls
$A --claims rfc8705-b0064 rfc8705-b0067 rfc8705-b0073 rfc8705-b0074 rfc8705-b0076 \
 --reason "Behind mtls-client-auth a tls_client_auth client registers exactly one certificate subject (DN or DNS name); it authenticates with a trusted certificate that matches it and its client_id, never with none, another certificate, an untrusted one or a second credential (invalid_client). Its access token is bound by an x5t#S256 confirmation, and the resource takes it only over a connection with the same certificate; otherwise 401 with invalid_token." \
 --impl charts/client-auth.scxml#mutualTLS charts/client-metadata.scxml#tokenAuthentication charts/access-check.scxml#binding protocol/policy.js mtls.mjs \
 --tests $L#rfc8705-mutual-tls
$A --claims rfc8705-b0085 \
 --reason "A public client registered for certificate-bound access tokens presents a self-signed certificate it is not authenticated by; its access token and, as the paragraph recommends, its refresh token are bound to that certificate, and the refresh token refreshes only over a connection with the same certificate (refreshConfirmation, token.scxml#refreshValidate)." \
 --impl charts/token.scxml#refreshValidate charts/token.scxml#saveRefresh protocol/policy.js \
 --tests $L#rfc8705-mutual-tls

# ======================= RFC 8628 =======================
$A --claims rfc8628-b0071 rfc8628-b0085 rfc8628-b0086 rfc8628-b0087 rfc8628-b0088 rfc8628-b0089 rfc8628-b0108 rfc8628-b0153 rfc8628-b0164 rfc8628-b0210 \
 --reason "Behind device-authorization-grant the device authorization endpoint answers a device code of 256 random bits (kept by its hash only), a user code of 8 consonants that excludes confusable characters and is compared without case or dash, the verification URI without the user code, the complete verification URI, expires_in and the interval; scope is optional (the client's own scopes). The metadata advertises device_authorization_endpoint." \
 --impl charts/device-authorization.scxml#grantPolicy charts/device-authorization.scxml#random charts/device-authorization.scxml#issued protocol/policy.js gateway.mjs \
 --tests $FF#device-endpoints $FF#device-polling
$A --claims rfc8628-b0104 rfc8628-b0112 \
 --reason "The verification page starts at verification_uri, asks for the user code (or reads it from verification_uri_complete), signs the person in, shows the client, the access and the code to compare with the device, and lets them approve or deny." \
 --impl charts/device-verification.scxml#offered charts/device-verification.scxml#consent charts/device-verification.scxml#decide gateway.mjs \
 --tests $FF#device-endpoints $FF#device-polling $LFF#lab-device-grant $LFF#lab-device-slow-down
$A --claims rfc8628-b0126 rfc8628-b0141 rfc8628-b0143 \
 --reason "The token endpoint takes grant_type urn:ietf:params:oauth:grant-type:device_code and answers authorization_pending, slow_down (the interval grows by 5 seconds for every later poll), access_denied and expired_token; the lab's television polls 5 seconds slower after slow_down and stops at expired_token, to be started again by the person." \
 --impl charts/token.scxml#deviceGrant charts/device-token.scxml#decide charts/device-token.scxml#recordPoll charts/device-client.scxml#polling \
 --tests $FF#device-polling $LFF#lab-device-slow-down $LFF#lab-device-expired
$A --claims rfc8628-b0070 rfc8628-b0076 rfc8628-b0127 rfc8628-b0128 rfc8628-b0135 rfc8628-b0160 \
 --reason "Both device endpoints know the client: without client_id or authentication the request is invalid_client, a client issued credentials must use them, and a poll without device_code is invalid_request. The HTTP boundary drops empty parameters, ignores unknown ones and refuses repeated ones. The verification page rate-limits user codes: five a minute per browser and a budget for the endpoint, past which no code is looked up (429)." \
 --impl charts/device-authorization.scxml#authenticate charts/token.scxml#dispatch charts/device-verification.scxml#codeBudget charts/device-verification.scxml#globalCodeBudget protocol/transport-core.mjs \
 --tests $L#rfc8628-device-server
$A --claims rfc8628-b0075 rfc8628-b0078 rfc8628-b0090 rfc8628-b0110 rfc8628-b0111 rfc8628-b0140 rfc8628-b0148 rfc8628-b0149 rfc8628-b0172 rfc8628-b0182 rfc8628-b0187 \
 --applicability oauth-client \
 --reason "The device client chart (a television in the lab) asks nothing until the person asks it to connect, sends every request over https only, shows the user code, the verification URI and the complete URI for a QR code on its own screen only (never in a status report or a request), polls at the interval or the default 5 seconds, doubles the interval after a connection timeout and stops at any error other than authorization_pending or slow_down. The verification page tells the person to approve only a device in their hands." \
 --impl charts/device-client.scxml#authorizeDevice charts/device-client.scxml#waiting charts/device-client.scxml#polling lab/device-client.mjs lab/processors.mjs gateway.mjs \
 --tests $LAB#rfc8628-device-client

# ======================= RFC 9449 =======================
$A --claims rfc9449-b0097 rfc9449-b0098 rfc9449-b0101 rfc9449-b0104 rfc9449-b0105 rfc9449-b0106 rfc9449-b0107 rfc9449-b0108 rfc9449-b0109 rfc9449-b0110 rfc9449-b0111 rfc9449-b0112 rfc9449-b0113 rfc9449-b0115 rfc9449-b0119 rfc9449-b0122 rfc9449-b0202 rfc9449-b0216 rfc9449-b0217 \
 --reason "Proofs at the token endpoint (dpop-refresh-binding, dpop-access-binding) are checked as RFC 9449 4.3 lists: one DPoP header (a repeated field reaches the charts empty), one well-formed JWT of type dpop+jwt, RS256 only (never none or a MAC), a public jwk (no private member), every required claim, htm and htu matching the request after syntax and scheme normalization without query or fragment, iat within a minute, a jti used once; other claims are ignored. Any failure is invalid_dpop_proof." \
 --impl charts/token.scxml#dpopPolicy charts/token.scxml#dpopDecode charts/token.scxml#dpopSignature charts/token.scxml#dpopTime charts/token.scxml#dpopReplay protocol/policy.js gateway.mjs \
 --tests $L#rfc9449-proof-checks
$A --claims rfc9449-b0099 rfc9449-b0116 rfc9449-b0133 rfc9449-b0134 rfc9449-b0139 rfc9449-b0146 rfc9449-b0147 rfc9449-b0149 rfc9449-b0154 rfc9449-b0161 rfc9449-b0163 rfc9449-b0166 rfc9449-b0167 rfc9449-b0168 rfc9449-b0169 rfc9449-b0209 \
 --applicability "resource-server" \
 --reason "The resource takes a DPoP-bound access token (cnf.jkt in the JWT, and in introspection with token_type DPoP) only with the DPoP scheme and a valid proof by the bound key with the token's ath; a proof that fails a check is answered with invalid_dpop_proof, another key with invalid_token, a bound token sent as Bearer is refused with the error in the Bearer challenge only, and a request without credentials gets both challenges without error. Challenges use WWW-Authenticate of a 401, never Proxy-Authenticate. Bound tokens live five minutes." \
 --impl charts/access-check.scxml#binding charts/access-check.scxml#dpopDecode charts/access-check.scxml#dpopKey charts/access-check.scxml#dpopAccessHash charts/access-check.scxml#invalidProof charts/resource.scxml#unauthorized protocol/policy.js \
 --tests $L#rfc9449-resource
$A --claims rfc9449-b0100 rfc9449-b0114 rfc9449-b0174 rfc9449-b0175 rfc9449-b0177 rfc9449-b0180 rfc9449-b0185 rfc9449-b0205 rfc9449-b0210 \
 --reason "Behind dpop-nonce a deployment that requires nonces (cfg.dpopNonce) answers a proof without a nonce, or with one it did not supply to this client in the last five minutes, with 400 use_dpop_nonce and a fresh random nonce in one DPoP-Nonce header, and supplies the next nonce with each token response; a proof with a valid nonce gets its token. Other deployments and strict profiles take proofs without one." \
 --impl charts/token.scxml#dpopNonceCheck charts/token.scxml#dpopNonceLoad charts/token.scxml#dpopNonceIssue charts/token.scxml#useDpopNonce charts/token.scxml#dpopNonceRenew protocol/policy.js \
 --tests $L#rfc9449-nonce
$A --claims rfc9449-b0193 rfc9449-b0195 rfc9449-b0125 \
 --reason "Behind dpop-code-binding a code requested with dpop_jkt (a JWK SHA-256 thumbprint, else invalid_request) is redeemed only with a proof by that key; dpop_jkt is optional and works with PKCE. A public client that redeems with a proof gets a refresh token bound to the proof's key, which refreshes only with a proof by the same key." \
 --impl charts/authorize.scxml#codeGrant charts/token.scxml#codeValidate charts/token.scxml#refreshValidate protocol/parameters.xml protocol/policy.js \
 --tests $L#rfc9449-code-binding
$A --claims rfc9449-b0123 rfc9449-b0132 rfc9449-b0153 rfc9449-b0156 \
 --reason "Behind dpop-access-binding a client registered with dpop_bound_access_tokens is refused a token without a proof; with one its access token is bound to the key (cnf.jkt) and its token_type is DPoP. The resource's DPoP challenge carries algs and scope." \
 --impl charts/token.scxml#dpopPolicy charts/token.scxml#issued charts/resource.scxml#unauthorized protocol/policy.js \
 --tests $FT#dpop-access-binding
$A --claims rfc9449-b0126 \
 --reason "Behind dpop-refresh-binding a token request with a proof from a client not registered for DPoP-bound access tokens gets a Bearer access token and a refresh token bound to the proof's key." \
 --impl charts/token.scxml#saveRefresh charts/token.scxml#refreshValidate protocol/policy.js \
 --tests $TF#dpop-refresh-binding
$A --claims rfc9449-b0070 rfc9449-b0121 rfc9449-b0127 rfc9449-b0141 rfc9449-b0157 rfc9449-b0171 rfc9449-b0186 \
 --applicability oauth-client \
 --reason "The lab's attested agent (instance-client.scxml) sends a DPoP proof with every token request over https, with the nonce the challenge endpoint or the last response supplied and a new jti for every proof, retries a use_dpop_nonce refusal with the nonce supplied, discards an access token whose token_type is not DPoP, calls the resource with the DPoP scheme and a proof carrying ath, and reads a DPoP challenge's algs while ignoring unknown parameters." \
 --impl charts/instance-client.scxml#signProof charts/instance-client.scxml#requestToken charts/instance-client.scxml#callProof charts/instance-client.scxml#calling lab/instance-client.mjs lab/processors.mjs \
 --tests $LAB#lab-instance-client $L#rfc9449-resource

# ======================= RFC 9101 =======================
$A --claims rfc9101-b0087 rfc9101-b0088 rfc9101-b0089 rfc9101-b0091 rfc9101-b0100 rfc9101-b0101 rfc9101-b0102 rfc9101-b0103 rfc9101-b0120 rfc9101-b0122 rfc9101-b0123 rfc9101-b0124 rfc9101-b0125 rfc9101-b0126 rfc9101-b0144 rfc9101-b0145 rfc9101-b0146 rfc9101-b0147 rfc9101-b0166 rfc9101-b0167 rfc9101-b0168 rfc9101-b0170 \
 --reason "Behind jwt-secured-authorization-request RFC 9101's rules govern every request that is not an OpenID request and every request of a client or deployment that requires signed Request Objects (require_signed_request_object, client and server metadata): only client_id need accompany the object, only the object's parameters are used, client_id must match, the object must be signed by the client's key (kid naming it; never none or a MAC), an encrypted object is decrypted and must hold a signed one, request and request_uri inside it are refused, and a client or deployment that requires signed objects has requests without one refused. OpenID requests of other clients keep OIDC Core 6.1's rules (unsigned objects, query parameters beside them)." \
 --impl charts/request-resolve.scxml#choose charts/request-resolve.scxml#proof charts/request-resolve.scxml#decrypt charts/request-resolve.scxml#signature charts/request-resolve.scxml#validateClaims charts/request-resolve.scxml#assemble protocol/policy.js gateway.mjs \
 --tests $L#rfc9101-request-object
$A --claims rfc9101-b0117 rfc9101-b0129 rfc9101-b0130 rfc9101-b0131 rfc9101-b0132 rfc9101-b0133 rfc9101-b0134 rfc9101-b0135 \
 --reason "The Request Object fetcher (the HTTP processor's document fetch) uses GET over TLS 1.2 or later with certificate validation, https URIs only, and identifies the server by DNS-ID alone (dnsIdentity: a dNSName of the subjectAltName, a wildcard over one label allowed; a certificate named only by its Common Name or a URI-ID is refused)." \
 --impl document-fetch.mjs charts/request-resolve.scxml#fetch \
 --tests $L#rfc9101-fetch
$A --claims rfc9101-b0110 rfc9101-b0148 rfc9101-b0151 \
 --profile oidc-dynamic --profiles oidc-dynamic \
 --reason "A request_uri is fetched only when the client registered it, exactly, and only over https (an insecure one cannot be registered), so the authorization server knows out of band which TLS server holds the client's Request Objects; what it fetches must be a Request Object (a JWT); the object's audience, when present, must name this issuer." \
 --impl charts/request-resolve.scxml#choose charts/request-resolve.scxml#fetch charts/register.scxml protocol/policy.js \
 --tests $RO#request-object-reference-policy $RO#request-object-exact-uri-registration $RO#request-object-signed-validation
$A --claims rfc9101-b0107 rfc9101-b0108 rfc9101-b0109 rfc9101-b0113 rfc9101-b0183 rfc9101-b0184 \
 --applicability oauth-client \
 --reason "The lab's OAuth client passes its Request Object by reference at a request_uri of 256 random bits (well under 512 characters), served to the authorization server only, once, for a minute at most; the object never travels in a URL." \
 --impl charts/oauth-client.scxml#challengeHash lab/world.mjs \
 --tests $LOC#request-uri-confidential $LOC#request-uri-removed

# ======================= draft-ietf-oauth-attestation-based-client-auth-12 =======================
$A --claims client-attestation-12-b0036 client-attestation-12-b0038 client-attestation-12-b0039 client-attestation-12-b0041 client-attestation-12-b0042 client-attestation-12-b0043 client-attestation-12-b0044 client-attestation-12-b0046 client-attestation-12-b0047 client-attestation-12-b0048 client-attestation-12-b0050 client-attestation-12-b0053 client-attestation-12-b0058 client-attestation-12-b0060 client-attestation-12-b0061 client-attestation-12-b0063 client-attestation-12-b0064 client-attestation-12-b0065 client-attestation-12-b0068 client-attestation-12-b0069 client-attestation-12-b0070 client-attestation-12-b0071 client-attestation-12-b0073 client-attestation-12-b0076 client-attestation-12-b0115 client-attestation-12-b0116 client-attestation-12-b0117 client-attestation-12-b0118 client-attestation-12-b0119 client-attestation-12-b0120 client-attestation-12-b0121 client-attestation-12-b0122 client-attestation-12-b0124 client-attestation-12-b0125 client-attestation-12-b0126 client-attestation-12-b0127 client-attestation-12-b0128 client-attestation-12-b0130 client-attestation-12-b0131 client-attestation-12-b0132 client-attestation-12-b0141 client-attestation-12-b0143 client-attestation-12-b0144 client-attestation-12-b0145 client-attestation-12-b0156 client-attestation-12-b0157 client-attestation-12-b0159 client-attestation-12-b0162 client-attestation-12-b0163 client-attestation-12-b0164 client-attestation-12-b0180 client-attestation-12-b0181 client-attestation-12-b0182 client-attestation-12-b0183 client-attestation-12-b0191 client-attestation-12-b0194 client-attestation-12-b0198 client-attestation-12-b0199 client-attestation-12-b0206 client-attestation-12-b0208 \
 --reason "Behind client-attestation a client registers for attest_jwt_client_auth (no secret; its attestation algorithms and proof methods validated) and authenticates with its OAuth-Client-Attestation and OAuth-Client-Attestation-PoP headers, each one token without parameters, present once. The attestation is a JWT of type oauth-client-attestation+jwt from an attester the deployment trusts (its key found by kid in a pre-shared JWK Set), signed with an asymmetric algorithm, with sub (the client_id, which names the client when the request does not), exp, iat no older than a day (else use_fresh_attestation) and a public key in cnf.jwk. The PoP is of type oauth-client-attestation-pop+jwt, signed by that key, for this issuer, with a recent iat and a jti searched for, inserted after every other check and kept for its sliding window, then deleted by the maintenance cycle. Unknown claims are ignored; anything else is invalid_client. The metadata advertises the methods, algorithms and challenge endpoint." \
 --impl charts/client-auth.scxml#check charts/client-auth.scxml#attestationIdentify charts/client-auth.scxml#attestationTime charts/client-auth.scxml#attestationSignature charts/client-auth.scxml#attestationPopDecode charts/client-auth.scxml#attestationPopSignature charts/client-auth.scxml#attestationPopReplay charts/client-auth.scxml#useFreshAttestation charts/client-metadata.scxml#tokenAuthentication charts/token.scxml#attestationRetry charts/maintenance-cycle.scxml#collect adapters.mjs protocol/policy.js gateway.mjs \
 --tests $L#client-attestation-12-method
$A --claims client-attestation-12-b0066 client-attestation-12-b0088 client-attestation-12-b0090 client-attestation-12-b0092 client-attestation-12-b0094 client-attestation-12-b0095 client-attestation-12-b0099 client-attestation-12-b0101 client-attestation-12-b0104 client-attestation-12-b0105 client-attestation-12-b0107 client-attestation-12-b0129 client-attestation-12-b0140 client-attestation-12-b0200 client-attestation-12-b0207 \
 --reason "The challenge endpoint (POST, advertised as challenge_endpoint) answers a fresh random attestation_challenge, uncacheable, and where DPoP nonces are required a DPoP-Nonce too. A deployment that requires challenges (cfg.attestationChallenge) takes a PoP only with a challenge it issued, unexpired and used once; otherwise 400 use_attestation_challenge with a fresh challenge in OAuth-Client-Attestation-Challenge, at the token endpoint and the other authenticated endpoints." \
 --impl charts/attestation-challenge.scxml#saveChallenge charts/attestation-challenge.scxml#saveNonce charts/attestation-challenge.scxml#answered charts/client-auth.scxml#challengeLoad charts/client-auth.scxml#challengeUse charts/client-auth.scxml#challengeIssue charts/token.scxml#attestationRetry charts/revoke.scxml#attestationRetry gateway.mjs \
 --tests $L#client-attestation-12-challenge
$A --claims client-attestation-12-b0081 client-attestation-12-b0082 client-attestation-12-b0111 client-attestation-12-b0112 client-attestation-12-b0113 client-attestation-12-b0114 client-attestation-12-b0134 client-attestation-12-b0135 client-attestation-12-b0136 client-attestation-12-b0137 client-attestation-12-b0138 \
 --reason "Both methods are supported and told apart as section 6 says: a PoP header means the PoP JWT (a DPoP proof beside it is DPoP's own, its key free to differ); a DPoP proof without it is the combined mode, for a client registered for attest_jwt_client_auth_dpop, whose proof's key must have the thumbprint of the attested key and which the token endpoint validates under RFC 9449 (invalid_dpop_proof). A client of one method cannot use the other's proof (invalid_client)." \
 --impl charts/client-auth.scxml#attestationKey charts/client-auth.scxml#attestationProof charts/client-auth.scxml#combinedDecode charts/client-auth.scxml#combinedKey charts/token.scxml#dpopPolicy protocol/policy.js \
 --tests $L#client-attestation-12-combined $L#client-attestation-12-challenge
$A --claims client-attestation-12-b0171 client-attestation-12-b0172 client-attestation-12-b0173 \
 --reason "A refresh token issued to a request authenticated with a Client Attestation is bound to the Client Instance Key (its thumbprint kept with the refresh token); refreshing it needs an attestation of the same key, so the instance, not just the client, holds it." \
 --impl charts/client-auth.scxml#attestationKey charts/token.scxml#saveRefresh charts/token.scxml#refreshValidate \
 --tests $L#client-attestation-12-refresh
$A --claims client-attestation-12-b0148 client-attestation-12-b0149 client-attestation-12-b0153 client-attestation-12-b0158 \
 --reason "As an additional security signal: a deployment that trusts attesters asks loopback-redirect clients for an attestation and signals client_attestation_pop_methods_supported with attestation_pop_jwt, dpop_combined and none; a client may omit the attestation, and one that sends it uses an accepted proof method, which is verified." \
 --impl charts/client-auth.scxml#authenticated charts/client-auth.scxml#attestationProof gateway.mjs protocol/policy.js \
 --tests $L#client-attestation-12-signal $FT#client-attestation
$A --claims client-attestation-12-b0093 client-attestation-12-b0106 client-attestation-12-b0178 client-attestation-12-b0196 \
 --applicability oauth-client \
 --reason "The lab's attested agent puts the most recent challenge (from the challenge endpoint or a use_attestation_challenge error) in its PoP and the challenge endpoint's DPoP nonce in its next proof; after the platform replaces its instance key it gets a new attestation of the new key. The lab's Client Attester rounds iat to the hour and sets exp a day later." \
 --impl charts/instance-client.scxml#fetchChallenge charts/instance-client.scxml#signPop charts/instance-client.scxml#requestToken charts/instance-client.scxml#attest lab/instance-client.mjs \
 --tests $LAB#lab-instance-client
