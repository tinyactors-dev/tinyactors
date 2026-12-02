#!/bin/sh
# verify-server stream: the implementation-defined claims that the server
# verifier proves on this project's deployment. The verifier does not make a
# protocol claim green by itself (each is proven by its own tests); these are
# the deployment duties (implemented-in="deployment": TLS on the registration
# endpoint) that until now had no test of a running TLS deployment.
# server-transport.scxml checks the deployment behind its TLS frontend from
# outside: TLS 1.2 accepted, TLS 1.0, 1.1 and null ciphers refused, the
# CA-issued certificate validated for the issuer's host, no cleartext answer;
# server-discovery.scxml checks the registration endpoint is an https URL on it.
# Run from the project directory: sh work/verify-server-assess.sh
set -e
A="python3 scripts/assess.py"
T=scenarios/verify-server.xml#verify-server-transport-deployment

$A --claims oidc-registration-b0140 oidc-registration-b0144 oidc-registration-b0145 oidc-registration-b0146 \
  --reason "The registration endpoint is served only over TLS 1.2 or later with confidentiality and integrity cipher suites and a certificate for the issuer's host (docs/PRODUCTION.md; the processor contract's transport preconditions). The server verifier proves it on the running deployment from outside: TLS 1.2 is negotiated, TLS 1.0, 1.1 and null cipher suites are refused, the certificate validates against the trust anchor for the issuer's name, the published registration_endpoint is https, and a cleartext request is not answered." \
  --impl docs/PRODUCTION.md contracts/messages.xsd#transport-preconditions \
  --tests $T scenarios/registration-compliance.xml#registration-rfc7591-credentials scenarios/document-fetch-compliance.xml#document-fetch-cache-and-address-boundaries \
  --applicability transport-processor-precondition --profile oidc-dynamic --profiles oidc-dynamic

$A --claims rfc7591-b0358 \
  --reason "The authorization server requires TLS for its registration endpoint: it publishes an https registration_endpoint and its deployment answers only over TLS 1.2 or later (docs/PRODUCTION.md). The server verifier proves it on the running deployment: the published endpoint is https, TLS 1.0, 1.1 and null cipher suites are refused, and a cleartext request is not answered." \
  --impl docs/PRODUCTION.md contracts/messages.xsd#transport-preconditions \
  --tests $T scenarios/registration-compliance.xml#registration-rfc7591-credentials scenarios/document-fetch-compliance.xml#document-fetch-cache-and-address-boundaries \
  --applicability transport-processor-precondition --profile shared --profiles oidc-dynamic
