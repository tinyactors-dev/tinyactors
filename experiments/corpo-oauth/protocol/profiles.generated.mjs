export const sourceSHA256="4f09e1857bddf9269d245121e80d733c78c21eace6a76b08f45e93ada9701503";
export const profiles=[
  {
    "id": "oauth21",
    "oidc": false,
    "scopes": [
      "mcp:read"
    ],
    "implicit": false,
    "requestObjects": false,
    "codePkce": "required",
    "responseTypes": [
      "code"
    ],
    "grantTypes": [
      "authorization_code",
      "refresh_token"
    ],
    "optional": []
  },
  {
    "id": "oidc-dynamic",
    "oidc": true,
    "scopes": [
      "openid",
      "mcp:read",
      "offline_access"
    ],
    "implicit": true,
    "requestObjects": true,
    "codePkce": "required",
    "responseTypes": [
      "code",
      "id_token",
      "id_token token"
    ],
    "grantTypes": [
      "authorization_code",
      "refresh_token",
      "implicit"
    ],
    "optional": []
  },
  {
    "id": "complete",
    "oidc": true,
    "scopes": [
      "openid",
      "mcp:read",
      "offline_access",
      "profile",
      "email",
      "address",
      "phone"
    ],
    "implicit": true,
    "requestObjects": true,
    "codePkce": "required",
    "responseTypes": [
      "code",
      "id_token",
      "id_token token",
      "code id_token",
      "code token",
      "code id_token token"
    ],
    "grantTypes": [
      "authorization_code",
      "refresh_token",
      "implicit",
      "client_credentials",
      "urn:ietf:params:oauth:grant-type:device_code",
      "urn:ietf:params:oauth:grant-type:jwt-bearer"
    ],
    "optional": [
      "claims-parameter",
      "aggregated-claims",
      "jwt-client-authentication",
      "pairwise-subjects",
      "id-token-encryption",
      "userinfo-signing",
      "userinfo-encryption",
      "request-object-encryption",
      "client-configuration",
      "software-statements",
      "web-message",
      "signed-metadata",
      "webfinger",
      "third-party-login",
      "localized-metadata",
      "self-issued",
      "claims-languages",
      "id-token-at-hash",
      "client-secret-jose",
      "token-response-binding",
      "optional-provider-metadata",
      "initial-access-token",
      "separate-grant-registration",
      "cimd-trust-revocation",
      "logo-display",
      "resource-step-up",
      "assertion-audience-issuer-only",
      "dpop-refresh-binding",
      "self-contained-refresh-tokens",
      "security-event-revocation",
      "introspection-optional-members",
      "introspection-context",
      "introspection-resource-views",
      "resource-introspection-cache",
      "access-token-authentication-claims",
      "access-token-authorization-attributes",
      "pkce-nonce-alternative",
      "pkce-plain-migration",
      "revocation-jsonp",
      "fragment-reattachment-guard",
      "access-token-encryption",
      "claimed-https-identity",
      "device-authorization-grant",
      "stateless-authorization-codes",
      "signed-request-redirect-trust",
      "mtls-client-auth",
      "es256-signing",
      "dpop-access-binding",
      "client-attestation",
      "jwt-bearer-grant",
      "dpop-nonce",
      "dpop-code-binding",
      "jwt-secured-authorization-request",
      "resource-client-attestation"
    ]
  }
];
