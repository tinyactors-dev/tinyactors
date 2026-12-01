# registration: 111 claims not built

## cimd-00-b0040  (cimd-00; set aside as optional-unselected-jwt-client-authentication)
Heading: Client Authentication

> Since the client establishes its own registration data at the authorization server, prior coordination of client credentials is not possible. However, clients MAY establish credentials at the authorization server by using authentication methods that use public/private key pairs, by publishing the public key in their metadata document.

Earlier assessment: These paragraphs permit external clients to establish asymmetric credentials and illustrate private_key_jwt. JWT client authentication is optional and unselected by this AS: unsupported private_key_jwt metadata cannot create a confidential CIMD client. Public keys used for Request Object signatures do not imply support for this separate authentication feature.

## cimd-00-b0041  (cimd-00; set aside as optional-unselected-jwt-client-authentication)
Heading: Client Authentication

> For example, the client MAY include the following properties in its metadata document to establish a public key and advertise the private_key_jwt authentication method defined in [OpenID]:

Earlier assessment: These paragraphs permit external clients to establish asymmetric credentials and illustrate private_key_jwt. JWT client authentication is optional and unselected by this AS: unsupported private_key_jwt metadata cannot create a confidential CIMD client. Public keys used for Request Object signatures do not imply support for this separate authentication feature.

## cimd-00-b0042  (cimd-00; set aside as optional-unselected-confidential-cimd-client)
Heading: Client Authentication

> This establishes this client as a confidential client, and any communication with the authorization server MUST include client authentication of the registered type.

Earlier assessment: The confidential-client authentication MUST is conditional on the preceding private_key_jwt registration example. The selected AS never establishes that client type from CIMD and rejects asymmetric-only auth declarations. Therefore it cannot accept a confidential client and then bypass its authentication; this antecedent is absent.

## cimd-00-b0044  (cimd-00; set aside as optional-unselected-key-change-revocation)
Heading: Changes in Client Keys

> If the authorization server notices that the jwks_uri or the contents at the jwks_uri have changed compared to the last time it fetched the metadata, the authorization server MAY take actions such as revoking any tokens issued to this client, or revoking the user's consent for this client. The particular actions to take are left up to the discretion of the authorization server based on its own risk assessment.

Earlier assessment: Revocation on a changed jwks_uri or its content is discretionary MAY behavior. The selected public-client policy permits Request Object key refresh without treating every key rotation as a reason to revoke grants. Explicit client identifier mismatch separately triggers immediate family revocation; no key-change trust-revocation feature is claimed.

## cimd-03-b0028  (cimd-03; set aside as optional-unselected-authentication-profile)
Heading: Client ID Metadata Document

> Other specifications MAY place additional restrictions on the contents of the Client ID Metadata Document accepted by authorization servers implementing their specification. For example, requiring confidential clients using public/private key authentication by constraining the value(s) of the token_endpoint_auth_method and token_endpoint_auth_methods_supported properties to "private_key_jwt" and not "none".

Earlier assessment: The paragraph permits additional profiles to constrain client authentication. No profile requiring private_key_jwt is selected; the selected CIMD policy accepts public none clients and rejects unsupported client authentication rather than silently downgrading it.

## cimd-03-b0039  (cimd-03; set aside as optional-unselected-software-statements)
Heading: Relationship with software_statement

> The software_statement parameter defined in [RFC7591] MAY be used together with a Client Identifier URL, for example by including it as a property of the Client ID Metadata Document. Doing so can provide the authorization server with an additional, independently verifiable signal about the client's identity or provenance.

Earlier assessment: Combining a software statement with CIMD is optional. Software-statement validation and statement-derived identity are not selected; unknown software_statement metadata conveys no trust or extra privileges.

## cimd-03-b0051  (cimd-03; set aside as client-authentication-metadata-publisher)
Heading: Client Authentication

> A client SHOULD use the token_endpoint_auth_methods_supported ([OpenID.RPMetadataChoices]) property to advertise which client authentication methods the client supports, even if the value is only ["none"].

Earlier assessment: This recommendation asks clients to advertise their supported authentication methods using the plural property. The AS now recognizes and validates that property, but does not author the external client document; consumer enforcement is reviewed under separate AS paragraphs.

## cimd-03-b0060  (cimd-03; set aside as optional-unselected-jwt-client-authentication)
Heading: Client Authentication

> When using JWT-based client authentication methods such as private_key_jwt, authorization servers and clients SHOULD follow [RFC8725]. In particular, client authentication JWTs SHOULD include an explicit typ header parameter (recommended value: client-authentication+jwt per [I-D.draft-ietf-oauth-rfc7523bis]) to prevent cross-JWT confusion attacks, and authorization servers SHOULD validate JWT types and MUST implement algorithm allowlists. Additionally, the Client ID Metadata Document MUST include either jwks or jwks_uri properties, if neither are present, the Authorization Request must return an error of invalid_client.

Earlier assessment: These conditional rules apply when JWT client authentication is supported. private_key_jwt and client_secret_jwt are not advertised or accepted by the selected profiles; Request Object signatures are a separate feature and do not select JWT client authentication.

## cimd-03-b0061  (cimd-03; set aside as client-private-key-capability)
Heading: Client Authentication

> Clients that are capable of maintaining private key material and performing client authentication SHOULD do so using a client authentication method that uses public/private key pairs, such as private_key_jwt from the OAuth Token Endpoint Authentication Methods registry.

Earlier assessment: This recommendation concerns clients capable of retaining private keys and performing asymmetric client authentication. This AS currently supports public URL clients and rejects unsupported asymmetric methods; that behavior does not prove a capable external client uses private-key authentication.

## cimd-03-b0062  (cimd-03; set aside as optional-unselected-jwt-client-authentication)
Heading: Client Authentication

> When a client declares private_key_jwt as a token endpoint auth method and the authorization server supports this method, the authorization server MUST require client authentication according to [RFC7523] using a corresponding key discovered from the client's metadata document.

Earlier assessment: These conditional rules apply when JWT client authentication is supported. private_key_jwt and client_secret_jwt are not advertised or accepted by the selected profiles; Request Object signatures are a separate feature and do not select JWT client authentication.

## cimd-03-b0082  (cimd-03; set aside as optional-unselected-discretionary-policy)
Heading: Metadata Discovery Errors

> A terminal failure caused by the authorization server's own trust or policy MAY invalidate the client's outstanding refresh tokens immediately, at the authorization server's discretion, consistent with [client_metadata_changes].

Earlier assessment: Immediate refresh revocation for a discretionary authorization-server trust-policy failure is permitted, not required. The selected policy performs immediate revocation for explicit identity mismatch and does not offer a separate trust-policy revocation mode.

## cimd-03-b0120  (cimd-03; set aside as optional-unselected-image-display)
Heading: Displaying Logos to End-Users

> Authorization servers that wish to display the image at logo_uri to the end-user, such as on the authorization page or on a page where the end-user manages their authorized clients, MUST prefetch the file at logo_uri and MUST serve it to the end-user from servers that the authorization server trusts, rather than referencing the logo_uri directly. See [metadata_caching] for considerations related to caching the metadata and logo.

Earlier assessment: The antecedent is automatic display of the referenced image. This implementation deliberately renders no image element or CSS image request; an optional escaped user-click logo hyperlink is not image display. Image proxying, decoding and content-policy validation are therefore not offered.

## cimd-03-b0121  (cimd-03; set aside as optional-unselected-image-display)
Heading: Displaying Logos to End-Users

> Before displaying the file, the authorization server MUST verify that the file contents are a valid image, and that the image satisfies the authorization server's content security policy.

Earlier assessment: The antecedent is automatic display of the referenced image. This implementation deliberately renders no image element or CSS image request; an optional escaped user-click logo hyperlink is not image display. Image proxying, decoding and content-policy validation are therefore not offered.

## oidc-discovery-b0011  (oidc-discovery; set aside as specification-interpretation)
Heading: 1.1.  Requirements Notation and Conventions

> The key words "MUST", "MUST NOT", "REQUIRED", "SHALL", "SHALL NOT", "SHOULD", "SHOULD NOT", "RECOMMENDED", "NOT RECOMMENDED", "MAY", and "OPTIONAL" in this document are to be interpreted as described in RFC 2119 (Bradner, S., “Key words for use in RFCs to Indicate Requirement Levels,” March 1997.) [RFC2119].

Earlier assessment: This paragraph defines RFC 2119 interpretation rather than a runtime discovery operation. The review applies its capitalized requirement levels to the subsequent provider and relying-party clauses; it is not independent evidence of implementation compliance.

## oidc-discovery-b0012  (oidc-discovery; set aside as specification-editorial)
Heading: 1.1.  Requirements Notation and Conventions

> In the .txt version of this specification, values are quoted to indicate that they are to be taken literally. When using these values in protocol messages, the quotes MUST NOT be used as part of the value. In the HTML version of this specification, values to be taken literally are indicated by the use of this fixed-width font.

