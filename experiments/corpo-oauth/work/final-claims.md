# The last buildable claims

- **mcp-auth-b0021**: Implementations using alternative transports MUST follow established security best practices for their protocol.
- **mcp-registration-b0019**: Clients MAY use private_key_jwt for client authentication (e.g., for requests to the token endpoint) with appropriate JWKS configuration as described in Section 6.2 of Client ID Metadata Document
- **mcp-security-b0019**: MAY require additional attestation mechanisms for enhanced security
- **oauth21-13-b0079**: Implementations MAY also support additional transport-layer security mechanisms that meet their security requirements.
- **oauth21-13-b0161**: Not every authorization grant type utilizes both endpoints. Extension grant types MAY define additional endpoints as needed.
- **oauth21-17-b0081**: Implementations MAY also support additional transport-layer security mechanisms that meet their security requirements.
- **oauth21-17-b0173**: Not every authorization grant type utilizes both endpoints. Extension grant types MAY define additional endpoints as needed.
- **oauth21-17-b0615**: When a Service Worker [W3C.service-workers] or Web Worker is used to isolate tokens from the app's execution context, it MUST NOT store those tokens in a persistent storage API that is shared with the main window.
- **rfc7636-b0199**: If the code challenge method is "plain" and the code challenge is to be returned inside authorization "code" to achieve a stateless server, it MUST be encrypted in such a manner that only the server can decrypt and extract it.
- **rfc8725-b0071**: * Elliptic Curve Digital Signature Algorithm (ECDSA) signatures [ANSI-X962-2005] require a unique random value for every message that is signed. If even just a few bits of the random value are predictable across multiple messages, then the security of the signature scheme may be compromised. In the worst case, the private key may be recoverable by an attacker. To counter these attacks, JWT libraries SHOULD implement ECDSA using the deterministic approach defined in [RFC6979]. This approach is completely compatible with existing ECDSA verifiers and so can be implemented without new algorithm identifiers being required.
- **rfc9700-b0198**: If the origin and integrity of the authorization request containing the redirection URI can be verified, for example, when using [RFC9101] or [RFC9126] with client authentication, the authorization server MAY trust the redirection URI without further checks.
- **rfc9728-b0101**: This parameter MAY also be used in WWW-Authenticate responses using authorization schemes other than "Bearer" [RFC6750], such as the DPoP scheme defined by [RFC9449].
- **rfc9728-b0107**: Resource servers MAY return other WWW-Authenticate headers indicating various authentication schemes. This allows the resource server to support clients that may or may not implement this specification and allows clients to choose their preferred authentication scheme.
