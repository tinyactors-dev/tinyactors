#!/bin/sh
# Verifier-tool stream (docs/PLAN.md, decisions 11 and 12): the reasons of
# oauth21-17-b0517 and b0518, rewritten for the provider's new error handling at
# the authorization endpoint, for the coordinator to merge. Run from the project
# directory: sh work/verifier-tool-assess.sh
#
# What changed: an authorization error of a known client with a valid redirect
# URI no longer goes to a destination-confirmation page. It is held while the
# user signs in, then redirected to the client with error, state and iss
# (charts/authorize.scxml, protocolError and consentPolicy); a prompt=none error
# is redirected at once; an unknown client or an invalid redirect URI gets an
# error page and is never redirected (invalid, invalidClient).
set -e
A="python3 scripts/assess.py"
S=scenarios/authentication.xml

# ---- The authorization server as open redirector (OAuth 2.1 7.12.2, RFC 9700 4.11.2) ----
$A --claims oauth21-17-b0517 oauth21-17-b0518 \
 --reason "The authorization server authenticates the user before it redirects to a client: an erroneous request of a known client with a valid redirect URI is not redirected before sign-in (the user agent goes to the sign-in, with the request's prompt and max_age set aside, since they may be what was wrong); once the user is authenticated, or already had a session, the error goes to the client's redirect URI with error, state and iss (OAuth 2.1 4.1.2.1, RFC 9207), before any consent and with no code or token. A silent request (exactly prompt=none) is the one exception the paragraph names: its protocol errors, and login_required and consent_required, are redirected at once without interaction; a malformed prompt that merely contains none is not silent and is signed in first. A redirect URI is trusted only once it matched one the client registered (or listed in its metadata document) exactly, so an attacker's erroneous request reaches no URI the client did not register, and only after the user signed in; an unknown client, a missing, unregistered or invalid redirect URI is answered with a no-store error page at the issuer and never redirected (RFC 6749 4.1.2.1: MUST NOT automatically redirect). The issuer keeps no destination-confirmation page: per docs/PLAN.md decision 12 a known client's errors go back to it." \
 --impl charts/authorize.scxml#protocolError charts/authorize.scxml#consentPolicy charts/authorize.scxml#errorRedirect charts/authorize.scxml#invalid charts/authorize.scxml#invalidClient protocol/policy.js \
 --tests $S#authorization-error-navigation scenarios/authorization-response.xml#response-invalid-redirect scenarios/browser-security.xml#browser-trusted-redirect \
 --engines "tinyactors-cli tinyactors-embedded xstate"
