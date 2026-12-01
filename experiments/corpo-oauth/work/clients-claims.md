# clients: 148 claims not built

## cimd-00-b0010  (cimd-00; set aside as external-client-publisher)
Heading: Client Identifier

> This specification places no restrictions on what URL is used as a client identifier. A short URL is RECOMMENDED, since the URL may be displayed to the end user in the authorization interface or in management interfaces. Usage of a stable URL that does not frequently change for the client is also RECOMMENDED.

Earlier assessment: The brevity and stability recommendations concern the external client publisher choosing its identifier URL. This AS consumes externally chosen URLs and provides no CIMD URL publishing service; it does not rewrite or falsely promise stability of an external identifier.

## cimd-03-b0021  (cimd-03; set aside as external-client-publisher)
Heading: Client Identifier URL

> This specification places no restrictions on the brevity or longevity of a Client Identifier URL beyond the requirements listed above. A short URL is RECOMMENDED, since the URI may be displayed to the end user in the authorization interface or in management interfaces. Usage of a stable URL that does not change frequently for the client is also RECOMMENDED, as changing the URL will appear to the authorization server to be an entirely different Client Identifier URL as described in [client_id_url_changes].

Earlier assessment: URL brevity and stability are recommendations for the publisher choosing a Client Identifier URL. This library consumes identifiers and does not operate a CIMD publishing or provisioning service.

## cimd-03-b0023  (cimd-03; set aside as client-metadata-publisher)
Heading: Client Identifier URL

> A Client Identifier URL MUST be associated with a set of client metadata, in the form of a Client ID Metadata Document as described in [client_metadata_document], available at the Client Identifier URL.

Earlier assessment: This paragraph requires a client identifier to have an associated metadata document available at that URL. This package is the authorization-server consumer and does not publish or host RP metadata documents. Fetching a fixture cannot establish that publisher availability obligation.

## cimd-03-b0027  (cimd-03; set aside as client-metadata-publisher)
Heading: Client ID Metadata Document

> The Client ID Metadata Document MUST be served with a 200 OK HTTP status code. The Client ID Metadata Document MAY also be served with more specific content types as long as the response is JSON and conforms to application/<AS-defined>+json.

Earlier assessment: Serving a Client ID Metadata Document with HTTP 200 and a conforming JSON media type is the publisher duty in this paragraph. The AS consumer separately rejects failed retrievals; those tests do not prove the HTTP status or media type emitted by an external publisher.

## cimd-03-b0030  (cimd-03; set aside as client-metadata-publisher)
Heading: Credential and Key Material Restrictions

> the client_secret and client_secret_expires_at properties MUST NOT be used

Earlier assessment: The prohibition on client_secret and client_secret_expires_at constrains the contents published in a Client ID Metadata Document. The AS strips unrecognized or forbidden credential input and does not use it, but that consumer defense is not proof that the external publisher omits these properties.

## cimd-03-b0032  (cimd-03; set aside as client-metadata-publisher)
Heading: Credential and Key Material Restrictions

> private key material MUST NOT be included in the Client ID Metadata Document; only public keys, such as those published via the jwks or jwks_uri properties, are permitted

Earlier assessment: This paragraph restricts what a client publishes in its publicly accessible metadata document. The provider consumes documents and rejects private members in recognized inline JWKS, but cannot attest that a publisher omitted private material from every unknown field. The producer obligation is outside this provider role; recognized-JWKS rejection is defense evidence, not proof of complete-document publication compliance.

## cimd-03-b0048  (cimd-03; set aside as client-metadata-publisher)
Heading: Preventing External Influence of Document Contents

> A Client ID Metadata Document is intended to consistently describe one client. Clients MUST NOT derive the contents of a Client ID Metadata Document from untrusted external input. This includes input embedded in path or query components of a Client Identifier URL, as well as request headers, cookies, or information about the requesting user or authorization server. In particular, untrusted external input MUST NOT influence URIs used for protocol operation (Functional URIs), URIs providing information about the client (Informative URIs), or other security-sensitive or user-visible metadata such as client_name, client_uri, logo_uri, policy_uri, or tos_uri.

Earlier assessment: This requirement forbids deriving document contents from untrusted request context. This AS retrieves externally hosted metadata and cannot establish how a publisher generated its names or functional and informative URLs. Fixed document stand-ins do not verify publisher consistency.

## mcp-as-discovery-b0008  (mcp-as-discovery; set aside as external-mcp-client-discovery-example)
Heading: Authorization Server Metadata Discovery

> OAuth 2.0 Authorization Server Metadata with path insertion: https://auth.example.com/.well-known/oauth-authorization-server/tenant1

Earlier assessment: These are URL examples within the MCP client discovery fallback sequence. The service publishes origin-based OAuth/OpenID metadata, but does not ship the generic MCP client that iterates those candidate discovery URLs or support a path-bearing issuer configuration. Publication requirements are assessed separately; examples are not treated as additional executable server features.

## mcp-as-discovery-b0009  (mcp-as-discovery; set aside as external-mcp-client-discovery-example)
Heading: Authorization Server Metadata Discovery

> OpenID Connect Discovery 1.0 with path insertion: https://auth.example.com/.well-known/openid-configuration/tenant1

Earlier assessment: These are URL examples within the MCP client discovery fallback sequence. The service publishes origin-based OAuth/OpenID metadata, but does not ship the generic MCP client that iterates those candidate discovery URLs or support a path-bearing issuer configuration. Publication requirements are assessed separately; examples are not treated as additional executable server features.

## mcp-as-discovery-b0010  (mcp-as-discovery; set aside as external-mcp-client-discovery-example)
Heading: Authorization Server Metadata Discovery

> OpenID Connect Discovery 1.0 path appending: https://auth.example.com/tenant1/.well-known/openid-configuration

Earlier assessment: These are URL examples within the MCP client discovery fallback sequence. The service publishes origin-based OAuth/OpenID metadata, but does not ship the generic MCP client that iterates those candidate discovery URLs or support a path-bearing issuer configuration. Publication requirements are assessed separately; examples are not treated as additional executable server features.

## mcp-as-discovery-b0011  (mcp-as-discovery; set aside as external-mcp-client-discovery-example)
Heading: Authorization Server Metadata Discovery

> OAuth 2.0 Authorization Server Metadata: https://auth.example.com/.well-known/oauth-authorization-server

Earlier assessment: These are URL examples within the MCP client discovery fallback sequence. The service publishes origin-based OAuth/OpenID metadata, but does not ship the generic MCP client that iterates those candidate discovery URLs or support a path-bearing issuer configuration. Publication requirements are assessed separately; examples are not treated as additional executable server features.

## mcp-as-discovery-b0012  (mcp-as-discovery; set aside as external-mcp-client-discovery-example)
Heading: Authorization Server Metadata Discovery

> OpenID Connect Discovery 1.0: https://auth.example.com/.well-known/openid-configuration

Earlier assessment: These are URL examples within the MCP client discovery fallback sequence. The service publishes origin-based OAuth/OpenID metadata, but does not ship the generic MCP client that iterates those candidate discovery URLs or support a path-bearing issuer configuration. Publication requirements are assessed separately; examples are not treated as additional executable server features.

## mcp-auth-b0020  (mcp-auth; set aside as unselected-mcp-stdio-transport)
Heading: Protocol Requirements

> Implementations using an STDIO transport SHOULD NOT follow this specification, and instead retrieve credentials from the environment.

Earlier assessment: The authorization implementation is an HTTP issuer/resource service. It does not implement a stdio MCP client/server transport that obtains its external credentials from an environment; the native TinyActors test RPC is an interpreter control channel, not a claimed MCP stdio authorization deployment.

## mcp-auth-b0021  (mcp-auth; set aside as unselected-alternative-mcp-transport)
Heading: Protocol Requirements

> Implementations using alternative transports MUST follow established security best practices for their protocol.

Earlier assessment: No alternative MCP network transport is offered. The shipped resource adapter uses the HTTP MCP profile and explicit HTTP security policy; this clause does not require inventing credentials/security behavior for unimplemented transports.

## mcp-auth-b0038  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Scope Selection Strategy

