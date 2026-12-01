#!/bin/sh
# Follow-up assessments of the registration stream. Run from the project
# directory after its tests have written their evidence:
#   sh work/registration-followup-assess.sh
set -e
F=scenarios/registration-features.xml
D=scenarios/registration-discovery.xml

# ---- client assertion audience (draft-ietf-oauth-rfc7523bis, OAuth 2.1 2.4.2) ----
python3 scripts/assess.py --claims oauth21-17-b0148 \
  --reason "With assertion-audience-issuer-only (on in complete), a client assertion's aud must be the issuer identifier as its sole string value; the token endpoint URL, arrays (even [issuer]) and other values are refused with invalid_client, at the token endpoint over HTTP too. A legacy client built to OIDC Core 9 keeps the issuer or token endpoint audience only through the compatibility profile legacy-assertion-audience (compatibility.xml: its client_id as selector, token phase only, an expiry, a rationale, audited), every other check staying strict; a profile without the flag keeps the Core 9 rule, and one without JWT client authentication accepts no assertion." \
  --impl protocol/policy.js charts/client-auth.scxml#assertionClaims charts/compatibility-policy.scxml compatibility.xml protocol/parameters.xml \
  --tests $F#assertion-audience $F#assertion-compatibility $F#assertion-audience-strict $D#assertion-http \
  --applicability authorization-server

# ---- everything the OIDC charts support, through registration and discovery ----
J=scenarios/registration-jose.xml
python3 scripts/assess.py --claims rfc8725-b0076 \
  --reason "Before an ECDH-ES ephemeral key is used, decryption runs the SP 800-56A 5.6.2.3.4 partial public-key validation for P-256 (validP256Point: not the point at infinity, coordinates 32 octets in [0, p-1], on the curve) and refuses the JWE otherwise; registered EC keys get the same check (p256PublicPoint)." \
  --impl protocol/jose-encryption.mjs protocol/policy.js --tests $J#ecdh-epk-validation $J#registered-key-management
python3 scripts/assess.py --claims oidc-core-b0633 \
  --reason "A sector_identifier_uri must be an https URL; registration fetches it as a JSON array (the json-array representation of http.document) and fails unless it holds every registered redirect URI; clients registered with one sector document then share the pairwise subject computed for its host." \
  --impl charts/register.scxml#sectorDocument charts/client-metadata.scxml#openIDFeatures protocol/policy.js \
  --tests $J#registered-sector-identifier scenarios/registration-features.xml#sector-identifier --applicability openid-provider
