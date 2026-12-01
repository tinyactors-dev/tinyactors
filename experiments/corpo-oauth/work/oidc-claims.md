# oidc: 126 claims not built

## oidc-core-b0137  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.1.2.1.  Authentication Request

> If the ID Token received by the RP from the OP is encrypted, to use it as an id_token_hint, the Client MUST decrypt the signed ID Token contained within the encrypted ID Token. The Client MAY re-encrypt the signed ID token to the Authentication Server using a key that enables the server to decrypt the ID Token and use the re-encrypted ID token as the id_token_hint value.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0230  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.1.3.7.  ID Token Validation

> If the ID Token is encrypted, decrypt it using the keys and algorithms that the Client specified during Registration that the OP was to use to encrypt the ID Token. If encryption was negotiated with the OP at Registration time and the ID Token is not encrypted, the RP SHOULD reject it.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0241  (oidc-core; set aside as unrequested-optional-rp-feature)
Heading: 3.1.3.7.  ID Token Validation

> If the acr Claim was requested, the Client SHOULD check that the asserted Claim Value is appropriate. The meaning and processing of acr Claim Values is out of scope for this specification.

Earlier assessment: The fixed Google RP does not request acr or use the upstream access token to access protected APIs. Optional at_hash checking for that unused access token is not exercised; identity authorization relies on the verified ID token nonce and recipient. Downstream at_hash generation is separately implemented.

## oidc-core-b0244  (oidc-core; set aside as unrequested-optional-rp-feature)
Heading: 3.1.3.8.  Access Token Validation

> When using the Authorization Code Flow, if the ID Token contains an at_hash Claim, the Client MAY use it to validate the Access Token in the same manner as for the Implicit Flow, as defined in Section 3.2.2.9 (Access Token Validation), but using the ID Token and Access Token returned from the Token Endpoint.

Earlier assessment: The fixed Google RP does not request acr or use the upstream access token to access protected APIs. Optional at_hash checking for that unused access token is not exercised; identity authorization relies on the verified ID token nonce and recipient. Downstream at_hash generation is separately implemented.

## oidc-core-b0321  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.1.  Authentication Request

> REQUIRED. OAuth 2.0 Response Type value that determines the authorization processing flow to be used, including what parameters are returned from the endpoints used. When using the Hybrid Flow, this value is code id_token, code token, or code id_token token. The meanings of these values are defined in OAuth 2.0 Multiple Response Type Encoding Practices (de Medeiros, B., Ed., Scurtescu, M., Tarjan, P., and M. Jones, “OAuth 2.0 Multiple Response Type Encoding Practices,” February 2014.) [OAuth.Responses].

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0322  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.1.  Authentication Request

> REQUIRED if the Response Type of the request is code id_token or code id_token token and OPTIONAL when the Response Type of the request is code token. It is a string value used to associate a Client session with an ID Token, and to mitigate replay attacks. The value is passed through unmodified from the Authentication Request to the ID Token. Sufficient entropy MUST be present in the nonce values used to prevent attackers from guessing values. For implementation notes, see Section 15.5.2 (Nonce Implementation Notes).

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0337  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.6.  Authentication Error Response

> Whenever Error Response parameters are returned, such as when End-User denies the authorization or the End-User authentication fails, the Authorization Server MUST return the error Authorization Response in the fragment component of the Redirection URI, as defined in Section 4.2.2.1 of OAuth 2.0 (Hardt, D., Ed., “The OAuth 2.0 Authorization Framework,” October 2012.) [RFC6749] and OAuth 2.0 Multiple Response Type Encoding Practices (de Medeiros, B., Ed., Scurtescu, M., Tarjan, P., and M. Jones, “OAuth 2.0 Multiple Response Type Encoding Practices,” February 2014.) [OAuth.Responses], unless a different Response Mode was specified.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0339  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.8.  Authentication Response Validation

> When using the Hybrid Flow, the Client MUST validate the response as follows:

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0340  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.8.  Authentication Response Validation

> Verify that the response conforms to Section 5 of [OAuth.Responses] (de Medeiros, B., Ed., Scurtescu, M., Tarjan, P., and M. Jones, “OAuth 2.0 Multiple Response Type Encoding Practices,” February 2014.).

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0341  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.8.  Authentication Response Validation

> Follow the validation rules in RFC 6749, especially those in Sections 4.2.2 and 10.12.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0342  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.8.  Authentication Response Validation

> Follow the ID Token validation rules in Section 3.3.2.12 (ID Token Validation) when the response_type value used is code id_token or code id_token token.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0343  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.8.  Authentication Response Validation

> Follow the Access Token validation rules in Section 3.3.2.9 (Access Token Validation) when the response_type value used is code token or code id_token token.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0344  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.8.  Authentication Response Validation

> Follow the Authorization Code validation rules in Section 3.3.2.10 (Authorization Code Validation) when the response_type value used is code id_token or code id_token token.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0347  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.10.  Authorization Code Validation

> To validate an Authorization Code issued from the Authorization Endpoint with an ID Token, the Client SHOULD do the following:

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0351  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.10.  Authorization Code Validation

> The value of c_hash in the ID Token MUST match the value produced in the previous step if c_hash is present in the ID Token.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0355  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.11.  ID Token

