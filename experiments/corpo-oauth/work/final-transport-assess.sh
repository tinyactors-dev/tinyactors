#!/bin/sh
# Final-transport stream: mutual TLS, ES256, DPoP-bound access tokens, client
# attestation, and an MCP agent's private_key_jwt. Run from the project
# directory: sh work/final-transport-assess.sh
set -e
A="python3 scripts/assess.py"
F=scenarios/final-transport.xml
T=scenarios/final-transport-tls.xml
L=scenarios/final-transport-lab.xml

$A --claims oauth21-13-b0079 oauth21-17-b0081 \
 --reason "Mutual-TLS client authentication and certificate-bound access tokens (RFC 8705, feature mtls-client-auth): a client registers tls_client_auth with exactly one of tls_client_auth_subject_dn or tls_client_auth_san_dns; the TLS transport hands the gateway the certificate the handshake proved (whether it chains to a trusted CA, its subject DN, DNS names and SHA-256 thumbprint), client-auth authenticates the client only with a trusted certificate that matches, the token chart binds the access token to the thumbprint (cnf x5t#S256) for a client registered for certificate-bound tokens, and the resource accepts it only over a connection presenting the same certificate (the introspection cache never short-cuts a bound token). Proven over real Node HTTPS with openssl certificates, in the lab with client certificates from the lab root, and at chart level; a strict profile neither advertises nor registers it." \
 --impl charts/client-auth.scxml#mutualTLS charts/access-check.scxml#binding charts/token.scxml#signAccess charts/client-metadata.scxml#types protocol/policy.js mtls.mjs gateway.mjs \
 --tests $T#mtls-over-https $F#mtls-client-auth $L#lab-mtls

$A --claims rfc8725-b0071 \
 --reason "ES256 (feature es256-signing) signs with deterministic ECDSA: protocol/es256.mjs derives k by RFC 6979 3.2 (HMAC-SHA256) from the key and message only, reproducing RFC 6979's P-256/SHA-256 vector, and emits the ordinary R||S signature that Node's and WebCrypto's verifiers accept. ID tokens are ES256 for clients registered for it, access tokens for a deployment that chooses it (accessTokenSigningAlg), and private_key_jwt assertions verify with ES256 P-256 keys. Verification refuses a signature that is not exactly 64 octets (DER, truncated), an R or S outside [1,n-1], a key not on P-256 or a point off the curve, and an alg the deployment did not choose. A strict profile offers none of it." \
 --impl protocol/es256.mjs protocol/es256-node.mjs charts/token.scxml#signIdentity charts/token.scxml#signAccess charts/access-check.scxml#verify charts/client-auth.scxml#signature protocol/policy.js testing/deterministic-adapters.mjs lab/crypto.mjs gateway.mjs \
 --tests $F#es256-deterministic

$A --claims rfc9728-b0101 rfc9728-b0107 \
 --reason "DPoP-bound access tokens (RFC 9449, feature dpop-access-binding): a client registered with dpop_bound_access_tokens must send a proof, and its access token is of type DPoP and bound to the proof key's thumbprint; the resource takes it only with the DPoP authorization scheme and a proof by the bound key for that method, URI and token (ath), used once. A 401 carries a DPoP challenge (algs, resource_metadata, scope, error) beside the Bearer challenge, so the resource_metadata parameter is used with another scheme and the client chooses the scheme it supports. A strict profile challenges with Bearer only." \
 --impl charts/resource.scxml#unauthorized charts/access-check.scxml#binding charts/access-check.scxml#dpopDecode charts/token.scxml#dpopPolicy protocol/policy.js gateway.mjs \
 --tests $F#dpop-access-binding $L#lab-dpop \
 --applicability resource-server

$A --claims mcp-security-b0019 \
 --reason "Attestation-based client authentication (draft-ietf-oauth-attestation-based-client-auth, feature client-attestation): the token endpoint verifies the OAuth-Client-Attestation JWT (typed, from an attester the deployment trusts, for this client, unexpired, naming the instance key in cnf.jwk) and the OAuth-Client-Attestation-PoP JWT (typed, signed by that key, issued by the client for this issuer, recent, jti used once). A deployment that trusts attesters requires them of every client with a loopback redirect URI; clients with https redirects are not required to attest. Without trusted attesters, or in a strict profile, nothing is required." \
 --impl charts/client-auth.scxml#authenticated charts/client-auth.scxml#attestationTime charts/client-auth.scxml#attestationPopSignature protocol/policy.js gateway.mjs \
 --tests $F#client-attestation

$A --claims mcp-registration-b0019 \
 --reason "An MCP agent whose Client ID Metadata Document publishes a key made for it alone (jwks, token_endpoint_auth_method private_key_jwt) signs a private_key_jwt assertion for every token request (charts/mcp-client.scxml: issued by and about the document URL, for the issuer, with a fresh jti, by its own key); the provider verifies it with the document's JWKS (charts/client-auth.scxml) and refuses the client without an assertion, with a replayed one or with one signed by another key." \
 --impl charts/mcp-client.scxml#exchangeAuthentication charts/mcp-client.scxml#assertionSign charts/client-auth.scxml#selectKey lab/agents.mjs lab/processors.mjs \
 --tests $L#mcp-private-key-jwt \
 --applicability mcp-client
