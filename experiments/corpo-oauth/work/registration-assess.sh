#!/bin/sh
# Assessments of the registration stream's claims (work/registration-claims.md).
# Run from the project directory after the registration tests have written
# their evidence: sh work/registration-assess.sh
set -e
F=scenarios/registration-features.xml
D=scenarios/registration-discovery.xml
J=scenarios/registration-jose.xml

# ---- JWT client authentication (private_key_jwt, client_secret_jwt) ----
python3 scripts/assess.py --claims cimd-00-b0040 cimd-00-b0041 \
  --reason "With jwt-client-authentication, a client establishes asymmetric credentials by publishing its public keys (jwks or jwks_uri) in its registration or its Client ID Metadata Document and declaring private_key_jwt; client-auth verifies an RS256 client assertion with the key selected from that set and refuses another key, another audience, an expired or replayed assertion." \
  --impl charts/client-metadata.scxml#documentAuthentication charts/client-metadata.scxml#tokenAuthentication charts/client-auth.scxml#assertionClaims charts/client-auth.scxml#selectKey \
  --tests $F#jwt-client-authentication $F#cimd-confidential
python3 scripts/assess.py --claims cimd-00-b0042 \
  --reason "A metadata document declaring private_key_jwt with its keys makes a confidential client: client-auth refuses every request from a client registered for a JWT method that does not carry a valid assertion, and the strict profile refuses such documents." \
  --impl charts/client-auth.scxml#check charts/client-metadata.scxml#tokenAuthentication \
  --tests $F#cimd-confidential $F#jwt-client-authentication
python3 scripts/assess.py --claims cimd-03-b0028 \
  --reason "A deployment can place the additional restriction of another specification on accepted documents (cfg.cimdAuthentication 'private_key_jwt'): client-metadata then refuses documents whose method is not private_key_jwt or whose token_endpoint_auth_methods_supported is not exactly [private_key_jwt]." \
  --impl charts/client-metadata.scxml#documentAuthentication --tests $F#cimd-confidential
python3 scripts/assess.py --claims cimd-03-b0060 \
  --reason "Client assertions follow RFC 8725: an algorithm allowlist (RS256 for private_key_jwt, HS256 for client_secret_jwt, the registered token_endpoint_auth_signing_alg when present), an explicit type that must be client-authentication+jwt when typed, iss and sub the client, this issuer as audience, exp and jti; a private_key_jwt document without jwks or jwks_uri is refused and its authorization request answered invalid_client." \
  --impl charts/client-auth.scxml#assertionClaims charts/client-metadata.scxml#tokenAuthentication protocol/policy.js \
  --tests $F#jwt-client-authentication $F#cimd-confidential
python3 scripts/assess.py --claims cimd-03-b0062 \
  --reason "When a client declares private_key_jwt and the profile offers it, client-auth requires an RFC 7523 assertion verified with a key discovered from the client's metadata: its embedded jwks or the JWK Set fetched from its jwks_uri." \
  --impl charts/client-auth.scxml#fetchKeys charts/client-auth.scxml#selectKey charts/client-auth.scxml#signature \
  --tests $F#jwt-client-authentication $F#cimd-confidential
python3 scripts/assess.py --claims oidc-registration-b0064 oidc-registration-b0222 \
  --reason "token_endpoint_auth_signing_alg is understood with jwt-client-authentication: none and algorithms outside the method's family are refused at registration, and every assertion from the client must use the registered algorithm, an HS256 assertion from an RS256 client being refused." \
  --impl charts/client-metadata.scxml#tokenAuthentication charts/client-auth.scxml#assertionClaims \
  --tests $F#jwt-client-authentication $F#client-secret-jwt --applicability openid-provider
python3 scripts/assess.py --claims rfc8414-b0058 rfc8414-b0070 rfc8414-b0074 rfc8414-b0077 oidc-discovery-b0093 \
  --reason "With jwt-client-authentication the token, revocation and introspection endpoints advertise private_key_jwt and client_secret_jwt and, with them, *_auth_signing_alg_values_supported [RS256, HS256], never none; all three endpoints authenticate clients through client-auth, and a strict issuer advertises neither." \
  --impl gateway.mjs charts/client-auth.scxml#assertionClaims \
  --tests $D#discovery-client-authentication $F#jwt-client-authentication