> Use scope parameter from the initial WWW-Authenticate header in the 401 response, if provided

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0039  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Scope Selection Strategy

> If scope is not available, use all scopes defined in scopes_supported from the Protected Resource Metadata document, omitting the scope parameter if scopes_supported is undefined.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0040  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Resource Parameter Implementation

> MUST be included in both authorization requests and token requests.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0041  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Resource Parameter Implementation

> MUST identify the MCP server that the client intends to use the token with.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0042  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Resource Parameter Implementation

> MUST use the canonical URI of the MCP server as defined in RFC 8707 Section 2.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0049  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Token Requirements

> MCP client MUST use the Authorization request header field defined in OAuth 2.1 Section 5.1.1:

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0050  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Token Requirements

> Access tokens MUST NOT be included in the URI query string

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0051  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Refresh Tokens

> MUST keep refresh tokens confidential in transit and storage as specified in OAuth 2.1 Section 4.3

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0052  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Refresh Tokens

> SHOULD include refresh_token in their grant_types client metadata

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0053  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Refresh Tokens

> MAY add offline_access to the scope parameter of the authorization and token requests when the Authorization Server metadata contains it in scopes_supported

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0054  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Refresh Tokens

> MUST NOT assume refresh tokens will be issued; the AS retains discretion

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-auth-b0061  (mcp-auth; set aside as external-mcp-oauth-client)
Heading: Step-Up Authorization Flow

> Determine required scopes by computing the union of the client’s previously requested scope set and the scopes from the current challenge. This ensures previously granted permissions are preserved when servers emit per-operation scope challenges per RFC 6750 Section 3.1. Clients MAY also consult the Scope Selection Strategy for initial scope selection guidance.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-registration-b0011  (mcp-registration; set aside as external-mcp-client)
Heading: Client Registration

> Use pre-registered client information for the server if the client has it available

Earlier assessment: This ordered registration-discovery and fallback sequence is an MCP client obligation. The selected product is an authorization/resource server and fixed upstream Google RP, not a general MCP OAuth client; server discovery support does not prove an external client fallback UI.

## mcp-registration-b0012  (mcp-registration; set aside as external-mcp-client)
Heading: Client Registration

> Use Client ID Metadata Documents if the Authorization Server indicates that it supports them (via client_id_metadata_document_supported in OAuth Authorization Server Metadata)

Earlier assessment: This ordered registration-discovery and fallback sequence is an MCP client obligation. The selected product is an authorization/resource server and fixed upstream Google RP, not a general MCP OAuth client; server discovery support does not prove an external client fallback UI.

## mcp-registration-b0013  (mcp-registration; set aside as external-mcp-client)
Heading: Client Registration

> Use Dynamic Client Registration as a fallback if the Authorization Server supports it (via registration_endpoint in OAuth Authorization Server Metadata)

Earlier assessment: This ordered registration-discovery and fallback sequence is an MCP client obligation. The selected product is an authorization/resource server and fixed upstream Google RP, not a general MCP OAuth client; server discovery support does not prove an external client fallback UI.

## mcp-registration-b0014  (mcp-registration; set aside as external-mcp-client)
Heading: Client Registration

> Prompt the user to enter the client information if no other option is available

Earlier assessment: This ordered registration-discovery and fallback sequence is an MCP client obligation. The selected product is an authorization/resource server and fixed upstream Google RP, not a general MCP OAuth client; server discovery support does not prove an external client fallback UI.

## mcp-registration-b0015  (mcp-registration; set aside as external-mcp-client-publisher)
Heading: Implementation Requirements

> Clients MUST host their metadata document at an HTTPS URL following RFC requirements

Earlier assessment: Hosting a client metadata document at a compliant HTTPS URL is the external MCP client publisher responsibility. The AS validates and fetches supplied documents but does not offer a metadata publishing client.

## mcp-registration-b0018  (mcp-registration; set aside as external-mcp-client-publisher)
Heading: Implementation Requirements

> Clients MUST ensure the client_id value in the metadata matches the document URL exactly

Earlier assessment: This paragraph expressly requires the publishing client to ensure its document identity equals its hosting URL. No MCP document publisher is implemented. The AS independently enforces this equality, covered by the separate receiving-server claims and exact-identity tests.

## mcp-registration-b0019  (mcp-registration; set aside as optional-unselected-jwt-client-authentication)
Heading: Implementation Requirements

> Clients MAY use private_key_jwt for client authentication (e.g., for requests to the token endpoint) with appropriate JWKS configuration as described in Section 6.2 of Client ID Metadata Document

Earlier assessment: JWT client authentication is optional and not selected or advertised. The AS rejects private_key_jwt for CIMD rather than treating a self-asserted public key or shared secret as authenticated client identity.

## mcp-registration-b0026  (mcp-registration; set aside as external-mcp-client)
Heading: Pre-registration

> Hardcode a client ID (and, if applicable, client credentials) specifically for the MCP client to use when interacting with that authorization server, or

Earlier assessment: These are alternate external MCP client preregistration patterns: shipped client credentials or a user credential-entry UI. The AS supports preassociated clients, but implementing an MCP client credential discovery/UI is outside the selected server role.

## mcp-registration-b0027  (mcp-registration; set aside as external-mcp-client)
Heading: Pre-registration

> Present a UI to users that allows them to enter these details, after registering an OAuth client themselves (e.g., through a configuration interface hosted by the server).

Earlier assessment: These are alternate external MCP client preregistration patterns: shipped client credentials or a user credential-entry UI. The AS supports preassociated clients, but implementing an MCP client credential discovery/UI is outside the selected server role.

## mcp-registration-b0028  (mcp-registration; set aside as external-mcp-client)
Heading: Application Type and Redirect URI Constraints

> Native applications (desktop applications, mobile apps, CLI tools, and locally-hosted web applications accessed via localhost) SHOULD use application_type: "native"

Earlier assessment: The recommendation addresses the registering native or web client choice of application_type. The AS validates supplied types and applies its explicit default, but does not classify or ship a general external MCP client application.

## mcp-registration-b0029  (mcp-registration; set aside as external-mcp-client)
Heading: Application Type and Redirect URI Constraints

> Web applications (remote browser-based applications served from a non-local host) SHOULD use application_type: "web"

Earlier assessment: The recommendation addresses the registering native or web client choice of application_type. The AS validates supplied types and applies its explicit default, but does not classify or ship a general external MCP client application.

## mcp-security-b0012  (mcp-security; set aside as external-mcp-oauth-client)
Heading: Token Audience Binding and Validation

> MCP clients MUST include the resource parameter in authorization and token requests as specified in the Resource Parameter Implementation section

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-security-b0016  (mcp-security; set aside as external-mcp-oauth-client)
Heading: Authorization Code Protection

> OAuth 2.0 Authorization Server Metadata: If code_challenge_methods_supported is absent, the authorization server does not support PKCE and MCP clients MUST refuse to proceed.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-security-b0017  (mcp-security; set aside as external-mcp-oauth-client)
Heading: Authorization Code Protection

> OpenID Connect Discovery 1.0: While the OpenID Provider Metadata does not define code_challenge_methods_supported, this field is commonly included by OpenID providers. MCP clients MUST verify the presence of code_challenge_methods_supported in the provider metadata response. If the field is absent, MCP clients MUST refuse to proceed.

Earlier assessment: Read with their enclosing client rules, these clauses govern an MCP client selecting scopes, discovering PKCE, adding resource indicators, transmitting/refreshing tokens or reacting to challenges. This package supplies the AS/resource endpoints, not a general MCP OAuth client. Its Google login relying party is a separate pinned provider role and does not implement MCP scope-discovery behavior. Server audience, scope and transport protections remain separately applicable and tested.

## mcp-security-b0019  (mcp-security; set aside as optional-client-attestation)
Heading: Localhost Redirect URI Risks

> MAY require additional attestation mechanisms for enhanced security

Earlier assessment: Additional client attestation is permitted, not mandatory. This provider does not implement native device/app attestation or claim verified publisher identity from an ordinary public client identifier. HTTPS/CIMD retrieval and exact redirect checks are separate controls, not attestation.