> If a nonce parameter is present in the Authentication Request, Authorization Servers MUST include a nonce Claim in the ID Token.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0357  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.11.  ID Token

> If the ID Token is issued from the Authorization Endpoint with an access_token value, which is the case for the response_type value code id_token token, this is REQUIRED; otherwise, its inclusion is OPTIONAL.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0359  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.11.  ID Token

> If the ID Token is issued from the Authorization Endpoint with a code, which is the case for the response_type values code id_token and code id_token token, this is REQUIRED; otherwise, its inclusion is OPTIONAL.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0361  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.2.12.  ID Token Validation

> When using the Hybrid Flow, the contents of an ID Token returned from the Authorization Endpoint MUST be validated in the same manner as for the Implicit Flow, as defined in Section 3.2.2.11 (ID Token Validation).

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0369  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.3.6.  ID Token

> If an ID Token is returned from both the Authorization Endpoint and from the Token Endpoint, which is the case for the response_type values code id_token and code id_token token, the iss and sub Claim Values MUST be identical in both ID Tokens. All Claims about the Authentication event present in either SHOULD be present in both. If either ID Token contains Claims about the End-User, any that are present in both SHOULD have the same values in both. Note that the OP MAY choose to return fewer Claims about the End-User from the Authorization Endpoint, for instance, for privacy reasons. The at_hash and c_hash Claims MAY be omitted from the ID Token returned from the Token Endpoint even when these Claims are present in the ID Token returned from the Authorization Endpoint, because the ID Token and Access Token values returned from the Token Endpoint are already cryptographically bound together by the TLS encryption performed by the Token Endpoint.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0370  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.3.7.  ID Token Validation

> When using the Hybrid Flow, the contents of an ID Token returned from the Token Endpoint MUST be validated in the same manner as for the Authorization Code Flow, as defined in Section 3.1.3.7 (ID Token Validation).

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0371  (oidc-core; set aside as unsupported-optional-feature)
Heading: 3.3.3.8.  Access Token

> If an Access Token is returned from both the Authorization Endpoint and from the Token Endpoint, which is the case for the response_type values code token and code id_token token, their values MAY be the same or they MAY be different. Note that different Access Tokens might be returned be due to the different security characteristics of the two endpoints and the lifetimes and the access to resources granted by them might also be different.

Earlier assessment: Hybrid response types code id_token, code token and code id_token token are not advertised or registered by either selected profile. The issuer offers code plus, only in oidc-dynamic, id_token and id_token token; these Hybrid-only obligations therefore have no supported invocation.

## oidc-core-b0376  (oidc-core; set aside as unsupported-optional-feature)
Heading: 4.  Initiating Login from a Third Party

> REQUIRED. Issuer Identifier for the OP that the RP is to send the Authentication Request to. Its value MUST be a URL using the https scheme.

Earlier assessment: Third-party initiated login is not offered: initiate_login_uri/target_link_uri have no receiving endpoint and no arbitrary external issuer is followed. Login starts through the issuer authorization endpoint with a registered client and redirect.

## oidc-core-b0377  (oidc-core; set aside as unsupported-optional-feature)
Heading: 4.  Initiating Login from a Third Party

> OPTIONAL. Hint to the Authorization Server about the End-User to be authenticated. The meaning of this string-valued parameter is left to the OP's discretion. In common use cases, the value will contain an e-mail address, phone number, or username collected by the RP before requesting authentication at the OP. For example, this hint can be used by an RP after it asks the End-User for their e-mail address (or other identifier), passing that identifier as a hint to the OpenID Provider. It is RECOMMENDED that the hint value match the value provided for discovery. Other uses MAY include using the sub claim from the ID Token as the hint value or potentially other kinds of information about the requested authentication.

Earlier assessment: Third-party initiated login is not offered: initiate_login_uri/target_link_uri have no receiving endpoint and no arbitrary external issuer is followed. Login starts through the issuer authorization endpoint with a registered client and redirect.

## oidc-core-b0378  (oidc-core; set aside as unsupported-optional-feature)
Heading: 4.  Initiating Login from a Third Party

> OPTIONAL. URL that the RP is requested to redirect to after authentication. RPs MUST verify the value of the target_link_uri to prevent being used as an open redirector to external sites.

Earlier assessment: Third-party initiated login is not offered: initiate_login_uri/target_link_uri have no receiving endpoint and no arbitrary external issuer is followed. Login starts through the issuer authorization endpoint with a registered client and redirect.

## oidc-core-b0381  (oidc-core; set aside as unsupported-optional-feature)
Heading: 4.  Initiating Login from a Third Party

> Other parameters MAY be sent, if defined by extensions. Any parameters used that are not understood MUST be ignored by the Client.

Earlier assessment: Third-party initiated login is not offered: initiate_login_uri/target_link_uri have no receiving endpoint and no arbitrary external issuer is followed. Login starts through the issuer authorization endpoint with a registered client and redirect.

## oidc-core-b0382  (oidc-core; set aside as unsupported-optional-feature)
Heading: 4.  Initiating Login from a Third Party