python3 scripts/assess.py --claims rfc8725-b0078 \
  --reason "The only keyed-MAC JWTs are client_secret_jwt assertions, keyed with a server-generated secret of 256 random bits that a client cannot choose; an assertion keyed with a guessed password is refused." \
  --impl charts/register.scxml#random charts/client-auth.scxml#mac \
  --tests $F#client-secret-jwt
python3 scripts/assess.py --claims cimd-03-b0051 cimd-03-b0061 \
  --reason "This issuer's CIMD Service publishes client documents: each lists token_endpoint_auth_methods_supported, even when it is only none, and a client that supplies its public keys gets a private_key_jwt document." \
  --impl charts/cimd-service.scxml#validate protocol/policy.js --tests $F#cimd-service-methods

# ---- client configuration endpoint (OIDC Registration 3.2 and 4) ----
python3 scripts/assess.py --claims oidc-registration-b0083 oidc-registration-b0088 oidc-registration-b0110 oidc-registration-b0111 oidc-registration-b0112 \
  --reason "With client-configuration, registration returns a registration access token (kept as a digest) and the fully qualified registration_client_uri, the registration endpoint with the client ID as a path parameter; the configuration endpoint matches the token against the client the URL names." \
  --impl charts/register.scxml#accessTokenHash charts/client-configuration.scxml#digest \
  --tests $F#client-configuration $D#client-configuration-http --applicability openid-provider
python3 scripts/assess.py --claims oidc-registration-b0108 oidc-registration-b0113 oidc-registration-b0115 oidc-registration-b0117 \
  --reason "The client configuration endpoint is a bearer-protected resource with CORS; a GET with the registration access token answers 200 application/json with every registered member at the top level, server-provisioned ones included, and changes nothing (a second read is identical and the record keeps its version)." \
  --impl charts/client-configuration.scxml#read gateway.mjs \
  --tests $F#client-configuration $D#client-configuration-http --applicability openid-provider
python3 scripts/assess.py --claims oidc-registration-b0119 oidc-registration-b0120 \
  --reason "An invalid token, a token of another client or an unknown client answers 401 with a Bearer invalid_token challenge (RFC 6750), never 404; a client an operator locked gets 403 with its valid token." \
  --impl charts/client-configuration.scxml#digest charts/client-configuration.scxml#lookup \
  --tests $F#client-configuration $D#client-configuration-http --applicability openid-provider

# ---- software statements (RFC 7591 2.3) ----
python3 scripts/assess.py --claims rfc7591-b0172 rfc7591-b0224 \
  --reason "With software-statements, registration takes the software_statement member: an RS256 JWT with an iss naming a publisher the deployment trusts, verified with that publisher's key; unsigned, untrusted or forged statements are refused with invalid_software_statement or unapproved_software_statement, and the strict profile ignores the member." \
  --impl charts/software-statement.scxml#decode charts/software-statement.scxml#signature charts/register.scxml#statement \
  --tests $F#software-statements
python3 scripts/assess.py --claims rfc7591-b0152 rfc7591-b0376 \
  --reason "The trusted statement's claims take precedence over the same members of the plain JSON body (a tampered client_name is replaced by the signed one)." \
  --impl charts/software-statement.scxml#accepted protocol/policy.js --tests $F#software-statements
python3 scripts/assess.py --claims rfc7591-b0251 \
  --reason "The registration response returns the software statement unmodified in software_statement, and the metadata used from it as top-level members." \
  --impl charts/register.scxml#success --tests $F#software-statements
python3 scripts/assess.py --claims rfc7591-b0183 \
  --reason "With software-statements, a statement from a trusted publisher is accepted directly as the client_id of an authorization request, without prior registration: client-resolve verifies it and validates its metadata as a public client; the strict profile does not." \
  --impl charts/client-resolve.scxml#statementClient --tests $F#software-statements
python3 scripts/assess.py --claims rfc7591-b0378 \
  --reason "A trusted publisher can mark its software single-instance; a second registration with the same software_id and software_version is treated as suspect and refused (unapproved_software_statement)." \
  --impl charts/register.scxml#instances charts/register.scxml#reserveInstance --tests $F#software-statements
