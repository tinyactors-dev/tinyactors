# Downstream issuer separation

The default `oauth21` issuer is now OAuth-only. It keeps S256 authorization-code exchange, DCR/CIMD clients, rotating refresh tokens and the protected MCP resource. Its sole scope is `mcp:read`. It does not publish OpenID configuration or UserInfo and does not accept downstream `openid` or `offline_access` scopes or issue ID tokens. Google remains the upstream OIDC login provider; Google identity tokens are not passed through to OAuth clients.

Downstream OpenID clients must select the separate `oidc-dynamic` issuer. That issuer retains `openid mcp:read offline_access`, UserInfo, ID tokens, OIDC discovery, Dynamic registration, required implicit response types and Request Objects. Existing OAuth-only MCP clients keep the default issuer and `mcp:read`; clients that previously requested OpenID at the default issuer must re-register against the Dynamic issuer and update their discovery/issuer configuration. Protocol state, client registrations and signing keys remain issuer-specific; only local account identities are shared.

The change resolves the incompatible promise of a code-only issuer acting as a Dynamic OpenID Provider. Hiding an OIDC endpoint while continuing to advertise downstream OpenID scopes and Dynamic OIDC behavior would not resolve Core §15.2. Scope lists and the OIDC capability now come from the validated canonical profile XML.

This is an interface migration, not a certification announcement. The full-document Discovery compliance assessment remains yellow until all applicable clauses and deployment conditions are verified.

Configured issuer origins are selected canonically once with the URL parser. Uppercase scheme/host spelling, default ports and Unicode IDNA hostnames therefore cannot make the advertised issuer disagree with its retrieval URL prefix. Deployments that previously retained a noncanonical issuer spelling must treat the corrected issuer string as an identity migration and reauthorize affected clients.
