#!/bin/sh
# Final flows stream: the device authorization grant (an extension grant with its
# own endpoints), stateless authorization codes, the signed-request redirect
# exception, a service worker that isolates a browser application's tokens, and
# MCP over WebSocket. Run from the project directory: sh work/final-flows-assess.sh
set -e
A="python3 scripts/assess.py"
F=scenarios/final-flows.xml
L=scenarios/lab-final-flows.xml

# ---- Extension grants MAY define additional endpoints (the device grant, RFC 8628) ----
$A --claims oauth21-13-b0161 oauth21-17-b0173 \
 --reason "The device authorization grant (RFC 8628) is built as an extension grant behind device-authorization-grant: it defines two endpoints of its own, the device authorization endpoint (device code, user code, verification URIs, interval) and the verification page where the person enters the code, signs in and approves after comparing the code, and adds its grant type to the token endpoint, which answers polls with authorization_pending, slow_down (the interval grows by 5 seconds), access_denied, expired_token, then the tokens once and only once. Metadata advertises device_authorization_endpoint; a lab television polls it while the person approves on a phone. A strict profile offers none of it." \
 --impl charts/device-authorization.scxml#offered charts/device-authorization.scxml#saveDevice charts/device-verification.scxml#consent charts/device-verification.scxml#decide charts/device-token.scxml#decide charts/device-token.scxml#recordPoll charts/token.scxml#deviceGrant charts/device-client.scxml#polling gateway.mjs lab/device-client.mjs \
 --tests $F#device-endpoints $F#device-polling $F#device-strict $L#lab-device-grant $L#lab-device-slow-down $L#lab-device-expired $L#lab-device-strict

# ---- Stateless authorization codes carry the plain challenge encrypted (RFC 7636 7.2) ----
$A --claims rfc7636-b0199 \
 --reason "Behind stateless-authorization-codes the authorization code is the grant itself, its PKCE challenge included, sealed as a JWE with dir and A256GCM under a key only the server's crypto processor holds: only the server opens it, and authenticated encryption refuses a code changed in transit or made by anyone else, even one encrypted to the server's published key. A plain challenge (pkce-plain-migration) appears in no part of the code; a wrong verifier fails and the right one redeems. Single use stays: the code's id goes into a replay cache, and a second use fails and revokes what the first issued. A strict profile issues random codes whose grants are stored." \
 --impl charts/authorize.scxml#codeGrant charts/authorize.scxml#sealCode charts/token.scxml#openCode charts/token.scxml#consumeCodeId protocol/policy.js protocol/jose-encryption.mjs \
 --tests $F#stateless-codes $F#stateless-plain-challenge $F#stateless-strict

# ---- The redirect URI of an integrity-protected request (RFC 9700 4.1.3) ----
$A --claims rfc9700-b0198 \
 --reason "Behind signed-request-redirect-trust, a redirect URI that arrives inside a Request Object whose signature verified with a key the client registered is trusted without matching a registered redirect URI: the code goes there and redeems with it. It applies there only: an unsigned request, an unsigned Request Object, a redirect URI in the query beside a signed object, an object signed by another key, and any request under a profile without the feature all still need an exact match; a trusted URI must still be absolute and without a fragment." \
 --impl charts/request-resolve.scxml#signature charts/request-resolve.scxml#resolved charts/authorize.scxml#redirectRegistered protocol/policy.js \
 --tests $F#signed-redirect-trusted $F#signed-redirect-only-there $F#signed-redirect-strict

# ---- A service worker keeps tokens out of storage shared with the window (OAuth 2.1 7.6) ----
$A --claims oauth21-17-b0615 \
 --reason "A single-page application in the lab whose service worker runs the code flow with PKCE, intercepts the redirect so the window never sees the code, and keeps the tokens in its own memory, never in localStorage, IndexedDB or CacheStorage; the window asks it to call the API and gets the answer. The browser's storage partitions are simulated: a script injected into the window reads every storage area the window can, its heap and its messages, and finds no token, code or verifier; the worker's memory is refused to it, and asking the worker for the token by message gets nothing. After a browser restart the tokens are gone. A mutant worker that keeps the tokens in IndexedDB fails the same check." \
 --impl charts/spa-service-worker.scxml#keepTokens charts/spa-service-worker.scxml#loadTokens charts/spa-service-worker.scxml#callback charts/spa-window.scxml lab/browser-frontend.mjs \
 --tests $L#lab-spa-worker $L#lab-spa-worker-mutant --applicability oauth-client

# ---- MCP over an alternative transport follows its protocol's best practices ----
$A --claims mcp-auth-b0021 \
 --reason "MCP over WebSocket, built in the lab: the client chart opens only wss: URLs with the certificate checked, finds the server's resource through its protected resource metadata, gets a token for that resource, and sends it in the opening handshake's Authorization header, never the URL; the server checks the Origin header (a browser page of another origin is refused even with a valid token), refuses tokens in the URL, validates signature, issuer, audience, scope and expiry, closes a connection whose token expired (1008), after which the client authorizes again and reconnects, and closes on oversized messages (1009). These are RFC 6455 section 10's and RFC 6750 section 5's practices." \
 --impl charts/mcp-websocket-client.scxml#transport charts/mcp-websocket-client.scxml#connect charts/mcp-websocket-client.scxml#sending lab/websocket.mjs \
 --tests $L#lab-mcp-websocket $L#lab-mcp-websocket-refusals --applicability mcp-client