python3 scripts/assess.py --claims cimd-03-b0039 \
  --reason "A software statement in a Client ID Metadata Document is verified like one sent to registration, and its values take precedence; a forged one fails the document (invalid_client)." \
  --impl charts/client-resolve.scxml#statement charts/client-resolve.scxml#statementVerify --tests $F#cimd-confidential
python3 scripts/assess.py --claims oidc-registration-b0072 \
  --reason "Additional client metadata defined by other specifications are used: RFC 7591's software_id and software_version are accepted, kept and returned when the profile offers software statements." \
  --impl protocol/policy.js charts/client-metadata.scxml#understood --tests $F#software-statements --applicability openid-provider

# ---- language-tagged metadata ----
python3 scripts/assess.py --claims rfc7591-b0163 rfc7591-b0164 rfc7591-b0168 oidc-registration-b0073 \
  --reason "With localized-metadata, human-readable members tagged name#BCP47 (client_name, client_uri, logo_uri, tos_uri, policy_uri) are kept beside the untagged ones under the rules of their member; consent picks the value for the person's ui_locales, comparing tags case-insensitively and cutting them down subtag by subtag, else the untagged value as is, and is shown in French when asked." \
  --impl charts/client-metadata.scxml#understood charts/client-metadata.scxml#display protocol/policy.js charts/authorize.scxml gateway.mjs \
  --tests $F#localized-metadata $D#discovery-locales

# ---- encryption and signing preferences ----
python3 scripts/assess.py --claims oidc-registration-b0055 oidc-registration-b0056 oidc-registration-b0174 oidc-registration-b0180 \
  --reason "With id-token-encryption, registration accepts the advertised id_token_encrypted_response_alg, defaults its enc to A128CBC-HS256, refuses an enc without an alg or unlisted algorithms; the provider then signs and encrypts the ID token as a Nested JWT with them." \
  --impl charts/client-metadata.scxml#openIDFeatures protocol/policy.js charts/oidc-issue.scxml \
  --tests $F#encryption-preferences $J#registered-id-token-encryption $J#registered-key-management $J#registered-client-secret-jose --applicability openid-provider
python3 scripts/assess.py --claims oidc-registration-b0058 oidc-registration-b0059 oidc-registration-b0186 oidc-registration-b0192 oidc-registration-b0198 \
  --reason "With userinfo-signing and userinfo-encryption, registration accepts userinfo_signed_response_alg RS256 and the advertised encryption pair (enc defaulting to A128CBC-HS256, never without its alg); UserInfo is then signed and encrypted as a Nested JWT with them." \
  --impl charts/client-metadata.scxml#openIDFeatures charts/userinfo.scxml \
  --tests $F#encryption-preferences $J#registered-userinfo-jose --applicability openid-provider
python3 scripts/assess.py --claims oidc-registration-b0061 oidc-registration-b0062 \
  --reason "With request-object-encryption, the RP declares request_object_encryption_alg and enc (enc defaulting to A128CBC-HS256, never without its alg); the provider decrypts Request Objects encrypted to its published key." \
  --impl charts/client-metadata.scxml#openIDFeatures charts/request-resolve.scxml \
  --tests $F#encryption-preferences scenarios/oidc-jose.xml#oidc-request-object-encryption --applicability openid-provider
python3 scripts/assess.py --claims rfc8725-b0096 \
  --reason "The provider's Nested JWTs (encrypted ID tokens) carry the typ Header Parameter in the inner JWT." \
  --impl charts/oidc-issue.scxml --tests $J#registered-id-token-encryption
python3 scripts/assess.py --claims rfc8725-b0080 \
  --reason "The provider never compresses before it encrypts: its JWEs (ID tokens, UserInfo) carry no zip header." \
  --impl protocol/jose-encryption.mjs --tests $J#registered-userinfo-jose

# ---- sector identifiers ----
python3 scripts/assess.py --claims oidc-registration-b0124 oidc-registration-b0052 \
  --reason "With pairwise-subjects, sector_identifier_uri must be an https URL whose JSON array, fetched at registration and not kept, holds every registered redirect URI, or registration fails; pairwise subjects are computed for its host." \
  --impl charts/register.scxml#sector charts/register.scxml#sectorDocument charts/client-metadata.scxml#openIDFeatures protocol/policy.js \
  --tests $F#sector-identifier $J#registered-sector-identifier scenarios/oidc-jose.xml#oidc-pairwise-sector --applicability openid-provider