Earlier assessment: This defines the typography used by the specification: editorial quotation marks and fixed-width rendering are not protocol fields. The implementation emits literal JSON metadata members, but this notation convention introduces no independently selectable provider behavior.

## oidc-discovery-b0032  (oidc-discovery; set aside as optional-webfinger-client-and-server)
Heading: 2.  OpenID Provider Issuer Discovery

> All WebFinger communication MUST utilize TLS in the manner described in Section 7.1 (TLS Requirements). The WebFinger endpoint SHOULD support the use of Cross-Origin Resource Sharing (CORS) (Opera Software ASA, “Cross-Origin Resource Sharing,” July 2010.) [CORS] and/or other methods as appropriate to enable JavaScript Clients and other Browser-Based Clients to access it.

Earlier assessment: The application neither consumes nor publishes a WebFinger endpoint. Its TLS and recommended browser-access/CORS requirements are conditional on that unimplemented optional facility; the separate metadata endpoint TLS/CORS duties remain applicable.

## oidc-discovery-b0033  (oidc-discovery; set aside as optional-webfinger-server)
Heading: 2.  OpenID Provider Issuer Discovery

> The Issuer location MUST be returned in the WebFinger response as the value of the href member of a links array element with rel member value http://openid.net/specs/connect/1.0/issuer. (Per Section 7 of WebFinger (Jones, P., Salgueiro, G., Jones, M., and J. Smarr, “WebFinger,” September 2013.) [RFC7033], obtaining the WebFinger response may first involve following some redirects.)

Earlier assessment: server.mjs has no WebFinger issuer-response route and therefore no links array or issuer href is generated. The prescribed rel/href representation and possible redirect-following context belong to an optional issuer-discovery service outside the declared deployment.

## oidc-discovery-b0034  (oidc-discovery; set aside as optional-webfinger-client-and-server)
Heading: 2.  OpenID Provider Issuer Discovery

> The returned Issuer location MUST be a URI RFC 3986 (Berners-Lee, T., Fielding, R., and L. Masinter, “Uniform Resource Identifier (URI): Generic Syntax,” January 2005.) [RFC3986] with a scheme component that MUST be https, a host component, and optionally, port and path components and no query or fragment components. Note that since the Host and Resource values determined from the user input Identifier, as described in Section 2.1 (Identifier Normalization), are used as input to a WebFinger request, which can return an Issuer value using a completely different scheme, host, port, and path, no relationship can be assumed between the user input Identifier string and the resulting Issuer location.

Earlier assessment: No issuer is obtained from a user-controlled WebFinger result, so this branch has no URL to validate or correlate to the input identifier. Local issuer validation is instead performed by startServer; this decision does not claim the WebFinger URI rules are implemented.

## oidc-discovery-b0084  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWE encryption algorithms (alg values) supported by the OP for the ID Token to encode the Claims in a JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.).

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0085  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWE encryption algorithms (enc values) supported by the OP for the ID Token to encode the Claims in a JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.).

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0086  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWS [JWS] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Signature (JWS),” May 2015.) signing algorithms (alg values) [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) supported by the UserInfo Endpoint to encode the Claims in a JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.). The value none MAY be included.

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0087  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWE [JWE] (Jones, M. and J. Hildebrand, “JSON Web Encryption (JWE),” May 2015.) encryption algorithms (alg values) [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) supported by the UserInfo Endpoint to encode the Claims in a JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.).

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0088  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWE encryption algorithms (enc values) [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) supported by the UserInfo Endpoint to encode the Claims in a JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.).

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0090  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWE encryption algorithms (alg values) supported by the OP for Request Objects. These algorithms are used both when the Request Object is passed by value and when it is passed by reference.

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0091  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWE encryption algorithms (enc values) supported by the OP for Request Objects. These algorithms are used both when the Request Object is passed by value and when it is passed by reference.

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0093  (oidc-discovery; set aside as unselected-optional-openid-cryptographic-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the JWS signing algorithms (alg values) supported by the Token Endpoint for the signature on the JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.) used to authenticate the Client at the Token Endpoint for the private_key_jwt and client_secret_jwt authentication methods. Servers SHOULD support RS256. The value none MUST NOT be used.

Earlier assessment: These optional metadata values describe encrypted ID tokens, signed/encrypted UserInfo or Request Objects, or JWT client authentication. The Dynamic provider does not negotiate those listed optional cryptographic branches and omits their capability arrays; ordinary signed RS256 ID tokens and registered none/RS256 Request Objects are separately declared and verified. No unadvertised algorithm capability is inferred.

## oidc-discovery-b0094  (oidc-discovery; set aside as unselected-optional-openid-provider-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. JSON array containing a list of the display parameter values that the OpenID Provider supports. These values are described in Section 3.1.2.1 of OpenID Connect Core 1.0 (Sakimura, N., Bradley, J., Jones, M., de Medeiros, B., and C. Mortimore, “OpenID Connect Core 1.0,” December 2023.) [OpenID.Core].

Earlier assessment: These optional display/documentation/localization/policy metadata values are not emitted by the Dynamic provider. Their absence makes no claim about a supported locale catalog or supplied policy page; the implemented endpoint/algorithm/claim capabilities remain separately discoverable. The service supports DCR, so no omitted-DCR documentation fallback is needed.

## oidc-discovery-b0097  (oidc-discovery; set aside as unselected-optional-openid-provider-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. URL of a page containing human-readable information that developers might want or need to know when using the OpenID Provider. In particular, if the OpenID Provider does not support Dynamic Client Registration, then information on how to register Clients needs to be provided in this documentation.

Earlier assessment: These optional display/documentation/localization/policy metadata values are not emitted by the Dynamic provider. Their absence makes no claim about a supported locale catalog or supplied policy page; the implemented endpoint/algorithm/claim capabilities remain separately discoverable. The service supports DCR, so no omitted-DCR documentation fallback is needed.

## oidc-discovery-b0098  (oidc-discovery; set aside as unselected-optional-openid-provider-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. Languages and scripts supported for values in Claims being returned, represented as a JSON array of BCP47 (Phillips, A., Ed. and M. Davis, Ed., “Tags for Identifying Languages,” September 2009.) [RFC5646] language tag values. Not all languages and scripts are necessarily supported for all Claim values.

Earlier assessment: These optional display/documentation/localization/policy metadata values are not emitted by the Dynamic provider. Their absence makes no claim about a supported locale catalog or supplied policy page; the implemented endpoint/algorithm/claim capabilities remain separately discoverable. The service supports DCR, so no omitted-DCR documentation fallback is needed.

## oidc-discovery-b0099  (oidc-discovery; set aside as unselected-optional-openid-provider-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. Languages and scripts supported for the user interface, represented as a JSON array of BCP47 (Phillips, A., Ed. and M. Davis, Ed., “Tags for Identifying Languages,” September 2009.) [RFC5646] language tag values.

Earlier assessment: These optional display/documentation/localization/policy metadata values are not emitted by the Dynamic provider. Their absence makes no claim about a supported locale catalog or supplied policy page; the implemented endpoint/algorithm/claim capabilities remain separately discoverable. The service supports DCR, so no omitted-DCR documentation fallback is needed.

## oidc-discovery-b0104  (oidc-discovery; set aside as unselected-optional-openid-provider-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. URL that the OpenID Provider provides to the person registering the Client to read about the OP's requirements on how the Relying Party can use the data provided by the OP. The registration process SHOULD display this URL to the person registering the Client if it is given.

Earlier assessment: These optional display/documentation/localization/policy metadata values are not emitted by the Dynamic provider. Their absence makes no claim about a supported locale catalog or supplied policy page; the implemented endpoint/algorithm/claim capabilities remain separately discoverable. The service supports DCR, so no omitted-DCR documentation fallback is needed.

## oidc-discovery-b0105  (oidc-discovery; set aside as unselected-optional-openid-provider-metadata)
Heading: 3.  OpenID Provider Metadata

> OPTIONAL. URL that the OpenID Provider provides to the person registering the Client to read about the OpenID Provider's terms of service. The registration process SHOULD display this URL to the person registering the Client if it is given.

Earlier assessment: These optional display/documentation/localization/policy metadata values are not emitted by the Dynamic provider. Their absence makes no claim about a supported locale catalog or supplied policy page; the implemented endpoint/algorithm/claim capabilities remain separately discoverable. The service supports DCR, so no omitted-DCR documentation fallback is needed.

## oidc-discovery-b0115  (oidc-discovery; set aside as unsupported-path-bearing-issuer-configuration)
Heading: 4.1.  OpenID Provider Configuration Request

> If the Issuer value contains a path component, any terminating / MUST be removed before appending /.well-known/openid-configuration. The RP would make the following request to the Issuer https://example.com/issuer1 to obtain its configuration information, since the Issuer contains a path component:

Earlier assessment: Path-bearing issuer identifiers are not a supported server configuration; the configured public issuer is an HTTPS origin. Therefore the conditional path-appending URL example is not an offered generic RP discovery algorithm. Origin-based Dynamic publication is separately verified.

## oidc-discovery-b0233  (oidc-discovery; set aside as metadata-registry-description)
Heading: 8.2.1.  Registry Contents

> Metadata Description: JSON array containing a list of the Claim Names of the Claims that the OpenID Provider MAY be able to supply values for

Earlier assessment: This is a metadata registry description permitting claims_supported to list values the provider may supply, not a requirement to issue every listed claim in every token. The selected declaration and actual conditional issuance witnesses are reviewed under the substantive metadata rules; this registry-template text adds no independent runtime feature.

## oidc-registration-b0010  (oidc-registration; set aside as document-convention)
Heading: 1.1.  Requirements Notation and Conventions

> The key words "MUST", "MUST NOT", "REQUIRED", "SHALL", "SHALL NOT", "SHOULD", "SHOULD NOT", "RECOMMENDED", "NOT RECOMMENDED", "MAY", and "OPTIONAL" in this document are to be interpreted as described in RFC 2119 (Bradner, S., “Key words for use in RFCs to Indicate Requirement Levels,” March 1997.) [RFC2119].

Earlier assessment: The RFC 2119 keyword paragraph defines how the rest of the document is read; it adds no independently executable registration-server behavior. It is retained as reviewed source context rather than a passing implementation claim.

## oidc-registration-b0052  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. URL using the https scheme to be used in calculating Pseudonymous Identifiers by the OP. The URL references a file with a single JSON array of redirect_uri values. Please see Section 5 ("sector_identifier_uri" Validation). Providers that use pairwise sub (subject) values SHOULD utilize the sector_identifier_uri value provided in the Subject Identifier calculation for pairwise identifiers.

Earlier assessment: sector_identifier_uri is rejected by normalizeClient and only public subjects are advertised. Pairwise pseudonymous subject calculation and its optional sector URL have not been selected for this provider profile.

## oidc-registration-b0055  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWE alg algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) REQUIRED for encrypting the ID Token issued to this Client. If this is requested, the response will be signed then encrypted, with the result being a Nested JWT, as defined in [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.). The default, if omitted, is that no encryption is performed.

Earlier assessment: ID-token JWE encryption is not advertised and any id_token_encrypted_response_alg is rejected. Nested signed-then-encrypted tokens are an optional feature outside the selected profile; omission correctly selects the unencrypted signing path, without establishing encryption support.

## oidc-registration-b0056  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWE enc algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) REQUIRED for encrypting the ID Token issued to this Client. If id_token_encrypted_response_alg is specified, the default id_token_encrypted_response_enc value is A128CBC-HS256. When id_token_encrypted_response_enc is included, id_token_encrypted_response_alg MUST also be provided.

Earlier assessment: id_token_encrypted_response_enc and its companion alg are rejected rather than negotiated. The A128CBC-HS256 default and dependency rule apply only if optional ID-token encryption is implemented, which this profile explicitly excludes.

## oidc-registration-b0058  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWE (Jones, M. and J. Hildebrand, “JSON Web Encryption (JWE),” May 2015.) [JWE] alg algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) REQUIRED for encrypting UserInfo Responses. If both signing and encryption are requested, the response will be signed then encrypted, with the result being a Nested JWT, as defined in [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.). The default, if omitted, is that no encryption is performed.

Earlier assessment: userinfo_encrypted_response_alg is explicitly rejected and encrypted UserInfo is not advertised. The signed-then-encrypted Nested JWT branch is therefore unselected; the provider serves ordinary JSON rather than claiming this optional encryption capability.

## oidc-registration-b0059  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWE enc algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) REQUIRED for encrypting UserInfo Responses. If userinfo_encrypted_response_alg is specified, the default userinfo_encrypted_response_enc value is A128CBC-HS256. When userinfo_encrypted_response_enc is included, userinfo_encrypted_response_alg MUST also be provided.

Earlier assessment: The policy rejects userinfo_encrypted_response_enc together with all encrypted UserInfo preferences. Its A128CBC-HS256 default and required companion alg are conditional on an unsupported optional feature, not pending mandatory JSON UserInfo behavior.

## oidc-registration-b0061  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWE (Jones, M. and J. Hildebrand, “JSON Web Encryption (JWE),” May 2015.) [JWE] alg algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) the RP is declaring that it may use for encrypting Request Objects sent to the OP. This parameter SHOULD be included when symmetric encryption will be used, since this signals to the OP that a client_secret value needs to be returned from which the symmetric key will be derived, that might not otherwise be returned. The RP MAY still use other supported encryption algorithms or send unencrypted Request Objects, even when this parameter is present. If both signing and encryption are requested, the Request Object will be signed then encrypted, with the result being a Nested JWT, as defined in [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.). The default, if omitted, is that the RP is not declaring whether it might encrypt any Request Objects.

Earlier assessment: Request Object encryption and symmetric key derivation are not advertised or decoded. request_object_encryption_alg is discarded as unknown registration metadata; no encrypted Request Object support or Nested JWT processing is claimed.

## oidc-registration-b0062  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWE enc algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) the RP is declaring that it may use for encrypting Request Objects sent to the OP. If request_object_encryption_alg is specified, the default request_object_encryption_enc value is A128CBC-HS256. When request_object_encryption_enc is included, request_object_encryption_alg MUST also be provided.

Earlier assessment: request_object_encryption_enc is outside the understood registration fields and encrypted Request Objects are unsupported. Its encryption-specific default and alg-dependency rule do not describe a negotiated capability of this provider.

## oidc-registration-b0064  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.  Client Metadata

> OPTIONAL. JWS (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Signature (JWS),” May 2015.) [JWS] alg algorithm [JWA] (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) that MUST be used for signing the JWT [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.) used to authenticate the Client at the Token Endpoint for the private_key_jwt and client_secret_jwt authentication methods. All Token Requests using these authentication methods from this Client MUST be rejected, if the JWT is not signed with this algorithm. Servers SHOULD support RS256. The value none MUST NOT be used. The default, if omitted, is that any algorithm supported by the OP and the RP MAY be used.

Earlier assessment: JWT client authentication methods private_key_jwt and client_secret_jwt are rejected by the registration policy. Consequently token_endpoint_auth_signing_alg is not understood and no none-alg or RS256 JWT-auth negotiation path is advertised.

## oidc-registration-b0068  (oidc-registration; set aside as client-role-out-of-scope)
Heading: 2.  Client Metadata

> OPTIONAL. URI using the https scheme that a third party can use to initiate a login by the RP, as specified in Section 4 of OpenID Connect Core 1.0 (Sakimura, N., Bradley, J., Jones, M., de Medeiros, B., and C. Mortimore, “OpenID Connect Core 1.0,” December 2023.) [OpenID.Core]. The URI MUST accept requests via both GET and POST. The Client MUST understand the login_hint and iss parameters and SHOULD support the target_link_uri parameter.

Earlier assessment: initiate_login_uri is not an understood registration field and this project does not implement an RP third-party login-initiation endpoint. The GET/POST, login_hint, iss and target_link_uri duties in this paragraph belong to a client endpoint, not this provider registration service.

## oidc-registration-b0072  (oidc-registration; set aside as optional-extension-point)
Heading: 2.  Client Metadata

> Additional Client Metadata parameters MAY also be used. Some are defined by other specifications, such as OpenID Connect RP-Initiated Logout 1.0 (Jones, M., de Medeiros, B., Agarwal, N., Sakimura, N., and J. Bradley, “OpenID Connect RP-Initiated Logout 1.0,” September 2022.) [OpenID.RPInitiated].

Earlier assessment: The extra-metadata paragraph permits extensions without requiring any particular one. normalizeClient uses a declared allowlist and ignores unknown logout or other fields; no RP-initiated logout registration extension is selected.

## oidc-registration-b0073  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 2.1.  Metadata Languages and Scripts

> Human-readable Client Metadata values and Client Metadata values that reference human-readable values MAY be represented in multiple languages and scripts. For example, values such as client_name, tos_uri, policy_uri, logo_uri, and client_uri might have multiple locale-specific values in some Client registrations.

Earlier assessment: Locale-tagged names and metadata links are optional and are not among the understood registration fields. The provider supports the untagged metadata form only and does not claim multilingual metadata selection.

## oidc-registration-b0083  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 3.2.  Client Registration Response

> The response MAY contain a Registration Access Token that can be used by the Client to perform subsequent operations upon the resulting Client registration.

Earlier assessment: A Registration Access Token is optional and register success intentionally omits it. This provider exposes no post-registration configuration capability and does not claim management authorization support.