> Clients SHOULD employ frame busting and other techniques to prevent End-Users from being logged in by third party sites without their knowledge through attacks such as Clickjacking. Refer to Section 4.4.1.9 of [RFC6819] (Lodderstedt, T., Ed., McGloin, M., and P. Hunt, “OAuth 2.0 Threat Model and Security Considerations,” January 2013.) for more details.

Earlier assessment: Third-party initiated login is not offered: initiate_login_uri/target_link_uri have no receiving endpoint and no arbitrary external issuer is followed. Login starts through the issuer authorization endpoint with a registered client and redirect.

## oidc-core-b0385  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.1.1.  Address Claim

> The Address Claim represents a physical mailing address. Implementations MAY return only a subset of the fields of an address, depending upon the information available and the End-User's privacy preferences. For example, the country and region might be returned without returning more fine-grained address information.

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0386  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.1.1.  Address Claim

> Implementations MAY return just the full address as a single string in the formatted sub-field, or they MAY return just the individual component fields using the other sub-fields, or they MAY return both. If both variants are returned, they SHOULD represent the same address, with the formatted address indicating how the component fields are combined.

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0389  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.1.1.  Address Claim

> Full mailing address, formatted for display or use on a mailing label. This field MAY contain multiple lines, separated by newlines. Newlines can be represented either as a carriage return/line feed pair ("\r\n") or as a single line feed character ("\n").

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0390  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.1.1.  Address Claim

> Full street address component, which MAY include house number, street name, Post Office Box, and multi-line extended street address information. This field MAY contain multiple lines, separated by newlines. Newlines can be represented either as a carriage return/line feed pair ("\r\n") or as a single line feed character ("\n").

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0397  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.2.  Claims Languages and Scripts

> Human-readable Claim Values and Claim Values that reference human-readable values MAY be represented in multiple languages and scripts. To specify the languages and scripts, BCP47 (Phillips, A., Ed. and M. Davis, Ed., “Tags for Identifying Languages,” September 2009.) [RFC5646] language tags are added to member names, delimited by a # character. For example, family_name#ja-Kana-JP expresses the Family Name in Katakana in Japanese, which is commonly used to index and represent the phonetics of the Kanji representation of the same name represented as family_name#ja-Hani-JP. As another example, both website and website#de Claim Values might be returned, referencing a Web site in an unspecified language and a Web site in German.

Earlier assessment: No localized human-readable claim values are offered: UserInfo is sub-only and no profile/email/address/phone scopes are advertised. claims_locales is accepted without errors, satisfying minimum OP support, but localized claim-name emission/consumption is not an exercised optional feature.

## oidc-core-b0398  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.2.  Claims Languages and Scripts

> Since Claim Names are case sensitive, it is strongly RECOMMENDED that language tag values used in Claim Names be spelled using the character case with which they are registered in the IANA "Language Subtag Registry" [IANA.Language] (IANA, “Language Subtag Registry,” .). In particular, normally language names are spelled with lowercase characters, region names are spelled with uppercase characters, and scripts are spelled with mixed case characters. However, since BCP47 language tag values are case insensitive, implementations SHOULD interpret the language tag values supplied in a case-insensitive manner.

Earlier assessment: No localized human-readable claim values are offered: UserInfo is sub-only and no profile/email/address/phone scopes are advertised. claims_locales is accepted without errors, satisfying minimum OP support, but localized claim-name emission/consumption is not an exercised optional feature.

## oidc-core-b0418  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.3.2.  Successful UserInfo Response

> If the UserInfo Response is signed and/or encrypted, then the Claims are returned in a JWT and the content-type MUST be application/jwt. The response MAY be encrypted without also being signed. If both signing and encryption are requested, the response MUST be signed then encrypted, with the result being a Nested JWT, as defined in [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.).

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0419  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.3.2.  Successful UserInfo Response

> If signed, the UserInfo Response MUST contain the Claims iss (issuer) and aud (audience) as members. The iss value MUST be the OP's Issuer Identifier URL. The aud value MUST be or include the RP's Client ID value.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0434  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.4.  Requesting Claims using Scope Values

> OPTIONAL. This scope value requests access to the End-User's default profile Claims, which are: name, family_name, given_name, middle_name, nickname, preferred_username, profile, picture, website, gender, birthdate, zoneinfo, locale, and updated_at.

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0435  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.4.  Requesting Claims using Scope Values

> OPTIONAL. This scope value requests access to the email and email_verified Claims.

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0436  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.4.  Requesting Claims using Scope Values

> OPTIONAL. This scope value requests access to the address Claim.

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0437  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.4.  Requesting Claims using Scope Values

> OPTIONAL. This scope value requests access to the phone_number and phone_number_verified Claims.

Earlier assessment: The offered scopes are openid, mcp:read and offline_access; profile, email, address and phone are not offered. UserInfo intentionally returns only sub. No human address/profile/phone/email release format is negotiated.

## oidc-core-b0445  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.  Requesting Claims using the "claims" Request Parameter

> OPTIONAL. This parameter is used to request that specific Claims be returned. The value is a JSON object listing the requested Claims.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0447  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.  Requesting Claims using the "claims" Request Parameter

> The claims Authentication Request parameter requests that specific Claims be returned from the UserInfo Endpoint and/or in the ID Token. It is represented as a JSON object containing lists of Claims being requested from these locations. Properties of the Claims being requested MAY also be specified.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0451  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.  Requesting Claims using the "claims" Request Parameter