## oauth21-13-b0355  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> When sending the access token in the HTTP request content, the client adds the access token to the request content using the access_token parameter. The client MUST NOT use this method unless all of the following conditions are met:

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0371 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0357  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> The content follows the encoding requirements of the application/x-www-form-urlencoded content-type as defined by the URL Living Standard [WHATWG.URL].

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0373 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0358  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> The HTTP request content is single-part.

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0374 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0359  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> The content to be encoded in the request MUST consist entirely of ASCII [USASCII] characters.

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0375 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0360  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> The HTTP request method is one for which the content has defined semantics. In particular, this means that the GET method MUST NOT be used.

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0376 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0361  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> The content MAY include other request-specific parameters, in which case the access_token parameter MUST be properly separated from the request-specific parameters using & character(s) (ASCII code 38).

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0377 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0363  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Form-Encoded Content Parameter

> The application/x-www-form-urlencoded method SHOULD NOT be used except in application contexts where participating clients do not have access to the Authorization request header field. Resource servers MAY support this method.

Earlier assessment: Historical Draft13 Form-Encoded Content Parameter clause reviewed with the corresponding oauth21-17-b0379 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0421  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Safeguard bearer tokens

> Client implementations MUST ensure that bearer tokens are not leaked to unintended parties, as they will be able to use them to gain access to protected resources. This is the primary security consideration when using bearer tokens and underlies all the more specific recommendations that follow.

Earlier assessment: Historical Draft13 Safeguard bearer tokens clause reviewed with the corresponding oauth21-17-b0437 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0422  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Validate TLS certificate chains

> The client MUST validate the TLS certificate chain when making requests to protected resources. Failing to do so may enable DNS hijacking attacks to steal the token and gain unintended access.

Earlier assessment: Historical Draft13 Validate TLS certificate chains clause reviewed with the corresponding oauth21-17-b0438 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0423  (oauth21-13; set aside as external-bearer-sending-client)
Heading: Always use TLS (https)

> Clients MUST always use TLS (https) or equivalent transport security when making requests with bearer tokens. Failing to do so exposes the token to numerous attacks that could give attackers unintended access.

Earlier assessment: Historical Draft13 Always use TLS (https) clause reviewed with the corresponding oauth21-17-b0439 requirement and its enclosing grant/role. These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-13-b0464  (oauth21-13; set aside as external-end-user-credential-provider)
Heading: Credentials-Guessing Attacks

> The authorization server MUST utilize other means to protect credentials intended for end-user usage.

Earlier assessment: Historical Draft13 Credentials-Guessing Attacks clause reviewed with the corresponding oauth21-17-b0484 requirement and its enclosing grant/role. The implementation does not issue passwords or other credentials for end-user memorization/entry. Resource owners authenticate at the configured Google provider; generated codes/tokens/client secrets are machine credentials covered separately. The provider remains responsible for its end-user credential protections.

## oauth21-13-b0498  (oauth21-13; set aside as unselected-multiple-authorization-server-client)
Heading: Authorization Server Mix-Up Mitigation

> For both defenses, clients MUST store, for each authorization request, the issuer they sent the authorization request to, bind this information to the user agent, and check that the authorization response was received from the correct issuer. Clients MUST ensure that the subsequent access token request, if applicable, is sent to the same issuer. The issuer serves, via the associated metadata, as an abstract identifier for the combination of the authorization endpoint and token endpoint that are to be used in the flow. If an issuer identifier is not available, for example, if neither OAuth metadata [RFC8414] nor OpenID Connect Discovery [OpenID.Discovery] are used, a different unique identifier for this tuple or the tuple itself can be used instead. For brevity of presentation, such a deployment-specific identifier will be subsumed under the issuer (or issuer identifier) in the following.