## oidc-registration-b0088  (oidc-registration; set aside as unsupported-optional-feature)
Heading: 3.2.  Client Registration Response

> OPTIONAL. Registration Access Token that can be used at the Client Configuration Endpoint to perform subsequent operations upon the Client registration.

Earlier assessment: registration_access_token is omitted from successful registration because Client Configuration Endpoint operations are not implemented. This optional token field cannot be used for management in the selected provider.

## oidc-registration-b0100  (oidc-registration; set aside as optional-extension-point)
Heading: 3.3.  Client Registration Error Response

> Other members MAY also be used.

Earlier assessment: The error-response object may contain additional members, but none are required by this permission. fail returns error and error_description and the transport may emit only error for parser failures; no extension member is being claimed.

## oidc-registration-b0108  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.  Client Configuration Endpoint

> The Client Configuration Endpoint is an OAuth 2.0 Protected Resource that MAY be provisioned by the server for a specific Client to be able to view and update its registered information. The Client MUST use its Registration Access Token in all calls to this endpoint as an OAuth 2.0 Bearer Token [RFC6750] (Jones, M. and D. Hardt, “The OAuth 2.0 Authorization Framework: Bearer Token Usage,” October 2012.). The Client Configuration Endpoint SHOULD support the use of Cross-Origin Resource Sharing (CORS) (Opera Software ASA, “Cross-Origin Resource Sharing,” July 2010.) [CORS] and/or other methods as appropriate to enable JavaScript Clients and other Browser-Based Clients to access it.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0110  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.1.  Forming the Client Configuration Endpoint URL

> If a Client Configuration Endpoint and a Registration Access Token are returned by the initial registration of the Client, the Authorization Server MUST provide the Client with the fully qualified URL in the registration_client_uri element of the Client Registration Response, per Section 3.2 (Client Registration Response). The Authorization Server MUST NOT expect the Client to construct or discover this URL on its own. The Client MUST use the URL as given by the server and MUST NOT construct this URL from component pieces.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0111  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.1.  Forming the Client Configuration Endpoint URL

> Depending on deployment characteristics, the Client Configuration Endpoint URL can take any number of forms. It is RECOMMENDED that this endpoint URL be formed through the use of a server-constructed URL string which combines the Client Registration Endpoint's URL and the issued Client ID for this Client, with the latter as either a path parameter or a query parameter. For example, a Client with the Client ID s6BhdRkqt3 could be given a Client Configuration Endpoint URL of https://server.example.com/register/s6BhdRkqt3 (path parameter) or of https://server.example.com/register?client_id=s6BhdRkqt3 (query parameter). In both of these cases, the Client simply uses the URL as given.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0112  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.1.  Forming the Client Configuration Endpoint URL

> These common patterns can help the Server to more easily determine the Client to which the request pertains, which MUST be matched against the Client to which the Registration Access Token was issued. If desired, the Server MAY simply return the Client Registration Endpoint URL as the Client Configuration Endpoint URL and change behavior based on the authentication context provided by the Registration Access Token.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0113  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.2.  Client Read Request

> If the initial registration of the Client returned a Client Configuration Endpoint and a Registration Access Token, the current configuration of the Client on the Authorization Server can be read by making an HTTP GET request to the Client Configuration Endpoint with the Registration Access Token. This operation SHOULD be idempotent -- not causing changes to the Client configuration.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0115  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.3.  Client Read Response

> Upon a successful read operation, the Authorization Server SHOULD return all registered Metadata about this Client, including any fields provisioned by the Authorization Server itself. Note that some values, including the client_secret value, might have been updated since the initial registration. The mechanisms for such updates are beyond the scope of this specification. However, since Read operations are intended to be idempotent, the Client Read Request itself SHOULD NOT cause changes to the Client's registered Metadata values.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0117  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.3.  Client Read Response

> A successful response SHOULD use the HTTP 200 OK status code and return a JSON document [RFC8259] (Bray, T., Ed., “The JavaScript Object Notation (JSON) Data Interchange Format,” December 2017.) using the application/json content type with the Client Metadata values as top-level members of the root JSON object.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0119  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.4.  Client Read Error Response

> If the Registration Access Token used to make this request is not valid, the server MUST respond with an error as described in OAuth Bearer Token Usage (Jones, M. and D. Hardt, “The OAuth 2.0 Authorization Framework: Bearer Token Usage,” October 2012.) [RFC6750].

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0120  (oidc-registration; set aside as optional-unselected-registration-management)
Heading: 4.4.  Client Read Error Response

> If the Client does not exist on this server, the Client is invalid, or the Registration Access Token used is invalid, the server MUST respond with the HTTP 401 Unauthorized status code. If the Client does not have permission to read its record, the server MUST return an HTTP 403 Forbidden. Note that for security reasons, to inhibit brute force attacks, endpoints MUST NOT return the HTTP 404 Not Found status code.

Earlier assessment: The Client Configuration Endpoint is optional and is not provisioned. Registration emits neither registration_client_uri nor registration_access_token, selecting the permitted neither branch. No protected read/update endpoint or management token is implied, so the conditional management URL, CORS, read, idempotence and error rules are unselected.

## oidc-registration-b0124  (oidc-registration; set aside as unsupported-optional-sector-identifiers)
Heading: 5.  "sector_identifier_uri" Validation

> The value of the sector_identifier_uri MUST be a URL using the https scheme that references a JSON file containing an array of redirect_uri values. The values registered in redirect_uris MUST be included in the elements of the array, or registration MUST fail. This MUST be validated at registration time; there is no requirement for the OP to retain the contents of this JSON file or to retrieve or revalidate its contents in the future.

Earlier assessment: The sector-list validation requirement applies when sector_identifier_uri is selected for pairwise subject identifiers. Section 2 defines that metadata as optional. This provider selects public subjects only and rejects every supplied sector_identifier_uri rather than accepting it without checking its referenced redirect list. Existing Dynamic registration-policy tests on all three engines verify a supplied HTTPS sector URI returns invalid_client_metadata and aborts before credential generation or client persistence. No sector document is fetched or accepted, so HTTPS/list-membership validation for an accepted sector URI is outside this profile; no pairwise capability is claimed.

## oidc-registration-b0174  (oidc-registration; set aside as unsupported-optional-id-token-encryption-metadata)
Heading: 10.1.1.  Registry Contents

> Client Metadata Description: JWE alg algorithm REQUIRED for encrypting the ID Token issued to this Client

Earlier assessment: This block is the registry description of id_token_encrypted_response_alg, not an unconditional requirement to implement ID-token encryption. The corresponding metadata definition makes JWE optional. This provider does not negotiate ID-token encryption and rejects this preference before credential creation or persistence; existing registration-policy scenarios verify both unsupported JWE metadata fields. The description's REQUIRED algorithm condition therefore does not apply to the selected unencrypted RS256 profile. No encryption implementation or certification is claimed.

## oidc-registration-b0180  (oidc-registration; set aside as unsupported-optional-id-token-encryption-metadata)
Heading: 10.1.1.  Registry Contents

> Client Metadata Description: JWE enc algorithm REQUIRED for encrypting the ID Token issued to this Client

Earlier assessment: This block is the registry description of id_token_encrypted_response_enc, not an unconditional requirement to implement ID-token encryption. The corresponding metadata definition makes JWE optional. This provider does not negotiate ID-token encryption and rejects this preference before credential creation or persistence; existing registration-policy scenarios verify both unsupported JWE metadata fields. The description's REQUIRED algorithm condition therefore does not apply to the selected unencrypted RS256 profile. No encryption implementation or certification is claimed.

## oidc-registration-b0186  (oidc-registration; set aside as unsupported-optional-signed-userinfo)
Heading: 10.1.1.  Registry Contents

> Client Metadata Description: JWS alg algorithm REQUIRED for signing UserInfo Responses

Earlier assessment: This registry description names the algorithm required when signing UserInfo, not an unconditional requirement to select signed UserInfo. The corresponding Section 2 metadata definition makes signing optional and defines ordinary JSON as the omitted default. normalizeClient rejects userinfo_signed_response_alg, including RS256, and the existing Dynamic registration-policy producer verifies rejection before credentials or store writes on all three engines. The provider does not negotiate a UserInfo signing algorithm. This assessment excludes only the unsupported signed-UserInfo branch; it does not resolve the separate default media-type and encoding evidence gap recorded for b0057.

## oidc-registration-b0192  (oidc-registration; set aside as unsupported-optional-encrypted-userinfo)
Heading: 10.1.1.  Registry Contents

> Client Metadata Description: JWE alg algorithm REQUIRED for encrypting UserInfo Responses

Earlier assessment: This registry description identifies the JWE alg used if encrypted UserInfo is selected. The corresponding Section 2 definition makes this optional, with no encryption by default. normalizeClient rejects userinfo_encrypted_response_alg instead of negotiating encryption, and existing Dynamic registration-policy tests on all three engines verify invalid_client_metadata before credential generation or client persistence. The conditional encryption algorithm and signed-then-encrypted Nested JWT behavior are therefore outside the selected JSON UserInfo profile; no JWE capability is claimed.