> OPTIONAL. Requests that the listed individual Claims be returned from the UserInfo Endpoint. If present, the listed Claims are being requested to be added to any Claims that are being requested using scope values. If not present, the Claims being requested from the UserInfo Endpoint are only those requested using scope values.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0452  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.  Requesting Claims using the "claims" Request Parameter

> When the userinfo member is used, the request MUST also use a response_type value that results in an Access Token being issued to the Client for use at the UserInfo Endpoint.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0453  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.  Requesting Claims using the "claims" Request Parameter

> OPTIONAL. Requests that the listed individual Claims be returned in the ID Token. If present, the listed Claims are being requested to be added to the default Claims in the ID Token. If not present, the default ID Token Claims are requested, as per the ID Token definition in Section 2 (ID Token) and per the additional per-flow ID Token requirements in Sections 3.1.3.6 (ID Token), 3.2.2.10 (ID Token), 3.3.2.11 (ID Token), and 3.3.3.6 (ID Token).

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0455  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.  Requesting Claims using the "claims" Request Parameter

> Other members MAY be present. Any members used that are not understood MUST be ignored.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0458  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> The userinfo and id_token members of the claims request both are JSON objects with the names of the individual Claims being requested as the member names. The member values MUST be one of the following:

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0460  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> OPTIONAL. Indicates whether the Claim being requested is an Essential Claim. If the value is true, this indicates that the Claim is an Essential Claim. For instance, the Claim request: "auth_time": {"essential": true} can be used to specify that it is Essential to return an auth_time Claim Value.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0462  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> By requesting Claims as Essential Claims, the RP indicates to the End-User that releasing these Claims will ensure a smooth authorization for the specific task requested by the End-User. Note that even if the Claims are not available because the End-User did not authorize their release or they are not present, the Authorization Server MUST NOT generate an error when Claims are not returned, whether they are Essential or Voluntary, unless otherwise specified in the description of the specific claim.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0463  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> OPTIONAL. Requests that the Claim be returned with a particular value. For instance, the Claim request: "sub": {"value": "248289761001"} can be used to specify that the request apply to the End-User with Subject Identifier 248289761001.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0464  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> The value of the value member MUST be a valid value for the Claim being requested. Definitions of individual Claims can include requirements on how and whether the value qualifier is to be used when requesting that Claim. An equality comparison is used to determine whether the requested Claim value matches.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0465  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> When the Claim value does not match the requested value, the Claim is not included in the response. If the Claim was sub, a mismatch MUST cause the authentication to fail, as described in Section 3.1.2.2 (Authentication Request Validation).

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0466  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> OPTIONAL. Requests that the Claim be returned with one of a set of values, with the values appearing in order of preference. This is processed equivalently to a value request, except that a choice of acceptable Claim values is provided.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0468  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> The values in the values member array MUST be valid values for the Claim being requested. Definitions of individual Claims can include requirements on how and whether the values qualifier is to be used when requesting that Claim. An equality comparison is used to determine whether the requested Claim values match.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0470  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.  Individual Claims Requests

> Other members MAY be defined to provide additional information about the requested Claims. Any members used that are not understood MUST be ignored.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0474  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.1.1.  Requesting the "acr" Claim

> If the acr Claim is requested as an Essential Claim for the ID Token with a value or values parameter requesting specific Authentication Context Class Reference values and the implementation supports the claims parameter, the Authorization Server MUST return an acr Claim Value that matches one of the requested values. The Authorization Server MAY ask the End-User to re-authenticate with additional factors to meet this requirement. If this is an Essential Claim and the requirement cannot be met, then the Authorization Server MUST treat that outcome as a failed authentication attempt.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0477  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.2.  Languages and Scripts for Individual Claims

> As described in Section 5.2 (Claims Languages and Scripts), human-readable Claim Values and Claim Values that reference human-readable values MAY be represented in multiple languages and scripts. Within a request for individual Claims, requested languages and scripts for particular Claims MAY be requested by including Claim Names that contain #-separated BCP47 (Phillips, A., Ed. and M. Davis, Ed., “Tags for Identifying Languages,” September 2009.) [RFC5646] language tags in the Claims request, using the Claim Name syntax specified in Section 5.2 (Claims Languages and Scripts). For example, a Family Name in Katakana in Japanese can be requested using the Claim Name family_name#ja-Kana-JP and a Kanji representation of the Family Name in Japanese can be requested using the Claim Name family_name#ja-Hani-JP. A German-language Web site can be requested with the Claim Name website#de.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0478  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.5.2.  Languages and Scripts for Individual Claims

> If an OP receives a request for human-readable Claims in a language and script that it does not have, any versions of those Claims returned that do not use the requested language and script SHOULD use a language tag in the Claim Name.

Earlier assessment: Discovery explicitly advertises claims_parameter_supported=false. Individual claim selection, essential/value/values qualifiers, localized individual claims and essential acr negotiation are not an offered feature; the provider returns its minimal normal claim set. The supported id_token_hint mechanism independently enforces subject binding.