# ---- initial access tokens, separate registrations, names ----
python3 scripts/assess.py --claims rfc7591-b0190 \
  --reason "With initial-access-token, the registration endpoint takes an out-of-band initial access token as an OAuth bearer token, refuses an unknown one with 401 invalid_token, and a deployment can require one to limit registration to previously authorized parties." \
  --impl charts/register.scxml#admission charts/register.scxml#initialAccessLookup gateway.mjs \
  --tests $F#initial-access-token $D#initial-access-token-http
python3 scripts/assess.py --claims rfc7591-b0365 rfc7591-b0369 \
  --reason "With separate-grant-registration, a client acting for itself (client_credentials) must register apart from one acting for end users: registering it with authorization_code or implicit is invalid_client_metadata." \
  --impl charts/client-metadata.scxml#tokenAuthentication --tests $F#separate-registration
python3 scripts/assess.py --claims rfc7591-b0299 rfc7591-b0349 \
  --reason "Metadata names and authentication method names are matched case-sensitively: a member or method name differing only in case is not accepted as the registered one." \
  --impl charts/client-metadata.scxml#understood charts/client-metadata.scxml#tokenAuthentication --tests $F#registration-names
python3 scripts/assess.py --claims oidc-registration-b0100 \
  --reason "Registration error responses carry another member with optional-provider-metadata: an error_uri into the issuer's documentation." \
  --impl charts/register.scxml#bad --tests $F#registration-names --applicability openid-provider

# ---- client ID metadata documents: trust and keys ----
python3 scripts/assess.py --claims cimd-00-b0044 \
  --reason "With cimd-trust-revocation, the digest of a document's jwks_uri and keys is remembered; when it changes since the last fetch, the client's refresh token families are revoked." \
  --impl charts/client-resolve.scxml#keys charts/client-resolve.scxml#keysRecord charts/client-resolve.scxml#revokeForKeys \
  --tests $F#cimd-trust-revocation
python3 scripts/assess.py --claims cimd-03-b0082 \
  --reason "With cimd-trust-revocation, a document refused by this issuer's own policy (MCP redirect policy, a private_key_jwt-only profile, unsupported authentication) revokes the client's refresh token families at once; a merely invalid document, or a profile without the feature, revokes nothing." \
  --impl charts/client-resolve.scxml#revokeForPolicy protocol/policy.js --tests $F#cimd-trust-revocation
python3 scripts/assess.py --claims cimd-03-b0120 cimd-03-b0121 \
  --reason "With logo-display, the logo is prefetched at registration or document resolution, kept only when its bytes are a valid PNG, JPEG, GIF or WebP of at most 64 KiB (never SVG), and the consent page shows it from the issuer's own /logos/ URL under img-src 'self', served with its media type and nosniff." \
  --impl charts/logo.scxml#prefetch charts/logo.scxml#serve protocol/policy.js gateway.mjs \
  --tests $F#logo-display $D#logo-display-http

# ---- discovery metadata ----
python3 scripts/assess.py --claims oidc-discovery-b0097 oidc-discovery-b0104 oidc-discovery-b0105 rfc8414-b0059 rfc8414-b0066 rfc8414-b0067 \
  --reason "With optional-provider-metadata the issuer publishes service_documentation (which explains registration), op_policy_uri and op_tos_uri as its own HTML pages, and its developer registration page shows the person registering a client the policy and terms URLs; a strict issuer publishes none." \
  --impl gateway.mjs --tests $D#discovery-documentation --applicability openid-provider
python3 scripts/assess.py --claims oidc-discovery-b0094 \
  --reason "display_values_supported lists page, the display the provider renders; an authorization request with display=page is served as a full page." \
  --impl gateway.mjs --tests $D#discovery-documentation --applicability openid-provider
python3 scripts/assess.py --claims oidc-discovery-b0012 \
  --reason "Metadata values are emitted as literal JSON strings, never with the specification's quotation marks." \
  --impl gateway.mjs --tests $D#discovery-documentation --applicability openid-provider