## oidc-registration-b0198  (oidc-registration; set aside as unsupported-optional-encrypted-userinfo)
Heading: 10.1.1.  Registry Contents

> Client Metadata Description: JWE enc algorithm REQUIRED for encrypting UserInfo Responses

Earlier assessment: This registry description identifies the JWE enc used if encrypted UserInfo is selected. The corresponding optional metadata definition makes the companion alg and A128CBC-HS256 default conditional on encryption negotiation. normalizeClient rejects userinfo_encrypted_response_enc, and existing Dynamic registration-policy tests on all three engines verify invalid_client_metadata before credential generation or client persistence. No UserInfo encryption is negotiated, so these companion-field and encryption-default conditions are inapplicable to the selected JSON response profile; no encrypted UserInfo capability is claimed.

## oidc-registration-b0222  (oidc-registration; set aside as unsupported-optional-jwt-client-authentication)
Heading: 10.1.1.  Registry Contents

> Client Metadata Description: JWS alg algorithm that MUST be used for signing the JWT used to authenticate the Client at the Token Endpoint for the private_key_jwt and client_secret_jwt authentication methods

Earlier assessment: This registry description constrains the signing algorithm for private_key_jwt and client_secret_jwt authentication. Both methods are outside the supported client-authentication set: registration rejects either value before credentials or persistence, as verified by the existing Dynamic registration-policy producer on all three engines, and metadata advertises only none, client_secret_basic, and client_secret_post. token_endpoint_auth_signing_alg is not negotiated. Consequently the JWT-authentication algorithm condition is unselected, rather than satisfied by an untested JWT authentication implementation. This does not assess the separate supported Basic and POST authentication behavior.

## rfc7591-b0152  (rfc7591; set aside as optional-software-statements-not-implemented)
Heading: 

> Client metadata values can be either communicated directly in the body of a registration request, as described in Section 3.1, or included as claims in a software statement, as described in Section 2.3; a mixture of both is also possible. If the same client metadata name is present in both locations and the software statement is trusted by the authorization server, the value of a claim in the software statement MUST take precedence.

Earlier assessment: Trusted software statement precedence is conditional on software statement support and trust. This provider implements plain JSON metadata and ignores unsupported statements as explicitly allowed by RFC7591. No trusted-statement precedence implementation is asserted, so this conditional feature remains outside its implemented scope.

## rfc7591-b0161  (rfc7591; set aside as extension-author-unselected)
Heading: 

> Extensions and profiles of this document that introduce new values to either the "grant_types" or "response_types" parameter MUST document all correspondences between these two parameter types.

Earlier assessment: No new grant_type or response_type extension values are defined. The implementation selects existing authorization_code, refresh_token and profile-permitted implicit correspondences, so this extension-author registration rule has no new value to document.

## rfc7591-b0163  (rfc7591; set aside as optional-unselected-localized-members)
Heading: 

> Human-readable client metadata values and client metadata values that reference human-readable values MAY be represented in multiple languages and scripts. For example, the values of fields such as "client_name", "tos_uri", "policy_uri", "logo_uri", and "client_uri" might have multiple locale-specific values in some client registrations to facilitate use in different locations.

Earlier assessment: Multilingual metadata members with BCP47 suffixes are optional and not selected. Untagged Unicode metadata is preserved without language inference or normalization; unknown localized extension members are ignored, so no locale-tag matching or display-language selection is offered.

## rfc7591-b0164  (rfc7591; set aside as optional-unselected-localized-members)
Heading: 

> To specify the languages and scripts, BCP 47 [RFC5646] language tags are added to client metadata member names, delimited by a "#" character. Since JSON [RFC7159] member names are case sensitive, it is RECOMMENDED that language tag values used in Claim Names be spelled using the character case with which they are registered in the "IANA Language Subtag" registry [IANA.Language]. In particular, normally language names are spelled with lowercase characters, region names are spelled with uppercase characters, and languages are spelled with mixed-case characters. However, since BCP 47 language tag values are case-insensitive, implementations SHOULD interpret the language tag values supplied in a case insensitive manner. Per the recommendations in BCP 47, language tag values used in metadata member names should only be as specific as necessary. For instance, using "fr" might be sufficient in many contexts, rather than "fr-CA" or "fr-FR".

Earlier assessment: Multilingual metadata members with BCP47 suffixes are optional and not selected. Untagged Unicode metadata is preserved without language inference or normalization; unknown localized extension members are ignored, so no locale-tag matching or display-language selection is offered.

## rfc7591-b0168  (rfc7591; set aside as optional-unselected-localized-members)
Heading: 

> For example, a client could represent its name in English as "client_name#en": "My Client" and its name in Japanese as "client_name#ja-Jpan-JP": "\u30AF\u30E9\u30A4\u30A2\u30F3\u30C8\u540D" within the same registration request. The authorization server MAY display any or all of these names to the resource owner during the authorization step, choosing which name to display based on system configuration, user preferences or other factors.

Earlier assessment: Multilingual metadata members with BCP47 suffixes are optional and not selected. Untagged Unicode metadata is preserved without language inference or normalization; unknown localized extension members are ignored, so no locale-tag matching or display-language selection is offered.

## rfc7591-b0172  (rfc7591; set aside as optional-unselected-software-statements)
Heading: 

> A software statement is a JSON Web Token (JWT) [RFC7519] that asserts metadata values about the client software as a bundle. A set of claims that can be used in a software statement are defined in Section 2. When presented to the authorization server as part of a client registration request, the software statement MUST be digitally signed or MACed using JSON Web Signature (JWS) [RFC7515] and MUST contain an "iss" (issuer) claim denoting the party attesting to the claims in the software statement. It is RECOMMENDED that software statements be digitally signed using the "RS256" signature algorithm, although particular applications MAY specify the use of different algorithms. It is RECOMMENDED that software statements contain the "software_id" claim to allow authorization servers to correlate different instances of software using the same software statement.

Earlier assessment: Signed software statements are an optional registration input and are not interpreted or trusted. They are ignored as unsupported metadata; neither JWT issuer attestation, statement precedence nor direct statement-as-client-identifier authentication is offered.

## rfc7591-b0183  (rfc7591; set aside as optional-unselected-software-statements)
Heading: 

> In some cases, authorization servers MAY choose to accept a software statement value directly as a client identifier in an authorization request, without a prior dynamic client registration having been performed. The circumstances under which an authorization server would do so, and the specific software statement characteristics required in this case, are outside the scope of this specification.

Earlier assessment: Signed software statements are an optional registration input and are not interpreted or trusted. They are ignored as unsupported metadata; neither JWT issuer attestation, statement precedence nor direct statement-as-client-identifier authentication is offered.

## rfc7591-b0190  (rfc7591; set aside as optional-unselected-initial-access-token)
Heading: 

> The client registration endpoint MAY be an OAuth 2.0 [RFC6749] protected resource and it MAY accept an initial access token in the form of an OAuth 2.0 access token to limit registration to only previously authorized parties. The method by which the initial access token is obtained by the client or developer is generally out of band and is out of scope for this specification. The method by which the initial access token is verified and validated by the client registration endpoint is out of scope for this specification.

Earlier assessment: Initial Access Token protection is optional. This implementation selects open registration with independent admission limits and does not claim token-protected registration or an IAT issuance/validation mechanism.

## rfc7591-b0224  (rfc7591; set aside as optional-unselected-software-statements)
Heading: 

> Software statements are included in the requesting JSON object using this OPTIONAL member:

Earlier assessment: Signed software statements are an optional registration input and are not interpreted or trusted. They are ignored as unsupported metadata; neither JWT issuer attestation, statement precedence nor direct statement-as-client-identifier authentication is offered.

## rfc7591-b0251  (rfc7591; set aside as optional-software-statements-not-implemented)
Heading: 

> If a software statement was used as part of the registration, its value MUST be returned unmodified in the response along with other metadata using the "software_statement" member name. Client metadata elements used from the software statement MUST also be returned directly as top-level client metadata values in the registration response (possibly with different values, since the values requested and the values used may differ).

Earlier assessment: This response echo requirement applies if a software statement was used during registration. The implementation ignores software statements and uses only validated plain JSON metadata. It neither verifies a statement nor uses its claims, so the conditional response obligation is not claimed as a passing implementation test.

## rfc7591-b0299  (rfc7591; set aside as iana-registry-administrator)
Heading: 

> Client Metadata Name: The name requested (e.g., "example"). This name is case sensitive. Names that match other registered names in a case- insensitive manner SHOULD NOT be accepted.

Earlier assessment: These are IANA registration-template rules for new client metadata or token-endpoint authentication method names. The implementation does not administer the registry or request new names, and cannot prove registry collision review by endpoint tests.