## oidc-core-b0490  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> JSON object whose member names are the Claim Names for the Aggregated and Distributed Claims. The member values are references to the member names in the _claim_sources member from which the actual Claim Values can be retrieved. The OP MAY omit some Claims available from referenced Claims Providers from the set of Claim Names.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0491  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> REQUIRED. JWT containing Claim Values.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0492  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> The JWT SHOULD NOT contain a sub (subject) Claim unless its value is an identifier for the End-User at the Claims Provider (and not for the OpenID Provider or another party); this typically means that a sub Claim SHOULD NOT be provided.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0493  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> REQUIRED. OAuth 2.0 resource endpoint from which the associated Claim can be retrieved. The endpoint URL MUST return the Claim as a JWT.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0494  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> OPTIONAL. Access Token enabling retrieval of the Claims from the endpoint URL by using the OAuth 2.0 Bearer Token Usage (Jones, M. and D. Hardt, “The OAuth 2.0 Authorization Framework: Bearer Token Usage,” October 2012.) [RFC6750] protocol. Claims SHOULD be requested using the Authorization Request header field and Claims Providers MUST support this method. If the Access Token is not available, RPs MAY need to retrieve the Access Token out of band or use an Access Token that was pre-negotiated between the Claims Provider and RP, or the Claims Provider MAY reauthenticate the End-User and/or reauthorize the RP.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0495  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> Since it is not an error condition to not return a requested Claim, RPs MUST be prepared to handle the condition that some Claims listed in _claim_sources are not returned from the Claims Provider. They SHOULD treat this the same as when any other requested Claim is not returned.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0496  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> A sub (subject) Claim SHOULD NOT be returned from the Claims Provider unless its value is an identifier for the End-User at the Claims Provider (and not for the OpenID Provider or another party); this typically means that a sub Claim SHOULD NOT be provided.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0498  (oidc-core; set aside as unsupported-optional-feature)
Heading: 5.6.2.  Aggregated and Distributed Claims

> An iss (issuer) Claim SHOULD be included in any JWT issued by a Claims Provider so that the Claims Provider's keys can be retrieved for signature validation of the JWT. The value of the Claim is the Claims Provider's Issuer Identifier URL.

Earlier assessment: Only Normal Claims are emitted and consumed. Aggregated/Distributed Claims, _claim_names/_claim_sources and external Claims Provider retrieval are optional and are not advertised or implemented by the selected issuer/RP roles.

## oidc-core-b0528  (oidc-core; set aside as unsupported-optional-feature)
Heading: 6.1.  Passing a Request Object by Value

> The Request Object MAY also be encrypted using JWE (Jones, M. and J. Hildebrand, “JSON Web Encryption (JWE),” May 2015.) [JWE] and MAY be encrypted without also being signed. If both signing and encryption are performed, it MUST be signed then encrypted, with the result being a Nested JWT, as defined in [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.).

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0566  (oidc-core; set aside as unsupported-optional-feature)
Heading: 6.3.1.  Encrypted Request Object

> The Authorization Server MUST decrypt the JWT in accordance with the JSON Web Encryption (Jones, M. and J. Hildebrand, “JSON Web Encryption (JWE),” May 2015.) [JWE] specification. The result MAY be either a signed or unsigned (unsecured) Request Object. In the former case, signature validation MUST be performed as defined in Section 6.3.2 (Signed Request Object).

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0567  (oidc-core; set aside as unsupported-optional-feature)
Heading: 6.3.1.  Encrypted Request Object

> The Authorization Server MUST return an error if decryption fails.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0584  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.2.1.  Providing Information with the "registration" Request Parameter

> OPTIONAL. This parameter is used by the Client to provide information about itself to a Self-Issued OP that would normally be provided to an OP during Dynamic Client Registration. The value is a JSON object containing Client metadata values, as defined in Section 2.1 of the OpenID Connect Dynamic Client Registration 1.0 (Sakimura, N., Bradley, J., and M. Jones, “OpenID Connect Dynamic Client Registration 1.0,” December 2023.) [OpenID.Registration] specification. The registration parameter SHOULD NOT be used when the OP is not a Self-Issued OP.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0586  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.2.1.  Providing Information with the "registration" Request Parameter

> None of this information is REQUIRED by Self-Issued OPs, so the use of this parameter is OPTIONAL.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0592  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> REQUIRED. scope parameter value, as specified in Section 3.1.2 (Authorization Endpoint).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0593  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> REQUIRED. Constant string value id_token.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0594  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> REQUIRED. Client ID value for the Client, which in this case contains the redirect_uri value of the Client. Since the Client's redirect_uri URI value is communicated as the Client ID, a redirect_uri parameter is NOT REQUIRED to also be included in the request.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0595  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> OPTIONAL. id_token_hint parameter value, as specified in Section 3.1.2 (Authorization Endpoint). Encrypting content to Self-Issued OPs is not supported.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0596  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> OPTIONAL. claims parameter value, as specified in Section 5.5 (Requesting Claims using the "claims" Request Parameter).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0597  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> OPTIONAL. This parameter is used by the Client to provide information about itself to a Self-Issued OP that would normally be provided to an OP during Dynamic Client Registration, as specified in Section 7.2.1 (Providing Information with the "registration" Request Parameter).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0598  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> OPTIONAL. Request Object value, as specified in Section 6.1 (Passing a Request Object by Value). Encrypting content to Self-Issued OPs is not supported.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0600  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> Other parameters MAY be sent. Note that all Claims are returned in the ID Token.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0601  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.3.  Self-Issued OpenID Provider Request

