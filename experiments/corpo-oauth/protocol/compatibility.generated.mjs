// Generated from compatibility.xml. Do not edit.
export const sourceSHA256="a5467ba970c5c0d65ba071f522586f9d4756f6da40a0c350b23ec577b29b55ec";
export const profiles=[
  {
    "id": "legacy-extra-scope",
    "role": "client",
    "selector": "legacy-mcp-client",
    "phase": "authorize",
    "enabled": false,
    "behavior": "scope-filter",
    "remove": "profile",
    "expires": "2027-01-01",
    "actor": "authorize",
    "classification": "policy-adjustment",
    "reason": "A known client asks for an optional profile scope that this provider does not offer. Remove only that optional scope, return the actual granted scope, and leave identity, PKCE, issuer and resource validation intact."
  },
  {
    "id": "oauth20-token-redirect",
    "role": "client",
    "selector": "legacy-oauth20-client",
    "phase": "token",
    "enabled": false,
    "behavior": "require-token-redirect-uri",
    "remove": "",
    "expires": "2027-01-01",
    "actor": "token",
    "classification": "legacy-protocol-profile",
    "reason": "This pre-registered client uses OAuth 2.0 redirect binding. Require its token request to carry the registered redirect URI; OAuth 2.1 clients do not inherit this requirement."
  },
  {
    "id": "upstream-advertised-scope-rejected",
    "role": "upstream",
    "selector": "https://accounts.google.com",
    "phase": "login",
    "enabled": false,
    "behavior": "scope-filter",
    "remove": "email",
    "expires": "2027-01-01",
    "actor": "google-login",
    "classification": "policy-adjustment",
    "reason": "Example for an upstream server that advertises an optional scope but rejects it. Select a known working subset before redirecting. Preserve openid and every identity-validation guard. Disabled until a specific peer is confirmed."
  },
  {
    "id": "legacy-assertion-audience",
    "role": "client",
    "selector": "legacy-assertion-client",
    "phase": "token",
    "enabled": false,
    "behavior": "legacy-assertion-audience",
    "remove": "",
    "expires": "2027-01-01",
    "actor": "token",
    "classification": "legacy-protocol-profile",
    "reason": "A known client built to OpenID Connect Core 9 sends client assertions whose aud is the token endpoint URL, or an array that holds the issuer. The rfc7523bis guidance requires the issuer identifier as the sole audience. Accept the Core 9 audiences from this client alone, at the token endpoint alone, until it is updated; its signature, algorithm, type, issuer, subject, expiry and jti checks stay strict."
  }
];