## rfc7591-b0349  (rfc7591; set aside as iana-registry-administrator)
Heading: 

> Token Endpoint Authentication Method Name: The name requested (e.g., "example"). This name is case sensitive. Names that match other registered names in a case- insensitive manner SHOULD NOT be accepted.

Earlier assessment: These are IANA registration-template rules for new client metadata or token-endpoint authentication method names. The implementation does not administer the registry or request new names, and cannot prove registry collision review by endpoint tests.

## rfc7591-b0365  (rfc7591; set aside as optional-registration-policy-not-selected)
Heading: 

> Since different OAuth 2.0 grant types have different security and usage properties, an authorization server MAY require separate registrations for a piece of software to support multiple grant types. For instance, an authorization server might require that all clients using the "authorization_code" grant type make use of a client secret for the "token_endpoint_auth_method" but any clients using the "implicit" grant type not use any authentication at the token endpoint. In such a situation, a server MAY disallow clients from registering for both the "authorization_code" and "implicit" grant types simultaneously. Similarly, the "authorization_code" grant type is used to represent access on behalf of an end-user, but the "client_credentials" grant type represents access on behalf of the client itself. For security reasons, an authorization server could require that different scopes be used for these different use

Earlier assessment: This page-split paragraph permits an authorization server to require separate registrations for different grant classes; it does not require that policy. The Dynamic profile currently permits code and implicit grants together when their response declarations are consistent, while Strict globally omits implicit support. No configurable per-software separate-registration policy or client_credentials registration is implemented. The optional policy is unselected, not falsely certified by unrelated grant-consistency checks; the continuation and error consequence at b0369 are reviewed with this context.

## rfc7591-b0369  (rfc7591; set aside as optional-registration-policy-continuation)
Heading: 

> cases, and, as a consequence, it MAY disallow these two grant types from being registered together by the same client. In all of these cases, the authorization server would respond with an "invalid_client_metadata" error response.

Earlier assessment: This fragment completes the b0365 sentence across an RFC page break: the server MAY disallow combining grant classes under the optional separate-registration policy and would return invalid_client_metadata in those cases. That per-software policy is not selected or exposed by this implementation, so the conditional consequence has no independently implemented feature to promote. The normalizer does return invalid_client_metadata for unsupported or inconsistent grant/response declarations, but that separate behavior is not relabeled as evidence for this unselected policy.

## rfc7591-b0376  (rfc7591; set aside as optional-unselected-software-statements)
Heading: 

> Clients MAY use both the direct JSON object and the JWT-encoded software statement to present client metadata to the authorization server as part of the registration request. A software statement is cryptographically protected and represents claims made by the issuer of the statement, while the JSON object represents the self-asserted claims made by the client or developer directly. If the software statement is valid and signed by an acceptable authority (such as the software API publisher), the values of client metadata within the software statement MUST take precedence over those metadata values presented in the plain JSON object, which could have been intercepted and modified.

Earlier assessment: Signed software statements are an optional registration input and are not interpreted or trusted. They are ignored as unsupported metadata; neither JWT issuer attestation, statement precedence nor direct statement-as-client-identifier authentication is offered.

## rfc7591-b0378  (rfc7591; set aside as optional-unselected-software-correlation)
Heading: 

> If an authorization server receives a registration request for a client that is not intended to have multiple instances registered simultaneously and the authorization server can infer a duplication of registration (e.g., it uses the same "software_id" and "software_version" values as another existing client), the server SHOULD treat the new registration as being suspect and reject the registration. It is possible that the new client is trying to impersonate the existing client in order to trick users into authorizing it, or that the original registration is no longer valid. The details of managing this situation are specific to the authorization server deployment and outside the scope of this specification.

Earlier assessment: The conditional duplicate-software recommendation requires a singleton software policy and an ability to infer software identity. Neither is selected: software_id/version are not trusted or interpreted and each accepted client gets a fresh identifier. Correlation and software-instance lifecycle policy are explicitly deployment-specific.

## rfc8414-b0058  (rfc8414; set aside as conditional-jwt-client-authentication)
Heading: 

> token_endpoint_auth_signing_alg_values_supported OPTIONAL. JSON array containing a list of the JWS signing algorithms ("alg" values) supported by the token endpoint for the signature on the JWT [JWT] used to authenticate the client at the token endpoint for the "private_key_jwt" and "client_secret_jwt" authentication methods. This metadata entry MUST be present if either of these authentication methods are specified in the "token_endpoint_auth_methods_supported" entry. No default algorithms are implied if this entry is omitted. Servers SHOULD support "RS256". The value "none" MUST NOT be used.

Earlier assessment: The token endpoint advertises only none, client_secret_basic and client_secret_post. It does not offer private_key_jwt or client_secret_jwt, so the conditional signing-algorithm metadata requirement is not activated and no JWT-client-auth algorithm list or none algorithm is published. The RS256 recommendation is within the JWT client-auth metadata definition, not a claim that JWT client authentication is implemented.

## rfc8414-b0059  (rfc8414; set aside as unselected-optional-authorization-server-metadata)
Heading: 

> service_documentation OPTIONAL. URL of a page containing human-readable information that developers might want or need to know when using the authorization server. In particular, if the authorization server

Earlier assessment: These metadata members are optional. The selected issuer does not publish service_documentation, ui_locales_supported, op_policy_uri or op_tos_uri, so no display or localization promise is introduced through those absent values. Dynamic registration metadata supplied by a client is a different namespace and is reviewed separately.

## rfc8414-b0065  (rfc8414; set aside as unselected-optional-authorization-server-metadata)
Heading: 

> ui_locales_supported OPTIONAL. Languages and scripts supported for the user interface, represented as a JSON array of language tag values from BCP 47 [RFC5646]. If omitted, the set of supported languages and scripts is unspecified.

Earlier assessment: These metadata members are optional. The selected issuer does not publish service_documentation, ui_locales_supported, op_policy_uri or op_tos_uri, so no display or localization promise is introduced through those absent values. Dynamic registration metadata supplied by a client is a different namespace and is reviewed separately.

## rfc8414-b0066  (rfc8414; set aside as unselected-optional-authorization-server-metadata)
Heading: 

> op_policy_uri OPTIONAL. URL that the authorization server provides to the person registering the client to read about the authorization server's requirements on how the client can use the data provided by the authorization server. The registration process SHOULD display this URL to the person registering the client if it is given. As described in Section 5, despite the identifier "op_policy_uri" appearing to be OpenID-specific, its usage in this specification is actually referring to a general OAuth 2.0 feature that is not specific to OpenID Connect.

Earlier assessment: These metadata members are optional. The selected issuer does not publish service_documentation, ui_locales_supported, op_policy_uri or op_tos_uri, so no display or localization promise is introduced through those absent values. Dynamic registration metadata supplied by a client is a different namespace and is reviewed separately.

## rfc8414-b0067  (rfc8414; set aside as unselected-optional-authorization-server-metadata)
Heading: 

> op_tos_uri OPTIONAL. URL that the authorization server provides to the person registering the client to read about the authorization server's terms of service. The registration process SHOULD display this URL to the person registering the client if it is given. As described in Section 5, despite the identifier "op_tos_uri", appearing to be OpenID-specific, its usage in this specification is actually referring to a general OAuth 2.0 feature that is not specific to OpenID Connect.

Earlier assessment: These metadata members are optional. The selected issuer does not publish service_documentation, ui_locales_supported, op_policy_uri or op_tos_uri, so no display or localization promise is introduced through those absent values. Dynamic registration metadata supplied by a client is a different namespace and is reviewed separately.

## rfc8414-b0070  (rfc8414; set aside as unselected-jwt-client-authentication)
Heading: 

> revocation_endpoint_auth_signing_alg_values_supported OPTIONAL. JSON array containing a list of the JWS signing algorithms ("alg" values) supported by the revocation endpoint for the signature on the JWT [JWT] used to authenticate the client at

Earlier assessment: Read across its page continuation, this field is signing-algorithm metadata for JWT authentication at revocation. Neither client_secret_jwt nor private_key_jwt is offered; the service advertises none, Basic and POST and omits JWT authentication signing-algorithm metadata. No algorithm list is required for an unoffered authentication mode.

## rfc8414-b0074  (rfc8414; set aside as conditional-jwt-revocation-authentication)
Heading: 

> the revocation endpoint for the "private_key_jwt" and "client_secret_jwt" authentication methods. This metadata entry MUST be present if either of these authentication methods are specified in the "revocation_endpoint_auth_methods_supported" entry. No default algorithms are implied if this entry is omitted. The value "none" MUST NOT be used.

Earlier assessment: Read with the preceding token revocation signing-algorithm definition across the page break, this condition applies when JWT-based client authentication methods are advertised. Revocation advertises only public, Basic and POST-secret authentication and omits its signing-algorithm member. This is an explicit unsupported optional method exclusion, not a successful JWT-client-auth implementation claim.