Earlier assessment: Historical Draft13 Authorization Server Mix-Up Mitigation clause reviewed with the corresponding oauth21-17-b0523 requirement and its enclosing grant/role. These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-13-b0507  (oauth21-13; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> For this defense, clients MUST use a distinct redirect URI for each issuer they interact with.

Earlier assessment: Historical Draft13 Mix-Up Defense via Distinct Redirect URIs clause reviewed with the corresponding oauth21-17-b0528 requirement and its enclosing grant/role. These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-13-b0508  (oauth21-13; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> Clients MUST check that the authorization response was received from the correct issuer by comparing the distinct redirect URI for the issuer to the URI where the authorization response was received on. If there is a mismatch, the client MUST abort the flow.

Earlier assessment: Historical Draft13 Mix-Up Defense via Distinct Redirect URIs clause reviewed with the corresponding oauth21-17-b0529 requirement and its enclosing grant/role. These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-13-b0511  (oauth21-13; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> This defense SHOULD therefore only be used if other options are not available.

Earlier assessment: Historical Draft13 Mix-Up Defense via Distinct Redirect URIs clause reviewed with the corresponding oauth21-17-b0532 requirement and its enclosing grant/role. These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-13-b0523  (oauth21-13; set aside as external-native-application-platform)
Heading: Using Inter-App URI Communication for OAuth in Native Apps

> Native apps MUST use an external user agent to perform OAuth authorization requests. This is achieved by opening the authorization request in the browser (detailed in [authorization-request-native-app]) and using a redirect URI that will return the authorization response back to the native app (defined in [authorization-response-native-app]).

Earlier assessment: Historical Draft13 Using Inter-App URI Communication for OAuth in Native Apps clause reviewed with the corresponding oauth21-17-b0546 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0526  (oauth21-13; set aside as external-native-application-platform)
Heading: Initiating the Authorization Request from a Native App

> After constructing the authorization request URI, the app uses platform-specific APIs to open the URI in an external user agent. Typically, the external user agent used is the default browser, that is, the application configured for handling http and https scheme URIs on the system; however, different browser selection criteria and other categories of external user agents MAY be used.

Earlier assessment: Historical Draft13 Initiating the Authorization Request from a Native App clause reviewed with the corresponding oauth21-17-b0549 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0527  (oauth21-13; set aside as external-native-application-platform)
Heading: Initiating the Authorization Request from a Native App

> This best practice focuses on the browser as the RECOMMENDED external user agent for native apps. An external user agent designed specifically for user authorization and capable of processing authorization requests and responses like a browser MAY also be used. Other external user agents, such as a native app provided by the authorization server may meet the criteria set out in this best practice, including using the same redirect URI properties, but their use is out of scope for this specification.

Earlier assessment: Historical Draft13 Initiating the Authorization Request from a Native App clause reviewed with the corresponding oauth21-17-b0550 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0528  (oauth21-13; set aside as external-native-application-platform)
Heading: Initiating the Authorization Request from a Native App

> Some platforms support a browser feature known as "in-app browser tabs", where an app can present a tab of the browser within the app context without switching apps, but still retain key benefits of the browser such as a shared authentication state and security context. On platforms where they are supported, it is RECOMMENDED, for usability reasons, that apps use in-app browser tabs for the authorization request.

Earlier assessment: Historical Draft13 Initiating the Authorization Request from a Native App clause reviewed with the corresponding oauth21-17-b0551 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0533  (oauth21-13; set aside as external-native-application-platform)
Heading: Claimed "https" Scheme URI Redirection

> App-claimed https scheme redirect URIs have some advantages compared to other native app redirect options in that the identity of the destination app is guaranteed to the authorization server by the operating system. For this reason, native apps SHOULD use them over the other options where possible.

Earlier assessment: Historical Draft13 Claimed "https" Scheme URI Redirection clause reviewed with the corresponding oauth21-17-b0556 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0538  (oauth21-13; set aside as external-native-application-platform)
Heading: Loopback Interface Redirection

> While redirect URIs using the name localhost (i.e., http://localhost:{port}/{path}) function similarly to loopback IP redirects, the use of localhost is NOT RECOMMENDED. Specifying a redirect URI with the loopback IP literal rather than localhost avoids inadvertently listening on network interfaces other than the loopback interface. It is also less susceptible to client-side firewalls and misconfigured host name resolution on the user's device.

Earlier assessment: Historical Draft13 Loopback Interface Redirection clause reviewed with the corresponding oauth21-17-b0561 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0540  (oauth21-13; set aside as external-native-application-platform)
Heading: Loopback Interface Redirection

> Clients SHOULD NOT assume that the device supports a particular version of the Internet Protocol. It is RECOMMENDED that clients attempt to bind to the loopback interface using both IPv4 and IPv6 and use whichever is available.

Earlier assessment: Historical Draft13 Loopback Interface Redirection clause reviewed with the corresponding oauth21-17-b0564 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-13-b0544  (oauth21-13; set aside as external-native-application-platform)
Heading: Private-Use URI Scheme Redirection

> When choosing a URI scheme to associate with the app, apps MUST use a URI scheme based on a domain name under their control, expressed in reverse order, as recommended by [RFC7595] for private-use URI schemes.

Earlier assessment: Historical Draft13 Private-Use URI Scheme Redirection clause reviewed with the corresponding oauth21-17-b0568 requirement and its enclosing grant/role. This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0438  (oauth21-17; set aside as external-bearer-sending-client)
Heading: Validate TLS Certificate Chains

> The client MUST validate the TLS certificate chain when making requests to protected resources. Failing to do so may enable DNS hijacking attacks to steal the token and gain unintended access.

Earlier assessment: These are transmission requirements for a bearer-sending resource client. This package provides an issuer/resource server and a pinned Google login code-exchange client, which does not call a bearer-protected Google API. It does not ship a general MCP/browser/native bearer sender. Its resource-side header enforcement and UserInfo form parsing are separately tested and are not presented as external client conformance.

## oauth21-17-b0484  (oauth21-17; set aside as external-end-user-credential-provider)
Heading: Credentials-Guessing Attacks

> The authorization server MUST utilize other means to protect credentials intended for use by end-users.

Earlier assessment: The implementation does not issue passwords or other credentials for end-user memorization/entry. Resource owners authenticate at the configured Google provider; generated codes/tokens/client secrets are machine credentials covered separately. The provider remains responsible for its end-user credential protections.

## oauth21-17-b0528  (oauth21-17; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> For this defense, clients MUST use a distinct redirect URI for each issuer they interact with.

Earlier assessment: These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-17-b0529  (oauth21-17; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> Clients MUST check that the authorization response was received from the correct issuer by comparing the distinct redirect URI for the issuer to the URI at which the authorization response was received. If there is a mismatch, the client MUST abort the flow.

Earlier assessment: These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-17-b0532  (oauth21-17; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> This defense SHOULD therefore only be used if other options are not available.

Earlier assessment: These clauses describe client mix-up defenses for a client interacting with multiple authorization servers. This package does not provide such a client: its Google relying party pins one provider and its issuer/resource components receive protocol requests. Emitting iss downstream is not presented as implementing RFC9207 validation in an external client.

## oauth21-17-b0546  (oauth21-17; set aside as external-native-application-platform)
Heading: Using Inter-App URI Communication for OAuth in Native Apps

> Native apps MUST use an external user agent to perform OAuth authorization requests. This is achieved by opening the authorization request in the browser (detailed in [authorization-request-native-app]) and using a redirect URI that will return the authorization response to the native app (defined in [authorization-response-native-app]).

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0549  (oauth21-17; set aside as external-native-application-platform)
Heading: Initiating the Authorization Request from a Native App

> After constructing the authorization request URL, the app uses platform-specific APIs to open the URL in an external user agent. Typically, the external user agent used is the default browser, that is, the application configured for handling http and https scheme URIs on the system; however, different browser selection criteria and other categories of external user agents MAY be used.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0550  (oauth21-17; set aside as external-native-application-platform)
Heading: Initiating the Authorization Request from a Native App

> This specification focuses on the browser as the RECOMMENDED external user agent for native apps. An external user agent designed specifically for user authorization and capable of processing authorization requests and responses like a browser MAY also be used. Other external user agents, such as a native app provided by the authorization server, may meet the criteria set out in this specification, including using the same redirect URI properties, but their use is out of scope for this specification.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0551  (oauth21-17; set aside as external-native-application-platform)
Heading: Initiating the Authorization Request from a Native App

> Some platforms support a browser feature known as "in-app browser tabs", where an app can present a tab of the browser within the app context without switching apps, but still retain key benefits of the browser such as a shared authentication state and security context. On platforms where they are supported, it is RECOMMENDED, for usability reasons, that apps use in-app browser tabs for the authorization request.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0556  (oauth21-17; set aside as external-native-application-platform)
Heading: Claimed "https" Scheme URI Redirection

> App-claimed https scheme redirect URIs have some advantages compared to other native app redirect options in that the identity of the destination app is guaranteed to the authorization server by the operating system. For this reason, native apps SHOULD use them over the other options where possible.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0561  (oauth21-17; set aside as external-native-application-platform)
Heading: Loopback Interface Redirection

> While redirect URIs using the name localhost (i.e., http://localhost:{port}/{path}) function similarly to loopback IP redirects, the use of localhost is NOT RECOMMENDED. Specifying a redirect URI with the loopback IP literal rather than localhost avoids inadvertently listening on network interfaces other than the loopback interface. It is also less susceptible to client-side firewalls and misconfigured host name resolution on the user's device.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0564  (oauth21-17; set aside as external-native-application-platform)
Heading: Loopback Interface Redirection

> Clients SHOULD NOT assume that the device supports a particular version of the Internet Protocol. It is RECOMMENDED that clients attempt to bind to the loopback interface using both IPv4 and IPv6 and use whichever is available.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0568  (oauth21-17; set aside as external-native-application-platform)
Heading: Private-Use URI Scheme Redirection

> When choosing a URI scheme to associate with the app, apps MUST use a URI scheme based on a domain name under their control, expressed in reverse order, as recommended by [RFC7595] for private-use URI schemes.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0585  (oauth21-17; set aside as external-native-application-platform)
Heading: Loopback Redirect Considerations in Native Apps

> Clients SHOULD open the network port only when starting the authorization request and close it once the response is returned.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0586  (oauth21-17; set aside as external-native-application-platform)
Heading: Loopback Redirect Considerations in Native Apps

> Clients SHOULD listen on the loopback network interface only, in order to avoid interference by other network actors.

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0587  (oauth21-17; set aside as external-native-application-platform)
Heading: Loopback Redirect Considerations in Native Apps

> Clients SHOULD use loopback IP literals rather than the string localhost as described in [loopback-interface-redirection].

Earlier assessment: This is a native-client platform obligation or recommendation about launching a browser, registering a controlled private scheme, claiming HTTPS links or binding local sockets. The package validates supported native redirect syntax on the server, but ships no native application launcher/OS-link or loopback listener implementation. Server-side lexical acceptance is not claimed to prove external app ownership or platform behavior.

## oauth21-17-b0596  (oauth21-17; set aside as external-browser-application-architecture)
Heading: Backend for Frontend

> The BFF MUST act as a confidential client ([client-types]) by establishing credentials with the authorization server, and MUST use the authorization code grant ([authorization-code-grant]) to obtain an access token.

Earlier assessment: The package does not ship a browser BFF or token-mediating backend application architecture. It supplies issuer/resource workflows and a Google login relying party, not the separate application component described by this conditional deployment pattern. Confidential token authentication support is reviewed independently.

## oauth21-17-b0599  (oauth21-17; set aside as external-browser-application-architecture)
Heading: Token-Mediating Backend

> The token-mediating backend MUST act as a confidential client ([client-types]) and MUST use the authorization code grant ([authorization-code-grant]) to obtain an access token.

Earlier assessment: The package does not ship a browser BFF or token-mediating backend application architecture. It supplies issuer/resource workflows and a Google login relying party, not the separate application component described by this conditional deployment pattern. Confidential token authentication support is reviewed independently.

## oauth21-17-b0610  (oauth21-17; set aside as external-browser-oauth-client)
Heading: In-Browser Communication in Browser-Based Applications

> It is common for a browser-based application to execute the OAuth flow in a secondary window, such as a pop-up or an iframe, rather than redirecting the primary window. If the app and the authorization server are invoked in different frames, they use in-browser communication techniques such as the postMessage API [WHATWG.WebMessaging] instead of top-level redirections. To guarantee the confidentiality and authenticity of these messages, both the initiator origin and the receiver origin of a postMessage MUST be verified using the mechanisms provided by the postMessage API.

Earlier assessment: These clauses govern browser OAuth client token isolation and in-browser postMessage/worker/cookie storage. This service does not deliver such a client or use postMessage to transmit tokens; its own session cookie is server-owned, HttpOnly and browser-bound. It does not certify token handling in external browser applications.

## oauth21-17-b0611  (oauth21-17; set aside as external-browser-oauth-client)
Heading: In-Browser Communication in Browser-Based Applications

> See [RFC9700] for further details about the security of in-browser communication flows and the countermeasures that browser-based apps and authorization servers MUST apply to defend against these attacks.

Earlier assessment: These clauses govern browser OAuth client token isolation and in-browser postMessage/worker/cookie storage. This service does not deliver such a client or use postMessage to transmit tokens; its own session cookie is server-owned, HttpOnly and browser-bound. It does not certify token handling in external browser applications.

## oauth21-17-b0614  (oauth21-17; set aside as external-browser-oauth-client)
Heading: Token Storage in Browser-Based Applications

> Storing tokens using the browser's JavaScript Cookie API is NOT RECOMMENDED. Because such a cookie is associated with the domain of the browser-based application, the browser will also send the token to the server hosting the app on subsequent requests, exposing the token beyond its intended recipient. This is different from the use of cookies by a BFF ([browser-based-apps-bff]), where the cookie is inaccessible to JavaScript and is intended to be sent to the backend.

Earlier assessment: These clauses govern browser OAuth client token isolation and in-browser postMessage/worker/cookie storage. This service does not deliver such a client or use postMessage to transmit tokens; its own session cookie is server-owned, HttpOnly and browser-bound. It does not certify token handling in external browser applications.

## oauth21-17-b0615  (oauth21-17; set aside as external-browser-oauth-client)
Heading: Token Storage in Browser-Based Applications

> When a Service Worker [W3C.service-workers] or Web Worker is used to isolate tokens from the app's execution context, it MUST NOT store those tokens in a persistent storage API that is shared with the main window.

Earlier assessment: These clauses govern browser OAuth client token isolation and in-browser postMessage/worker/cookie storage. This service does not deliver such a client or use postMessage to transmit tokens; its own session cookie is server-owned, HttpOnly and browser-bound. It does not certify token handling in external browser applications.

## oidc-core-b0283  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.8.  Authentication Response Validation

> When using the Implicit Flow, the Client MUST validate the response as follows:

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0284  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.8.  Authentication Response Validation

> Verify that the response conforms to Section 5 of [OAuth.Responses] (de Medeiros, B., Ed., Scurtescu, M., Tarjan, P., and M. Jones, “OAuth 2.0 Multiple Response Type Encoding Practices,” February 2014.).

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0285  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.8.  Authentication Response Validation

> Follow the validation rules in RFC 6749, especially those in Sections 4.2.2 and 10.12.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0286  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.8.  Authentication Response Validation

> Follow the ID Token validation rules in Section 3.2.2.11 (ID Token Validation).

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0287  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.8.  Authentication Response Validation

> Follow the Access Token validation rules in Section 3.2.2.9 (Access Token Validation), unless the response_type value used is id_token.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0289  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.9.  Access Token Validation

> To validate an Access Token issued from the Authorization Endpoint with an ID Token, the Client SHOULD do the following:

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0293  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.9.  Access Token Validation

> The value of at_hash in the ID Token MUST match the value produced in the previous step.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0301  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.11.  ID Token Validation

> When using the Implicit Flow, the contents of the ID Token MUST be validated in the same manner as for the Authorization Code Flow, as defined in Section 3.1.3.7 (ID Token Validation), with the exception of the differences specified in this section.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0303  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.11.  ID Token Validation

> The Client MUST validate the signature of the ID Token according to JWS (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Signature (JWS),” May 2015.) [JWS] using the algorithm specified in the alg Header Parameter of the JOSE Header.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0304  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 3.2.2.11.  ID Token Validation

> The value of the nonce Claim MUST be checked to verify that it is the same value as the one that was sent in the Authentication Request. The Client SHOULD check the nonce value for replay attacks. The precise method for detecting replay attacks is Client specific.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0409  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 5.3.1.  UserInfo Request

> The Client sends the UserInfo Request using either HTTP GET or HTTP POST. The Access Token obtained from an OpenID Connect Authentication Request MUST be sent as a Bearer Token, per Section 2 of OAuth 2.0 Bearer Token Usage (Jones, M. and D. Hardt, “The OAuth 2.0 Authorization Framework: Bearer Token Usage,” October 2012.) [RFC6750].

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0410  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 5.3.1.  UserInfo Request

> It is RECOMMENDED that the request use the HTTP GET method and the Access Token be sent using the Authorization header field.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0416  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 5.3.2.  Successful UserInfo Response

> NOTE: Due to the possibility of token substitution attacks (see Section 16.11 (Token Substitution)), the UserInfo Response is not guaranteed to be about the End-User identified by the sub (subject) element of the ID Token. The sub Claim in the UserInfo Response MUST be verified to exactly match the sub Claim in the ID Token; if they do not match, the UserInfo Response values MUST NOT be used.

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0423  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 5.3.4.  UserInfo Response Validation

> The Client MUST validate the UserInfo Response as follows:

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0427  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 5.3.4.  UserInfo Response Validation

> If the response was signed, the Client SHOULD validate the signature according to JWS (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Signature (JWS),” May 2015.) [JWS].

Earlier assessment: The service is not an implicit-flow RP or UserInfo-consuming RP. Its sole upstream OIDC integration is the Google authorization-code flow, and the generic authentication port returns a trusted identity rather than consuming arbitrary OIDC responses. Downstream implicit issuance/UserInfo serving are separately implemented.

## oidc-core-b0549  (oidc-core; set aside as unoffered-relying-party-role)
Heading: 6.2.1.  URI Referencing the Request Object

> If the Request Object includes requested values for Claims, it MUST NOT be revealed to anybody but the Authorization Server. As such, the request_uri MUST have appropriate entropy for its lifetime. It is RECOMMENDED that it be removed if it is known that it will not be used again or after a reasonable timeout unless access control measures are taken.

Earlier assessment: This requirement is on the RP publishing a Request Object containing requested individual claims. The service does not publish Request Objects in its fixed upstream Google RP role, and individual claims_parameter support is disabled downstream.

## oidc-discovery-b0023  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.  OpenID Provider Issuer Discovery

> Issuer discovery is OPTIONAL; if a Relying Party knows the OP's Issuer location through an out-of-band mechanism, it can skip this step and proceed to Section 4 (Obtaining OpenID Provider Configuration Information).

Earlier assessment: The Google relationship uses configured authorization, token and key URLs in adapters.mjs, so the optional end-user-identifier-to-issuer discovery step is not selected. This exemption concerns that preliminary step, not publication of the local provider configuration.

## oidc-discovery-b0030  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.  OpenID Provider Issuer Discovery

> To start discovery of OpenID endpoints, the End-User supplies an Identifier to the Relying Party. Any Web input form MUST employ Cross-Site Request Forgery (CSRF) prevention [OWASP.CSRF] (OWASP, “Cross-Site Request Forgery Prevention Cheat Sheet,” .).

Earlier assessment: There is no end-user identifier entry form for choosing an upstream issuer: Google is fixed in config(). Consequently the WebFinger discovery input-form CSRF obligation is outside this feature set; downstream consent CSRF is a separate applicable obligation.

## oidc-discovery-b0031  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.  OpenID Provider Issuer Discovery

> The RP applies normalization rules to the Identifier to determine the Resource and Host. Then it makes an HTTP GET request to the Host's WebFinger (Jones, P., Salgueiro, G., Jones, M., and J. Smarr, “WebFinger,” September 2013.) [RFC7033] endpoint with the resource parameter to obtain the location of the requested service. Use of the rel parameter in the request with a value of http://openid.net/specs/connect/1.0/issuer is also RECOMMENDED to narrow the response to the specific link relation type needed.

Earlier assessment: No WebFinger GET, resource normalization or issuer-relation query is performed. The configured Google issuer bypasses this optional RP discovery stage, so neither the WebFinger request requirement nor its recommended rel filter is exercised.

## oidc-discovery-b0036  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.1.  Identifier Normalization

> The user input Identifier SHOULD be a URL or URI relative reference defined in RFC 3986 (Berners-Lee, T., Fielding, R., and L. Masinter, “Uniform Resource Identifier (URI): Generic Syntax,” January 2005.) [RFC3986]. The user input Identifier MUST include the authority component.

Earlier assessment: The RP does not accept user-input discovery identifiers. Authority-component validation and URL/relative-reference recommendations for that input are not required by the configured Google relationship.

## oidc-discovery-b0038  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.1.  Identifier Normalization

> The Identifier normalization rules MAY be extended by additional specifications to enable other identifier types such as telephone numbers or XRIs (Reed, D. and D. McAlpin, “Extensible Resource Identifier (XRI) Syntax V2.0,” November 2005.) [XRI_Syntax_2.0] to also be used.

Earlier assessment: Telephone-number and XRI discovery identifier extensions are permissive extension points, and no such extensions are selected. Their omission does not remove any obligation on ordinary provider metadata publication.

## oidc-discovery-b0042  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.1.1.  User Input Identifier Types

> All other user input Identifiers MUST be treated as a URI in one of the forms scheme "://" authority path-abempty [ "?" query ] [ "#" fragment ] or authority path-abempty [ "?" query ] [ "#" fragment ] or scheme ":" path-rootless, per RFC 3986 (Berners-Lee, T., Fielding, R., and L. Masinter, “Uniform Resource Identifier (URI): Generic Syntax,” January 2005.) [RFC3986].

Earlier assessment: The three URI parsing forms describe normalization of RP-entered discovery identifiers. This provider has no arbitrary-identifier discovery parser, so this MUST is outside the enabled fixed-Google RP flow rather than implemented by the authorization redirect parser.

## oidc-discovery-b0044  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.1.1.  User Input Identifier Types

> NOTE: The user input Identifier MAY be in the form of userinfo@host. For the End-User, this would normally be perceived as being an e-mail address. However, it is also a valid userpart "@" host section of an acct URI [RFC7565] (Saint-Andre, P., “The 'acct' URI Scheme,” May 2015.), and this specification treats it such as to exclude various extra strings allowed in addr-spec of RFC 5322 (Resnick, P., Ed., “Internet Message Format,” October 2008.) [RFC5322].

Earlier assessment: Email-shaped discovery identifiers and acct URI interpretation are optional user-input forms. Neither is accepted as an issuer-selection input; local account mapping by Google issuer/subject is unrelated and is not used as evidence for this clause.

## oidc-discovery-b0051  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.1.2.  Normalization Steps

> If the resulting URI contains a fragment component, it MUST be stripped off, together with the fragment delimiter character "#".

Earlier assessment: Fragment stripping here applies to the normalized WebFinger discovery identifier. No such identifier normalization pipeline exists; the issuer startup check rejects fragments for its different configuration purpose, which does not implement this RP algorithm.

## oidc-discovery-b0069  (oidc-discovery; set aside as optional-relying-party-issuer-discovery)
Heading: 2.2.4.  User Input using "acct" URI Syntax

> NOTE: It is common for sites to use e-mail addresses as local identifiers for accounts at those sites, even though the domain in the e-mail address is not one controlled by the site. For instance, the site example.org might have a local account named joe@example.com. This specification uses acct: URIs as defined by [RFC7565] (Saint-Andre, P., “The 'acct' URI Scheme,” May 2015.) to represent such accounts during WebFinger discovery. Such an example is acct:joe%40example.com@example.org. End-Users MAY input values like joe@example.com@example.org to initiate discovery on such accounts.

Earlier assessment: The double-at-sign example describes a permitted acct identifier for WebFinger accounts whose local names resemble email addresses. The configured Google flow offers no account-identifier discovery input, so this allowed syntax is not an advertised capability.

## oidc-discovery-b0137  (oidc-discovery; set aside as external-openid-discovery-relying-party)
Heading: 7.2.  Impersonation Attacks

> TLS certificate checking MUST be performed by the RP, as described in Section 7.1 (TLS Requirements), when making an OpenID Provider Configuration Request. Checking that the server certificate is valid for the Issuer URL prevents man-in-middle and DNS-based attacks. These attacks could cause an RP to be tricked into using an attacker's keys and endpoints, which would enable impersonation of the legitimate Issuer. If an attacker can accomplish this, they can access the accounts of any existing users at the affected RP that can be logged into using the OP that they are impersonating.

Earlier assessment: The package does not supply a dynamically discovering OpenID RP. Its Google login implementation statically pins the provider endpoints and verification key source, while the Dynamic OP publishes metadata. Generic RP retrieval/certificate/issuer equality obligations are therefore external, and provider publication is not used as a substitute for consumer validation.

## oidc-discovery-b0138  (oidc-discovery; set aside as external-openid-discovery-relying-party)
Heading: 7.2.  Impersonation Attacks

> An attacker may also attempt to impersonate an OpenID Provider by publishing a Discovery document that contains an issuer Claim using the Issuer URL of the OP being impersonated, but with its own endpoints and signing keys. This would enable it to issue ID Tokens as that OP, if accepted by the RP. To prevent this, RPs MUST ensure that the Issuer URL they are using for the Configuration Request exactly matches the value of the issuer Claim in the OP Metadata document received by the RP and that this also exactly matches the iss Claim value in ID Tokens that are supposed to be from that Issuer.

Earlier assessment: The package does not supply a dynamically discovering OpenID RP. Its Google login implementation statically pins the provider endpoints and verification key source, while the Dynamic OP publishes metadata. Generic RP retrieval/certificate/issuer equality obligations are therefore external, and provider publication is not used as a substitute for consumer validation.

## rfc6750-b0062  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> When sending the access token in the HTTP request entity-body, the client adds the access token to the request-body using the "access_token" parameter. The client MUST NOT use this method unless all of the following conditions are met:

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0071  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> o The content to be encoded in the entity-body MUST consist entirely of ASCII [USASCII] characters.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0072  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> o The HTTP request method is one for which the request-body has defined semantics. In particular, this means that the "GET" method MUST NOT be used.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0077  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> The "application/x-www-form-urlencoded" method SHOULD NOT be used except in application contexts where participating browsers do not have access to the "Authorization" request header field. Resource servers MAY support this method.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0082  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> The HTTP request URI query can include other request-specific parameters, in which case the "access_token" parameter MUST be properly separated from the request-specific parameters using "&" character(s) (ASCII code 38).

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0090  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> Clients using the URI Query Parameter method SHOULD also send a Cache-Control header containing the "no-store" option. Server success (2XX status) responses to these requests SHOULD contain a Cache-Control header with the "private" option.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0091  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> Because of the security weaknesses associated with the URI method (see Section 5), including the high likelihood that the URL containing the access token will be logged, it SHOULD NOT be used unless it is impossible to transport the access token in the "Authorization" request header field or the HTTP request entity-body. Resource servers MAY support this method.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0155  (rfc6750; set aside as external-bearer-client conditional-token-encryption)
Heading: 

> disclosure via the communication channel. For those cases where the client is prevented from observing the contents of the token, token encryption MUST be applied in addition to the usage of TLS protection. As a further defense against token disclosure, the client MUST validate the TLS certificate chain when making requests to protected resources, including checking the Certificate Revocation List (CRL) [RFC5280].

Earlier assessment: The selected self-contained signed JWT is intentionally visible to its owning client; the conditional branch requiring token-content encryption is not selected. The remainder requires the presenting bearer client to validate the protected-resource certificate chain, including CRL treatment. This repository exposes AS/RS endpoints and an upstream authorization client, not a general downstream bearer-resource client SDK. Those consumer TLS checks remain explicit external-client obligations, not a provider feature claimed from loopback fixtures.

## rfc6750-b0166  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> Safeguard bearer tokens: Client implementations MUST ensure that bearer tokens are not leaked to unintended parties, as they will be able to use them to gain access to protected resources. This is the primary security consideration when using bearer tokens and underlies all the more specific recommendations that follow.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0167  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> Validate TLS certificate chains: The client MUST validate the TLS certificate chain when making requests to protected resources. Failing to do so may enable DNS hijacking attacks to steal the token and gain unintended access.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc6750-b0168  (rfc6750; set aside as external-bearer-resource-client)
Heading: 

> Always use TLS (https): Clients MUST always use TLS [RFC5246] (https) or equivalent transport security when making requests with bearer tokens. Failing to do so exposes the token to numerous attacks that could give attackers unintended access.

Earlier assessment: The enclosing clauses describe a bearer-sending resource client and optional form/query transports. This package provides the receiving resource service and a Google code/ID-token login flow, not a general bearer API client. The MCP resource selects header-only credentials and rejects URI/body ambiguity; this is not a claim that external clients implement their storage, caching or TLS rules.

## rfc7591-b0145  (rfc7591; set aside as external-software-publisher)
Heading: 

> software_id A unique identifier string (e.g., a Universally Unique Identifier (UUID)) assigned by the client developer or software publisher used by registration endpoints to identify the client software to be dynamically registered. Unlike "client_id", which is issued by the authorization server and SHOULD vary between instances, the "software_id" SHOULD remain the same for all instances of the client software. The "software_id" SHOULD remain the same across

Earlier assessment: The stability and version-update semantics concern identifiers chosen by the client software publisher. The selected server does not interpret software_id/software_version as identity or correlate registrations from them; these optional fields cannot grant trust or cause false deduplication.

## rfc7591-b0150  (rfc7591; set aside as external-software-publisher)
Heading: 

> software_version A version identifier string for the client software identified by "software_id". The value of the "software_version" SHOULD change on any update to the client software identified by the same "software_id". The value of this field is intended to be compared using string equality matching and no other comparison semantics are defined by this specification. The value of this field is outside the scope of this specification, but it is not intended to be human readable and is usually opaque to the client and authorization server. The definition of what constitutes an update to client software that would trigger a change to this value is specific to the software itself and is outside the scope of this specification.

Earlier assessment: The stability and version-update semantics concern identifiers chosen by the client software publisher. The selected server does not interpret software_id/software_version as identity or correlate registrations from them; these optional fields cannot grant trust or cause false deduplication.

## rfc7591-b0266  (rfc7591; set aside as external-registration-client)
Heading: 

> Other members MAY also be included and, if they are not understood, they MUST be ignored.

Earlier assessment: In its error-response context, the unknown-member rule applies to the dynamic registration client consuming server errors. This product provides the registration AS endpoint, not a general DCR client parser; ignoring unknown incoming registration metadata is a different obligation.

## rfc8414-b0121  (rfc8414; set aside as external-discovery-metadata-consuming-client)
Heading: 

> Therefore, comparisons between JSON strings and other Unicode strings MUST be performed as specified below:

Earlier assessment: These rules govern processing/validating retrieved discovery metadata before a consuming client trusts it, including JSON unescaping, exact code-point comparison and abort on failed validation. The package publishes provider/resource metadata but supplies no generic remote issuer/resource discovery consumer; its Google relying party statically pins its endpoints. Own JWT/registration string validation is reviewed separately and is not substituted for this unoffered metadata-consuming client role.

## rfc8414-b0139  (rfc8414; set aside as external-authorization-server-discovery-client)
Heading: 

> TLS certificate checking MUST be performed by the client, as described in Section 6.1, when making an authorization server metadata request. Checking that the server certificate is valid for the issuer identifier URL prevents man-in-middle and DNS-based

Earlier assessment: The metadata certificate-validation requirement applies to a consuming authorization-server discovery client. This service does not provide a generic AS discovery client; Google endpoints are statically pinned. The separate supplied document-fetch processor does verify TLS for its own CIMD/JWKS/Request-URI duties, without claiming every external discovery client does so.

## rfc9068-b0082  (rfc9068; set aside as external-access-token-client)
Heading: Privacy Considerations

> The client MUST NOT inspect the content of the access token: the authorization server and the resource server might decide to change the token format at any time (for example, by switching from this profile to opaque tokens); hence, any logic in the client relying on the ability to read the access token content would break without recourse. The OAuth 2.0 framework assumes that access tokens are treated as opaque by clients. Administrators of authorization servers should also take into account that the content of an access token is visible to the client. Whenever client access to the access token content presents privacy issues for a given scenario, the authorization server needs to take explicit steps to prevent them.

Earlier assessment: The generic OAuth client in this paragraph must treat the bearer access token as opaque. The service is the issuing AS and intended resource server, which must inspect/verify its own token. Its Google relying party reads the ID token for authentication and does not inspect or use the Google access token. External bearer-consuming clients are not shipped.

## rfc9207-b0045  (rfc9207; set aside as external-rfc9207-or-multiple-issuer-client)
Heading: Validating the Issuer Identifier

> In general, clients that support this specification MAY accept authorization responses that do not contain the iss parameter or reject them and exclusively support authorization servers that provide the iss parameter in the authorization response. Local policy or configuration can determine when to accept such responses, and specific guidance is out of scope for this specification.

Earlier assessment: These are client-side response-issuer/multi-AS validation rules. The package emits RFC9207 iss as an authorization server but does not implement a generic RFC9207 discovery/client capability tracker; its Google RP pins one provider and uses its separately validated ID token. It does not receive a front-channel ID token/JARM response or certify downstream clients. Server emission is reviewed independently.

## rfc9207-b0047  (rfc9207; set aside as external-rfc9207-or-multiple-issuer-client)
Heading: Validating the Issuer Identifier

> [RFC6749] already mandates that clients that do not support this specification MUST ignore the unrecognized iss parameter.

Earlier assessment: These are client-side response-issuer/multi-AS validation rules. The package emits RFC9207 iss as an authorization server but does not implement a generic RFC9207 discovery/client capability tracker; its Google RP pins one provider and uses its separately validated ID token. It does not receive a front-channel ID token/JARM response or certify downstream clients. Server emission is reviewed independently.

## rfc9207-b0054  (rfc9207; set aside as external-rfc9207-or-multiple-issuer-client)
Heading: Security Considerations

> There are also alternative countermeasures to mix-up attacks. When an authorization response already includes an authorization server's issuer identifier by other means and this identifier is checked as laid out in [iss_parameter_validation], the use and verification of the iss parameter is not necessary and MAY be omitted. For example, this is the case when OpenID Connect response types that return an ID Token from the authorization endpoint (e.g., response_type=code id_token) or [JARM] are used. However, if a client receives an authorization response that contains multiple issuer identifiers, the client MUST reject the response if these issuer identifiers do not match. The details of alternative countermeasures are outside of the scope of this specification.

Earlier assessment: These are client-side response-issuer/multi-AS validation rules. The package emits RFC9207 iss as an authorization server but does not implement a generic RFC9207 discovery/client capability tracker; its Google RP pins one provider and uses its separately validated ID token. It does not receive a front-channel ID token/JARM response or certify downstream clients. Server emission is reviewed independently.

## rfc9700-b0107  (rfc9700; set aside as unselected-multiple-authorization-server-client)
Heading: Protecting Redirect-Based Flows

> In the absence of these options, clients MAY instead use distinct redirection URIs to identify authorization endpoints and token endpoints, as described in [mixupcountermeasures].

Earlier assessment: These branches define alternative mix-up defenses for clients communicating with multiple authorization servers. The provided relying party pins one Google provider and callback/token-endpoint pair; the package supplies no generic multi-AS discovery/router client. Downstream issuer emission is separately verified and is not counted as implementation of an external consumer validator.

## rfc9700-b0244  (rfc9700; set aside as unselected-multiple-authorization-server-client)
Heading: Countermeasures

> For both defenses, clients MUST store, for each authorization request, the issuer they sent the authorization request to and bind this information to the user agent. The issuer serves, via the associated metadata, as an abstract identifier for the combination of the authorization endpoint and token endpoint that are to be used in the flow. If an issuer identifier is not available (for example, if neither OAuth Authorization Server Metadata [RFC8414] nor OpenID Connect Discovery [OpenID.Discovery] is used), a different unique identifier for this tuple or the tuple itself can be used instead. For brevity of presentation, such a deployment-specific identifier will be subsumed under the issuer (or issuer identifier) in the following.

Earlier assessment: These branches define alternative mix-up defenses for clients communicating with multiple authorization servers. The provided relying party pins one Google provider and callback/token-endpoint pair; the package supplies no generic multi-AS discovery/router client. Downstream issuer emission is separately verified and is not counted as implementation of an external consumer validator.

## rfc9700-b0250  (rfc9700; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Issuer Identification

> In both cases, the iss value MUST be evaluated according to [RFC9207].

Earlier assessment: These branches define alternative mix-up defenses for clients communicating with multiple authorization servers. The provided relying party pins one Google provider and callback/token-endpoint pair; the package supplies no generic multi-AS discovery/router client. Downstream issuer emission is separately verified and is not counted as implementation of an external consumer validator.

## rfc9700-b0252  (rfc9700; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> For this defense, clients MUST use a distinct redirection URI for each issuer they interact with.

Earlier assessment: These branches define alternative mix-up defenses for clients communicating with multiple authorization servers. The provided relying party pins one Google provider and callback/token-endpoint pair; the package supplies no generic multi-AS discovery/router client. Downstream issuer emission is separately verified and is not counted as implementation of an external consumer validator.

## rfc9700-b0253  (rfc9700; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> Clients MUST check that the authorization response was received from the correct issuer by comparing the distinct redirection URI for the issuer to the URI where the authorization response was received on. If there is a mismatch, the client MUST abort the flow.

Earlier assessment: These branches define alternative mix-up defenses for clients communicating with multiple authorization servers. The provided relying party pins one Google provider and callback/token-endpoint pair; the package supplies no generic multi-AS discovery/router client. Downstream issuer emission is separately verified and is not counted as implementation of an external consumer validator.

## rfc9700-b0256  (rfc9700; set aside as unselected-multiple-authorization-server-client)
Heading: Mix-Up Defense via Distinct Redirect URIs

> This defense SHOULD therefore only be used if other options are not available.

Earlier assessment: These branches define alternative mix-up defenses for clients communicating with multiple authorization servers. The provided relying party pins one Google provider and callback/token-endpoint pair; the package supplies no generic multi-AS discovery/router client. Downstream issuer emission is separately verified and is not counted as implementation of an external consumer validator.

## rfc9728-b0079  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: Protected Resource Metadata Validation

> The resource value returned MUST be identical to the protected resource's resource identifier value into which the well-known URI path suffix was inserted to create the URL used to retrieve the metadata. If these values are not identical, the data contained in the response MUST NOT be used.

Earlier assessment: These are requirements for a client consuming protected-resource metadata, including resource equality, certificate checking and SSRF-safe discovery. This package publishes and challenges with its own resource metadata but does not ship the generic MCP/resource-metadata discovery client. Its separate HTTPS document processor has DNS-pinning/private-address defenses for its actual CIMD/JWKS duties, not an assertion about external consumers.

## rfc9728-b0080  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: Protected Resource Metadata Validation

> If the protected resource metadata was retrieved from a URL returned by the protected resource via the WWW-Authenticate resource_metadata parameter, then the resource value returned MUST be identical to the URL that the client used to make the request to the resource server. If these values are not identical, the data contained in the response MUST NOT be used.

Earlier assessment: These are requirements for a client consuming protected-resource metadata, including resource equality, certificate checking and SSRF-safe discovery. This package publishes and challenges with its own resource metadata but does not ship the generic MCP/resource-metadata discovery client. Its separate HTTPS document processor has DNS-pinning/private-address defenses for its actual CIMD/JWKS duties, not an assertion about external consumers.

## rfc9728-b0109  (rfc9728; set aside as external-discovery-metadata-consuming-client)
Heading: String Operations

> Therefore, comparisons between JSON strings and other Unicode strings MUST be performed as specified below:

Earlier assessment: These rules govern processing/validating retrieved discovery metadata before a consuming client trusts it, including JSON unescaping, exact code-point comparison and abort on failed validation. The package publishes provider/resource metadata but supplies no generic remote issuer/resource discovery consumer; its Google relying party statically pins its endpoints. Own JWT/registration string validation is reviewed separately and is not substituted for this unoffered metadata-consuming client role.

## rfc9728-b0110  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: String Operations

> Remove any JSON-applied escaping to produce an array of Unicode code points.

Earlier assessment: This comparison sequence governs clients validating retrieved protected-resource metadata. The service is the metadata publisher and does not ship that consuming client. Its own exact issuer/resource comparisons and JSON handling are separately reviewed, rather than being presented as a generic remote-resource metadata validator.

## rfc9728-b0111  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: String Operations

> Unicode Normalization [USA15] MUST NOT be applied at any point to either the JSON string or the string it is to be compared against.

Earlier assessment: This comparison sequence governs clients validating retrieved protected-resource metadata. The service is the metadata publisher and does not ship that consuming client. Its own exact issuer/resource comparisons and JSON handling are separately reviewed, rather than being presented as a generic remote-resource metadata validator.

## rfc9728-b0112  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: String Operations

> Comparisons between the two strings MUST be performed as a Unicode code-point-to-code-point equality comparison.

Earlier assessment: This comparison sequence governs clients validating retrieved protected-resource metadata. The service is the metadata publisher and does not ship that consuming client. Its own exact issuer/resource comparisons and JSON handling are separately reviewed, rather than being presented as a generic remote-resource metadata validator.

## rfc9728-b0117  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: Impersonation Attacks

> TLS certificate checking MUST be performed by the client as described in [RFC9525] when making a protected resource metadata request. Checking that the server certificate is valid for the resource identifier URL prevents adversary-in-the-middle and DNS-based attacks. These attacks could cause a client to be tricked into using an attacker's resource server, which would enable impersonation of the legitimate protected resource. If an attacker can accomplish this, they can access the resources that the affected client has access to, using the protected resource that they are impersonating.

Earlier assessment: These are requirements for a client consuming protected-resource metadata, including resource equality, certificate checking and SSRF-safe discovery. This package publishes and challenges with its own resource metadata but does not ship the generic MCP/resource-metadata discovery client. Its separate HTTPS document processor has DNS-pinning/private-address defenses for its actual CIMD/JWKS duties, not an assertion about external consumers.

## rfc9728-b0118  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: Impersonation Attacks

> An attacker may also attempt to impersonate a protected resource by publishing a metadata document that contains a resource metadata parameter using the resource identifier URL of the protected resource being impersonated but that contains information of the attacker's choosing. This would enable it to impersonate that protected resource, if accepted by the client. To prevent this, the client MUST ensure that the resource identifier URL it is using as the prefix for the metadata request exactly matches the value of the resource metadata parameter in the protected resource metadata document received by the client, as described in [PRConfigurationValidation].

Earlier assessment: These are requirements for a client consuming protected-resource metadata, including resource equality, certificate checking and SSRF-safe discovery. This package publishes and challenges with its own resource metadata but does not ship the generic MCP/resource-metadata discovery client. Its separate HTTPS document processor has DNS-pinning/private-address defenses for its actual CIMD/JWKS duties, not an assertion about external consumers.

## rfc9728-b0126  (rfc9728; set aside as external-protected-resource-metadata-client)
Heading: Server-Side Request Forgery (SSRF)

> The OAuth client is expected to fetch the authorization server metadata based on the value of the issuer in the resource server metadata. Since this specification enables clients to interoperate with RSs and ASes it has no prior knowledge of, this opens a risk for Server-Side Request Forgery (SSRF) attacks by malicious users or malicious resource servers. Clients SHOULD take appropriate precautions against SSRF attacks, such as blocking requests to internal IP address ranges. Further recommendations can be found in the Open Worldwide Application Security Project (OWASP) SSRF Prevention Cheat Sheet [OWASP.SSRF].

Earlier assessment: These are requirements for a client consuming protected-resource metadata, including resource equality, certificate checking and SSRF-safe discovery. This package publishes and challenges with its own resource metadata but does not ship the generic MCP/resource-metadata discovery client. Its separate HTTPS document processor has DNS-pinning/private-address defenses for its actual CIMD/JWKS duties, not an assertion about external consumers.