python3 scripts/assess.py --claims oidc-discovery-b0099 rfc8414-b0065 \
  --reason "With localized-metadata, ui_locales_supported lists en and fr, BCP 47 tags of the languages of the issuer's pages: documentation and consent are shown in French when ui_locales asks for it." \
  --impl gateway.mjs protocol/policy.js charts/authorize.scxml --tests $D#discovery-locales --applicability openid-provider
python3 scripts/assess.py --claims oidc-discovery-b0098 \
  --reason "With claims-languages, claims_locales_supported lists the BCP 47 languages of Claim values the accounts hold (en by default); Claims are returned in them per claims_locales." \
  --impl gateway.mjs protocol/policy.js --tests $D#discovery-locales scenarios/oidc-claims.xml#oidc-claims-languages --applicability openid-provider
python3 scripts/assess.py --claims oidc-discovery-b0084 oidc-discovery-b0085 oidc-discovery-b0086 oidc-discovery-b0087 oidc-discovery-b0088 oidc-discovery-b0090 oidc-discovery-b0091 \
  --reason "With the cryptographic features, discovery lists the JWE alg and enc values for ID tokens, UserInfo and Request Objects and the JWS algs for UserInfo; every advertised combination registers and is used, an unlisted one is refused, and a strict issuer lists none." \
  --impl gateway.mjs protocol/policy.js charts/client-metadata.scxml#openIDFeatures \
  --tests $D#discovery-cryptography $J#registered-id-token-encryption $J#registered-userinfo-jose --applicability openid-provider

# ---- signed metadata, protected resource metadata, WebFinger ----
python3 scripts/assess.py --claims rfc8414-b0085 rfc8414-b0086 rfc8414-b0087 \
  --reason "With signed-metadata the authorization server metadata carry signed_metadata, a JWT signed with a key of the issuer's JWK Set whose claims are the metadata values with an iss naming the issuer and no signed_metadata claim; a strict issuer publishes plain JSON only." \
  --impl gateway.mjs --tests $D#signed-metadata
python3 scripts/assess.py --claims rfc9728-b0065 rfc9728-b0066 \
  --reason "With signed-metadata the protected resource metadata carry signed_metadata too, signed by the issuer with an iss and the same values." \
  --impl gateway.mjs --tests $D#signed-metadata --applicability resource-server
python3 scripts/assess.py --claims rfc9728-b0060 rfc9728-b0061 rfc9728-b0062 rfc9728-b0063 rfc9728-b0064 \
  --reason "The protected resource metadata publish further optional parameters (resource_documentation, resource_policy_uri, resource_tos_uri, token binding) and, with localized-metadata, resource_name in en and fr (registered case, # delimited) beside an untagged instance." \
  --impl gateway.mjs --tests $D#resource-metadata --applicability resource-server
python3 scripts/assess.py --claims oidc-discovery-b0032 oidc-discovery-b0033 oidc-discovery-b0034 \
  --reason "With webfinger, an HTTPS-only WebFinger endpoint with CORS answers an account or URL of the issuer's host with a JRD whose links element of rel http://openid.net/specs/connect/1.0/issuer has the issuer, an https URI with a host and no query or fragment, as href; other hosts are not found and a strict issuer has none." \
  --impl gateway.mjs --tests $D#webfinger --applicability openid-provider
python3 scripts/assess.py --claims rfc9728-b0102 \
  --reason "With resource-step-up, a tool that needs a recent authentication answers an access token whose auth_time is too old with a Bearer insufficient_user_authentication challenge combining max_age (RFC 9470) with resource_metadata." \
  --impl charts/resource.scxml#stepUpTime charts/resource.scxml#stepUp --tests $J#resource-step-up-challenge --applicability resource-server

# ---- issuers with a path ----
python3 scripts/assess.py --claims oidc-discovery-b0115 rfc8414-b0101 \
  --reason "An issuer identifier may carry a path: the gateway serves its endpoints under the path, its OpenID configuration at the path followed by /.well-known/openid-configuration and its OAuth metadata at /.well-known/oauth-authorization-server inserted before the path, a terminating slash removed first; an authorization runs end to end through such an issuer." \
  --impl gateway.mjs --tests $D#path-issuer --applicability openid-provider