> The entire URL MUST NOT exceed 2048 ASCII characters.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0604  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.4.  Self-Issued OpenID Provider Response

> REQUIRED. Public key used to check the signature of an ID Token issued by a Self-Issued OpenID Provider, as specified in Section 7 (Self-Issued OpenID Provider). The key is a bare key in JWK [JWK] (Jones, M., “JSON Web Key (JWK),” May 2015.) format (not an X.509 certificate value). The sub_jwk value is a JSON object. Use of the sub_jwk Claim is NOT RECOMMENDED when the OP is not Self-Issued.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0610  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.4.  Self-Issued OpenID Provider Response

> The sub (subject) Claim value is the base64url-encoded representation of the thumbprint of the key in the sub_jwk Claim. This thumbprint value is computed as the SHA-256 hash of the octets of the UTF-8 representation of a JWK constructed containing only the REQUIRED members to represent the key, with the member names sorted into lexicographic order, and with no whitespace or line breaks. For instance, when the kty value is RSA, the member names e, kty, and n are the ones present in the constructed JWK used in the thumbprint computation and appear in that order; when the kty value is EC, the member names crv, kty, x, and y are present in that order. Note that this thumbprint calculation is the same as that defined in the JWK Thumbprint [JWK.Thumbprint] (Jones, M. and N. Sakimura, “JSON Web Key (JWK) Thumbprint,” September 2015.) specification.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0611  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.4.  Self-Issued OpenID Provider Response

> No Access Token is returned for accessing a UserInfo Endpoint, so all Claims returned MUST be in the ID Token.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0613  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> To validate the ID Token received, the Client MUST do the following:

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0615  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> The Client MUST validate that the value of the iss (issuer) Claim is https://self-issued.me. If iss contains a different value, the ID Token is not Self-Issued, and instead it MUST be validated according to Section 3.1.3.7 (ID Token Validation).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0616  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> The Client MUST validate that the aud (audience) Claim contains the value of the redirect_uri that the Client sent in the Authentication Request as an audience.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0617  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> The Client MUST validate the signature of the ID Token according to JWS (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Signature (JWS),” May 2015.) [JWS] using the algorithm specified in the alg Header Parameter of the JOSE Header, using the key in the sub_jwk Claim; the key is a bare key in JWK format (not an X.509 certificate value).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0618  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> The alg value SHOULD be the default of RS256. It MAY also be ES256.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0619  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> The Client MUST validate that the sub Claim value is the base64url-encoded representation of the thumbprint of the key in the sub_jwk Claim, as specified in Section 7.4 (Self-Issued OpenID Provider Response).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0620  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> The current time MUST be before the time represented by the exp Claim (possibly allowing for some small leeway to account for clock skew).

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0622  (oidc-core; set aside as unsupported-optional-feature)
Heading: 7.5.  Self-Issued ID Token Validation

> A nonce Claim MUST be present and its value checked to verify that it is the same value as the one that was sent in the Authentication Request. The Client SHOULD check the nonce value for replay attacks. The precise method for detecting replay attacks is Client specific.

Earlier assessment: Neither issuer nor the fixed Google relying-party integration implements the optional Self-Issued OpenID Provider protocol. self-issued.me, sub_jwk, self-issued redirect identifiers and inline registration are not negotiated; inline registration is explicitly rejected.

## oidc-core-b0630  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> When pairwise Subject Identifiers are used, the OpenID Provider MUST calculate a unique sub (subject) value for each Sector Identifier. The Subject Identifier value MUST NOT be reversible by any party other than the OpenID Provider.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0631  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> Providers that use pairwise sub values and support Dynamic Client Registration (Sakimura, N., Bradley, J., and M. Jones, “OpenID Connect Dynamic Client Registration 1.0,” December 2023.) [OpenID.Registration] SHOULD use the sector_identifier_uri parameter. It provides a way for a group of websites under common administrative control to have consistent pairwise sub values independent of the individual domain names. It also provides a way for Clients to change redirect_uri domains without having to re-register all of their users.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0632  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> If the Client has not provided a value for sector_identifier_uri in Dynamic Client Registration (Sakimura, N., Bradley, J., and M. Jones, “OpenID Connect Dynamic Client Registration 1.0,” December 2023.) [OpenID.Registration], the Sector Identifier used for pairwise identifier calculation is the host component of the registered redirect_uri. If there are multiple hostnames in the registered redirect_uris, the Client MUST register a sector_identifier_uri.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0633  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> When a sector_identifier_uri is provided, the host component of that URL is used as the Sector Identifier for the pairwise identifier calculation. The value of the sector_identifier_uri MUST be a URL using the https scheme that points to a JSON file containing an array of redirect_uri values. The values of the registered redirect_uris MUST be included in the elements of the array.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0635  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> The Subject Identifier value MUST NOT be reversible by any party other than the OpenID Provider.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0636  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> Distinct Sector Identifier values MUST result in distinct Subject Identifier values.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0637  (oidc-core; set aside as unsupported-optional-feature)
Heading: 8.1.  Pairwise Identifier Algorithm