## rfc8414-b0077  (rfc8414; set aside as conditional-jwt-introspection-authentication)
Heading: 

> introspection_endpoint_auth_signing_alg_values_supported OPTIONAL. JSON array containing a list of the JWS signing algorithms ("alg" values) supported by the introspection endpoint for the signature on the JWT [JWT] used to authenticate the client at the introspection endpoint for the "private_key_jwt" and "client_secret_jwt" authentication methods. This metadata entry MUST be present if either of these authentication methods are specified in the "introspection_endpoint_auth_methods_supported" entry. No default algorithms are implied if this entry is omitted. The value "none" MUST NOT be used.

Earlier assessment: Introspection advertises only client_secret_basic and client_secret_post, neither JWT authentication method. The conditional JWT signing-algorithm member is therefore absent; no default or none signing algorithm is implied. Existing metadata checks assert the exact allowed methods and omitted signing-algorithm fields.

## rfc8414-b0085  (rfc8414; set aside as unselected-signed-authorization-server-metadata)
Heading: 

> In addition to JSON elements, metadata values MAY also be provided as a "signed_metadata" value, which is a JSON Web Token (JWT) [JWT] that asserts metadata values about the authorization server as a bundle. A set of claims that can be used in signed metadata is defined in Section 2. The signed metadata MUST be digitally signed or MACed using JSON Web Signature (JWS) [JWS] and MUST contain an "iss" (issuer) claim denoting the party attesting to the claims in the signed metadata. Consumers of the metadata MAY ignore the signed metadata if they do not support this feature. If the consumer of the metadata supports signed metadata, metadata values conveyed in the signed metadata MUST take precedence over the corresponding values conveyed using plain JSON elements.

Earlier assessment: Signed metadata is optional. The issuer publishes ordinary JSON through its HTTPS HTTP-processor boundary and does not publish a signed_metadata bundle or offer a signed-metadata consuming client. Conditional JWS issuer/signature/precedence/nesting requirements are not selected.

## rfc8414-b0086  (rfc8414; set aside as unselected-signed-authorization-server-metadata)
Heading: 

> Signed metadata is included in the authorization server metadata JSON object using this OPTIONAL member:

Earlier assessment: Signed metadata is optional. The issuer publishes ordinary JSON through its HTTPS HTTP-processor boundary and does not publish a signed_metadata bundle or offer a signed-metadata consuming client. Conditional JWS issuer/signature/precedence/nesting requirements are not selected.

## rfc8414-b0087  (rfc8414; set aside as unselected-signed-authorization-server-metadata)
Heading: 

> signed_metadata A JWT containing metadata values about the authorization server as claims. This is a string value consisting of the entire signed JWT. A "signed_metadata" metadata value SHOULD NOT appear as a claim in the JWT.

Earlier assessment: Signed metadata is optional. The issuer publishes ordinary JSON through its HTTPS HTTP-processor boundary and does not publish a signed_metadata bundle or offer a signed-metadata consuming client. Conditional JWS issuer/signature/precedence/nesting requirements are not selected.

## rfc8414-b0101  (rfc8414; set aside as unsupported-path-bearing-issuer-configuration)
Heading: 

> If the issuer identifier value contains a path component, any terminating "/" MUST be removed before inserting "/.well-known/" and the well-known URI suffix between the host component and the path component. The client would make the following request when the issuer identifier is "https://example.com/issuer1" and the well-known URI suffix is "oauth-authorization-server" to obtain the metadata, since the issuer identifier contains a path component:

Earlier assessment: The configured issuer is restricted to an HTTPS origin rather than an issuer identifier carrying a path. Therefore the conditional path-insertion example is not an offered server configuration or generic client URL-construction feature. Its origin-based well-known publication is independently tested.

## rfc8725-b0071  (rfc8725; set aside as unselected-jwt-cryptographic-mode)
Heading: 

> * Elliptic Curve Digital Signature Algorithm (ECDSA) signatures [ANSI-X962-2005] require a unique random value for every message that is signed. If even just a few bits of the random value are predictable across multiple messages, then the security of the signature scheme may be compromised. In the worst case, the private key may be recoverable by an attacker. To counter these attacks, JWT libraries SHOULD implement ECDSA using the deterministic approach defined in [RFC6979]. This approach is completely compatible with existing ECDSA verifiers and so can be implemented without new algorithm identifiers being required.

Earlier assessment: These branches concern ECDSA/ECDH, password/keyed-MAC or compressed/encrypted/nested JWT processing. The selected profiles use asymmetric RS256 JWS and explicitly reject other algorithms or nested/encrypted representations. They do not use human passwords as JWT keys or advertise those optional cryptographic branches; no conformance of unimplemented primitives is inferred.

## rfc8725-b0076  (rfc8725; set aside as unselected-jwt-cryptographic-mode)
Heading: 

> Elliptic Curve Diffie-Hellman Ephemeral Static (ECDH-ES) ephemeral public key (epk) inputs should be validated according to the recipient's chosen elliptic curve. For the NIST prime-order curves P-256, P-384, and P-521, validation MUST be performed according to Section 5.6.2.3.4 (ECC Partial Public-Key Validation Routine) of "Recommendation for Pair-Wise Key-Establishment Schemes Using Discrete Logarithm Cryptography" [nist-sp-800-56a-r3]. If the "X25519" or "X448" [RFC8037] algorithms are used, then the security considerations in [RFC8037] apply.

Earlier assessment: These branches concern ECDSA/ECDH, password/keyed-MAC or compressed/encrypted/nested JWT processing. The selected profiles use asymmetric RS256 JWS and explicitly reject other algorithms or nested/encrypted representations. They do not use human passwords as JWT keys or advertise those optional cryptographic branches; no conformance of unimplemented primitives is inferred.

## rfc8725-b0078  (rfc8725; set aside as unselected-jwt-cryptographic-mode)
Heading: 

> The Key Entropy and Random Values advice in Section 10.1 of [RFC7515] and the Password Considerations in Section 8.8 of [RFC7518] MUST be followed. In particular, human-memorizable passwords MUST NOT be directly used as the key to a keyed-MAC algorithm such as "HS256". Moreover, passwords should only be used to perform key encryption, rather than content encryption, as described in Section 4.8 of [RFC7518]. Note that even when used for key encryption, password- based encryption is still subject to brute-force attacks.

Earlier assessment: These branches concern ECDSA/ECDH, password/keyed-MAC or compressed/encrypted/nested JWT processing. The selected profiles use asymmetric RS256 JWS and explicitly reject other algorithms or nested/encrypted representations. They do not use human passwords as JWT keys or advertise those optional cryptographic branches; no conformance of unimplemented primitives is inferred.

## rfc8725-b0080  (rfc8725; set aside as unselected-jwt-cryptographic-mode)
Heading: 

> Compression of data SHOULD NOT be done before encryption, because such compressed data often reveals information about the plaintext.

Earlier assessment: These branches concern ECDSA/ECDH, password/keyed-MAC or compressed/encrypted/nested JWT processing. The selected profiles use asymmetric RS256 JWS and explicitly reject other algorithms or nested/encrypted representations. They do not use human passwords as JWT keys or advertise those optional cryptographic branches; no conformance of unimplemented primitives is inferred.

## rfc8725-b0096  (rfc8725; set aside as unselected-jwt-cryptographic-mode)
Heading: 

> When applying explicit typing to a Nested JWT, the "typ" Header Parameter containing the explicit type value MUST be present in the inner JWT of the Nested JWT (the JWT whose payload is the JWT Claims Set). In some cases, the same "typ" Header Parameter value will be present in the outer JWT as well, to explicitly type the entire Nested JWT.

Earlier assessment: These branches concern ECDSA/ECDH, password/keyed-MAC or compressed/encrypted/nested JWT processing. The selected profiles use asymmetric RS256 JWS and explicitly reject other algorithms or nested/encrypted representations. They do not use human passwords as JWT keys or advertise those optional cryptographic branches; no conformance of unimplemented primitives is inferred.

## rfc9728-b0060  (rfc9728; set aside as unselected-optional-protected-resource-metadata)
Heading: Protected Resource Metadata

> Additional protected resource metadata parameters MAY also be used.

Earlier assessment: The protected-resource metadata document uses its standard identifier, authorization-server, scope and bearer-method fields. It does not offer localized human-readable resource names/documents or arbitrary new extension parameters. Conditional language-tag, display-as-is and registration-author choices for those absent metadata values are not selected.

## rfc9728-b0061  (rfc9728; set aside as unselected-optional-protected-resource-metadata)
Heading: Human-Readable Resource Metadata