> The algorithm MUST be deterministic.

Earlier assessment: The issuer advertises subject_types_supported=[public] and registration rejects pairwise subject_type and sector identifier metadata. This conditional pairwise identifier algorithm is not invoked. Public subject identifiers remain stable issuer-scoped opaque values.

## oidc-core-b0650  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The Client authenticates in accordance with JSON Web Token (JWT) Profile for OAuth 2.0 Client Authentication and Authorization Grants (Jones, M., Campbell, B., and C. Mortimore, “JSON Web Token (JWT) Profile for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) [OAuth.JWT] and Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants (Campbell, B., Mortimore, C., Jones, M., and Y. Goland, “Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) [OAuth.Assertions]. The JWT MUST contain the following REQUIRED Claim Values and MAY contain the following OPTIONAL Claim Values:

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0651  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Issuer. This MUST contain the client_id of the OAuth Client.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0652  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Subject. This MUST contain the client_id of the OAuth Client.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0653  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Audience. The aud (audience) Claim. Value that identifies the Authorization Server as an intended audience. The Authorization Server MUST verify that it is an intended audience for the token. The Audience SHOULD be the URL of the Authorization Server's Token Endpoint.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0654  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. JWT ID. A unique identifier for the token, which can be used to prevent reuse of the token. These tokens MUST only be used once, unless conditions for reuse were negotiated between the parties; any such negotiation is beyond the scope of this specification.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0655  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Expiration time on or after which the JWT MUST NOT be accepted for processing.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0656  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> OPTIONAL. Time at which the JWT was issued.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0657  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The JWT MAY contain other Claims. Any Claims used that are not understood MUST be ignored.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0658  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The authentication token MUST be sent as the value of the [OAuth.Assertions] (Campbell, B., Mortimore, C., Jones, M., and Y. Goland, “Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) client_assertion parameter.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0659  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The value of the [OAuth.Assertions] (Campbell, B., Mortimore, C., Jones, M., and Y. Goland, “Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) client_assertion_type parameter MUST be "urn:ietf:params:oauth:client-assertion-type:jwt-bearer", per [OAuth.JWT] (Jones, M., Campbell, B., and C. Mortimore, “JSON Web Token (JWT) Profile for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.).

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0660  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> Clients that have registered a public key sign a JWT using that key. The Client authenticates in accordance with JSON Web Token (JWT) Profile for OAuth 2.0 Client Authentication and Authorization Grants (Jones, M., Campbell, B., and C. Mortimore, “JSON Web Token (JWT) Profile for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) [OAuth.JWT] and Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants (Campbell, B., Mortimore, C., Jones, M., and Y. Goland, “Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) [OAuth.Assertions]. The JWT MUST contain the following REQUIRED Claim Values and MAY contain the following OPTIONAL Claim Values:

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0661  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Issuer. This MUST contain the client_id of the OAuth Client.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0662  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Subject. This MUST contain the client_id of the OAuth Client.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0663  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Audience. The aud (audience) Claim. Value that identifies the Authorization Server as an intended audience. The Authorization Server MUST verify that it is an intended audience for the token. The Audience SHOULD be the URL of the Authorization Server's Token Endpoint.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0664  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. JWT ID. A unique identifier for the token, which can be used to prevent reuse of the token. These tokens MUST only be used once, unless conditions for reuse were negotiated between the parties; any such negotiation is beyond the scope of this specification.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0665  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> REQUIRED. Expiration time on or after which the JWT MUST NOT be accepted for processing.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0666  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> OPTIONAL. Time at which the JWT was issued.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0667  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The JWT MAY contain other Claims. Any Claims used that are not understood MUST be ignored.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0668  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The authentication token MUST be sent as the value of the [OAuth.Assertions] (Campbell, B., Mortimore, C., Jones, M., and Y. Goland, “Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) client_assertion parameter.

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0669  (oidc-core; set aside as unsupported-optional-feature)
Heading: 9.  Client Authentication

> The value of the [OAuth.Assertions] (Campbell, B., Mortimore, C., Jones, M., and Y. Goland, “Assertion Framework for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.) client_assertion_type parameter MUST be "urn:ietf:params:oauth:client-assertion-type:jwt-bearer", per [OAuth.JWT] (Jones, M., Campbell, B., and C. Mortimore, “JSON Web Token (JWT) Profile for OAuth 2.0 Client Authentication and Authorization Grants,” May 2015.).

Earlier assessment: The only offered client authentication methods are none, client_secret_basic and client_secret_post. JWT assertions (client_secret_jwt/private_key_jwt), their claims and their one-use assertion lifecycle are not registered or advertised; unsupported methods are rejected.

## oidc-core-b0674  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.  Signatures and Encryption

> When the message is both signed and encrypted, it MUST be signed first and then encrypted, per Section 16.14 (Signing and Encryption Order), with the result being a Nested JWT, as specified in [JWT] (Jones, M., Bradley, J., and N. Sakimura, “JSON Web Token (JWT),” May 2015.). Note that all JWE encryption methods perform integrity checking.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0680  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.1.  Signing