> Human-readable resource metadata values and resource metadata values that reference human-readable content MAY be represented in multiple languages and scripts. For example, the values of fields such as resource_name, resource_documentation, resource_tos_uri, and resource_policy_uri might have multiple locale-specific metadata values to facilitate use in different locations.

Earlier assessment: The protected-resource metadata document uses its standard identifier, authorization-server, scope and bearer-method fields. It does not offer localized human-readable resource names/documents or arbitrary new extension parameters. Conditional language-tag, display-as-is and registration-author choices for those absent metadata values are not selected.

## rfc9728-b0062  (rfc9728; set aside as unselected-optional-protected-resource-metadata)
Heading: Human-Readable Resource Metadata

> To specify the languages and scripts, language tags [BCP47] are added to resource metadata parameter names, delimited by a # character. Since member names as discussed in JSON are case sensitive, it is RECOMMENDED that language tag values used in Claim Names be spelled using the character case with which they are registered in the "Language Subtag Registry". In particular, normally, language names are spelled with lowercase characters, region names are spelled with uppercase characters, and languages are spelled with mixed-case characters. However, since language tag values are case insensitive per [BCP47], implementations SHOULD interpret the language tag values supplied in a case-insensitive manner. Per the recommendations in [BCP47], language tag values used in metadata parameter names should only be as specific as is necessary. For instance, using fr might be sufficient in many contexts, rather than fr-CA or fr-FR.

Earlier assessment: The protected-resource metadata document uses its standard identifier, authorization-server, scope and bearer-method fields. It does not offer localized human-readable resource names/documents or arbitrary new extension parameters. Conditional language-tag, display-as-is and registration-author choices for those absent metadata values are not selected.

## rfc9728-b0063  (rfc9728; set aside as unselected-optional-protected-resource-metadata)
Heading: Human-Readable Resource Metadata

> For example, a resource could represent its name in English as "resource_name#en": "My Resource" and its name in Italian as "resource_name#it": "La mia bella risorsa" within its metadata. Any or all of these names MAY be displayed to the end user, choosing which names to display based on system configuration, user preferences, or other factors.

Earlier assessment: The protected-resource metadata document uses its standard identifier, authorization-server, scope and bearer-method fields. It does not offer localized human-readable resource names/documents or arbitrary new extension parameters. Conditional language-tag, display-as-is and registration-author choices for those absent metadata values are not selected.

## rfc9728-b0064  (rfc9728; set aside as unselected-optional-protected-resource-metadata)
Heading: Human-Readable Resource Metadata

> If any human-readable field is sent without a language tag, parties using it MUST NOT make any assumptions about the language, character set, or script of the string value, and the string value MUST be used as is wherever it is presented in a user interface. To facilitate interoperability, it is RECOMMENDED that each kind of human-readable metadata provided include an instance of its metadata parameter without any language tags in addition to any language-specific parameters, and it is RECOMMENDED that any human-readable fields sent without language tags contain values suitable for display on a wide variety of systems.

Earlier assessment: The protected-resource metadata document uses its standard identifier, authorization-server, scope and bearer-method fields. It does not offer localized human-readable resource names/documents or arbitrary new extension parameters. Conditional language-tag, display-as-is and registration-author choices for those absent metadata values are not selected.

## rfc9728-b0065  (rfc9728; set aside as unselected-signed-protected-resource-metadata)
Heading: Signed Protected Resource Metadata

> In addition to JSON elements, metadata values MAY also be provided as a signed_metadata value, which is a JSON Web Token (JWT) [RFC7519] that asserts metadata values about the protected resource as a bundle. A set of metadata parameters that can be used in signed metadata as claims are defined in [PRMetadata]. The signed metadata MUST be digitally signed or MACed (protected with a Message Authentication Code) using a JSON Web Signature (JWS) and MUST contain an iss (issuer) claim denoting the party attesting to the claims in the signed metadata. Consumers of the metadata MAY ignore the signed metadata if they do not support this feature. If the consumer of the metadata supports signed metadata, metadata values conveyed in the signed metadata MUST take precedence over the corresponding values conveyed using plain JSON elements.

Earlier assessment: The protected resource publishes unsigned JSON metadata through the TLS processor boundary, not a signed_metadata bundle. It also does not provide a generic signed-metadata consuming client. The conditional JWS trust/issuer/precedence requirements are therefore not an implemented feature.

## rfc9728-b0066  (rfc9728; set aside as unselected-signed-protected-resource-metadata)
Heading: Signed Protected Resource Metadata

> Signed metadata is included in the protected resource metadata JSON object using this OPTIONAL metadata parameter:

Earlier assessment: The protected resource publishes unsigned JSON metadata through the TLS processor boundary, not a signed_metadata bundle. It also does not provide a generic signed-metadata consuming client. The conditional JWS trust/issuer/precedence requirements are therefore not an implemented feature.

## rfc9728-b0069  (rfc9728; set aside as unselected-alternative-protected-resource-suffix)
Heading: Obtaining Protected Resource Metadata

> Different applications utilizing OAuth protected resources in application-specific ways MAY define and register different well-known URI path suffixes for publishing protected resource metadata used by those applications. For instance, if the Example application uses an OAuth protected resource in an Example-specific way and there are Example-specific metadata values that it needs to publish, then it might register and use the example-protected-resource URI path suffix and publish the metadata document at the URL formed by inserting /.well-known/example-protected-resource between the host and path and/or query components of the protected resource's resource identifier. Alternatively, many such applications will use the default well-known URI string /.well-known/oauth-protected-resource, which is the right choice for general-purpose OAuth protected resources, and not register an application-specific one.

Earlier assessment: The resource chooses the standard oauth-protected-resource well-known suffix. It defines and registers no application-specific alternative suffix; the extension-author permission in this paragraph is not a runtime feature requirement.

## rfc9728-b0082  (rfc9728; set aside as unselected-signed-protected-resource-metadata)
Heading: Protected Resource Metadata Validation

> The recipient MUST validate that any signed metadata was signed by a key belonging to the issuer and that the signature is valid. If the signature does not validate or the issuer is not trusted, the recipient SHOULD treat this as an error condition.

Earlier assessment: The protected resource publishes unsigned JSON metadata through the TLS processor boundary, not a signed_metadata bundle. It also does not provide a generic signed-metadata consuming client. The conditional JWS trust/issuer/precedence requirements are therefore not an implemented feature.

## rfc9728-b0101  (rfc9728; set aside as unselected-protected-resource-challenge-extension)
Heading: WWW-Authenticate Response

> This parameter MAY also be used in WWW-Authenticate responses using authorization schemes other than "Bearer" [RFC6750], such as the DPoP scheme defined by [RFC9449].

Earlier assessment: These paragraphs permit additional authentication schemes, combined extension parameters and unsolicited metadata-refresh challenges. The selected resource supports Bearer and supplies resource_metadata on its authentication failures; it does not advertise DPoP, max_age challenge extensions or a client-side dynamic metadata reload feature.

## rfc9728-b0102  (rfc9728; set aside as unselected-protected-resource-challenge-extension)
Heading: WWW-Authenticate Response

> The resource_metadata parameter MAY be combined with other parameters defined in other extensions, such as the max_age parameter defined by [RFC9470].

Earlier assessment: These paragraphs permit additional authentication schemes, combined extension parameters and unsolicited metadata-refresh challenges. The selected resource supports Bearer and supplies resource_metadata on its authentication failures; it does not advertise DPoP, max_age challenge extensions or a client-side dynamic metadata reload feature.

## rfc9728-b0103  (rfc9728; set aside as unselected-protected-resource-challenge-extension)
Heading: Changes to Resource Metadata

> At any point, for any reason determined by the resource server, the protected resource MAY respond with a new WWW-Authenticate challenge that includes a value for the protected resource metadata URL to indicate that its metadata may have changed. If the client receives such a WWW-Authenticate response, it SHOULD retrieve the updated protected resource metadata and use the new metadata values obtained, after validating them as described in [PRConfigurationValidation]. Among other things, this enables a resource server to change which authorization servers it uses without any other coordination with clients.

Earlier assessment: These paragraphs permit additional authentication schemes, combined extension parameters and unsolicited metadata-refresh challenges. The selected resource supports Bearer and supplies resource_metadata on its authentication failures; it does not advertise DPoP, max_age challenge extensions or a client-side dynamic metadata reload feature.

## rfc9728-b0107  (rfc9728; set aside as unselected-protected-resource-challenge-extension)
Heading: Compatibility with Other Authentication Methods

> Resource servers MAY return other WWW-Authenticate headers indicating various authentication schemes. This allows the resource server to support clients that may or may not implement this specification and allows clients to choose their preferred authentication scheme.

Earlier assessment: These paragraphs permit additional authentication schemes, combined extension parameters and unsolicited metadata-refresh challenges. The selected resource supports Bearer and supplies resource_metadata on its authentication failures; it does not advertise DPoP, max_age challenge extensions or a client-side dynamic metadata reload feature.