> When using MAC-based signatures, the alg Header Parameter value of the JOSE Header MUST be set to a MAC algorithm, as defined in JSON Web Algorithms (Jones, M., “JSON Web Algorithms (JWA),” May 2015.) [JWA]. The MAC key used is the octets of the UTF-8 representation of the client_secret value. See Section 16.19 (Symmetric Key Entropy) for a discussion of entropy requirements for client_secret values. Symmetric signatures MUST NOT be used by public (non-confidential) Clients because of their inability to keep secrets.

Earlier assessment: No MAC-signed ID token, symmetric JOSE encryption or client_secret-derived JOSE key is offered. RS256 asymmetric signing is used; registered secrets authenticate clients by hashing and are not used as JOSE keys.

## oidc-core-b0684  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.2.  Encryption

> The encrypting party MUST select an encryption algorithm based on the algorithms supported by the recipient.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0686  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.2.  Encryption

> The public key to which the content was encrypted MUST be a public key used for encryption published by the recipient in its JWK Set document. If there are multiple keys in the referenced JWK Set document, a kid value MUST be provided in the JOSE Header. Use the supported RSA encryption algorithm to encrypt a random Content Encryption Key to be used for encrypting the signed JWT. The key usage of the respective keys MUST include encryption.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0687  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.2.  Encryption

> Create an ephemeral Elliptic Curve public key for the epk element of the JOSE Header. The other public key used for the key agreement computation MUST be a public key published by the recipient in its JWK Set document. If there are multiple keys in the referenced JWK Set document, a kid value MUST be provided in the JOSE Header. Use the ECDH-ES algorithm to agree upon a Content Encryption Key to be used for encrypting the signed JWT. The key usage of the respective keys MUST support encryption.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0688  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.2.  Encryption

> The symmetric encryption key is derived from the client_secret value by using the left-most bits of a truncated SHA-2 hash of the octets of the UTF-8 representation of the client_secret. For keys of 256 or fewer bits, SHA-256 is used; for keys of 257-384 bits, SHA-384 is used; for keys of 385-512 bits, SHA-512 is used. The hash value MUST be truncated retaining the left-most bits to the appropriate bit length for the AES key wrapping or direct encryption algorithm used, for instance, truncating the SHA-256 hash to 128 bits for A128KW. If a symmetric key with greater than 512 bits is needed, a different method of deriving the key from the client_secret would have to be defined by an extension. Symmetric encryption MUST NOT be used by public (non-confidential) Clients because of their inability to keep secrets.

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0692  (oidc-core; set aside as unsupported-optional-feature)
Heading: 10.2.1.  Rotation of Asymmetric Encryption Keys

> To rotate keys, the decrypting party can publish new keys at its jwks_uri location and remove from the JWK Set those that are being decommissioned. The jwks_uri SHOULD include a Cache-Control header in the response that contains a max-age directive, as defined in RFC 7234 (Fielding, R., Ed., Nottingham, M., Ed., and J. Reschke, Ed., “Hypertext Transfer Protocol (HTTP/1.1): Caching,” June 2014.) [RFC7234], which enables the encrypting party to safely cache the JWK Set and not have to re-retrieve the document for every encryption event. The decrypting party SHOULD remove decommissioned keys from the JWK Set referenced by jwks_uri but retain them internally for some reasonable period of time, coordinated with the cache duration, to facilitate a smooth transition between keys by allowing the encrypting party some time to obtain the new keys. The cache duration SHOULD also be coordinated with the issuance of new signing keys, as described in Section 10.1.1 (Rotation of Asymmetric Signing Keys).

Earlier assessment: JWE and signed/encrypted UserInfo are not negotiated. Registration rejects unsupported encryption/signing preferences, only RS256 signed ID tokens and JSON UserInfo are offered, and incoming five-part encrypted JWTs are rejected. Conditional decryption/encryption-order requirements do not activate.

## oidc-core-b0816  (oidc-core; set aside as unoffered-transport-binding)
Heading: 16.11.  Token Substitution

> When designing another binding of this specification to a protocol incapable of strongly binding Token Endpoint requests to responses, additional mechanisms to address this issue MUST be utilized. One such mechanism could be to include an ID Token with a c_hash Claim in the token request and response.

Earlier assessment: No additional non-HTTP token transport binding is designed or offered. Token requests use the correlated HTTPS endpoint/processor exchange; this conditional obligation for a different protocol binding is not activated.

## oidc-core-b0831  (oidc-core; set aside as unsupported-optional-feature)
Heading: 16.19.  Symmetric Key Entropy

> In Section 10.1 (Signing) and Section 10.2 (Encryption), keys are derived from the client_secret value. Thus, when used with symmetric signing or encryption operations, client_secret values MUST contain sufficient entropy to generate cryptographically strong keys. Also, client_secret values MUST also contain at least the minimum of number of octets required for MAC keys for the particular algorithm used. So for instance, for HS256, the client_secret value MUST contain at least 32 octets (and almost certainly SHOULD contain more, since client_secret values are likely to use a restricted alphabet).

Earlier assessment: No MAC-signed ID token, symmetric JOSE encryption or client_secret-derived JOSE key is offered. RS256 asymmetric signing is used; registered secrets authenticate clients by hashing and are not used as JOSE keys.

