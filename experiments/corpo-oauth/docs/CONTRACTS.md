# Message contracts

A chart and an I/O processor talk in JSON messages: `{type, event, data}`,
where `type` is the processor's URI, `event` the message's name and `data` an
object. Every message has a contract, and every contract is an XSD 1.1 type.
There are four contract files:

| File | What it holds |
| --- | --- |
| `contracts/messages.xsd` | The provider's processors (`urn:corpo:*`), the lab's client and device platform, the browser inputs, and the data types the gateway hands the charts (the configuration, the token request, ...) |
| `contracts/lab-page.xsd` | The lab page and its engine (`urn:corpo:lab-page`): the commands the page posts to the Worker that runs the lab's world (request) and the events the engine posts back (event) |
| `verify/contracts/processors.xsd` | The verifier's probes and bindings (`urn:verify:*`) |
| `contracts/json.xsd` | The types both are written with; `verify/contracts/json.xsd` is the same file, so the verifier ships on its own |

They are checked with sxml in process (`@tinyactors/sxml`), through
`verify/contract.mjs`: `compileContracts(files)` compiles a set of files once
per process, `messageSchema(contracts, type, event)` selects a contract and
`validate(schema, value)` returns the violations, empty when the value is valid.

## A message as XML

A message is validated as the `fn:json-to-xml` form of its JSON (XPath and
XQuery Functions 3.1, section 17.5): the W3C's lossless XML for JSON, in the
namespace `http://www.w3.org/2005/xpath-functions` (prefix `j`). An object is
a `map` element, and each member is a child element named for its JSON type,
with the member's name in `@key`:

```json
{"type": "urn:corpo:crypto", "event": "random", "data": {"count": 2}}
```

```xml
<map xmlns="http://www.w3.org/2005/xpath-functions">
  <string key="type">urn:corpo:crypto</string>
  <string key="event">random</string>
  <map key="data">
    <number key="count">2</number>
  </map>
</map>
```

The six element names are `map`, `array`, `string`, `number`, `boolean` and
`null`. Array members have no `@key`. A number keeps the form it was written in.

## One schema, one type per message, selected by type and event

Each contract file is one schema. Each message is a named complex type, named
after the message (`crypto-random`), with its processor and event in the
type's annotation:

```xml
<xs:appinfo><c:message processor="urn:corpo:crypto" event="random"/></xs:appinfo>
```

A validator reads that table once and picks the type by the message's type
and event, then validates the message's XML against that type (sxml's
`validate(input, {type})`). A message whose type and event name no contract
is refused. The verifier's messages also say their `direction` (request,
reply, event).

The other choice was one schema per message. It would make each file small,
but 150 files compiled one by one, and the shared types included 150 times.
One schema per file keeps the related messages of a processor side by side,
compiles once, and lets any XSD 1.1 validator check a stored message: the
instance names its type with `xsi:type`, which works because the document
element `j:map` is declared with an abstract type every contract extends:

```xml
<map xmlns="http://www.w3.org/2005/xpath-functions"
     xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance" xsi:type="crypto-random">...</map>
```

```
.tools/sxml validate --schema=contracts/messages.xsd message.xml
```

Selection by type and event cannot be done by the schema itself: XSD 1.1's
conditional type assignment sees an element's attributes, not its children,
and `type` and `event` are child elements of the message's `map`.

Browser inputs are `{event, data}` (no processor) and carry
`<c:input event="..."/>`. Definitions, objects validated on their own (the
configuration a provider chart is spawned with, a token request), carry
`<c:definition/>` and are selected by name.

## Writing a message's type

A message type extends `j:message`, which holds what every message shares:
exactly the keys `type`, `event` and `data`, the first two strings, `data` an
object. The message's own type says what `type` and `event` are and what
`data` holds:

```xml
<xs:complexType name="crypto-random" id="crypto-random">
  <xs:annotation>
    <xs:appinfo><c:message processor="urn:corpo:crypto" event="random"/></xs:appinfo>
    <xs:documentation><h:p>Random values: count of them, each 32 bytes.</h:p></xs:documentation>
  </xs:annotation>
  <xs:complexContent>
    <xs:extension base="j:message">
      <xs:choice maxOccurs="unbounded">
        <xs:element name="string" type="j:string"/>
        <xs:element name="map">
          <xs:complexType>
            <xs:choice minOccurs="0" maxOccurs="unbounded">
              <xs:element name="number">
                <xs:alternative test="@key = 'count'" type="j:integer"/>
                <xs:alternative type="xs:error"/>
              </xs:element>
            </xs:choice>
            <xs:attribute name="key"/>
            <xs:assert test="*/@key = 'count'"/>
            <xs:assert test="every $value in j:number[@key = 'count'] satisfies $value >= 1 and $value &lt;= 8"/>
          </xs:complexType>
        </xs:element>
      </xs:choice>
      <xs:assert test="j:string[@key = 'type'] = 'urn:corpo:crypto' and j:string[@key = 'event'] = 'random'"/>
    </xs:extension>
  </xs:complexContent>
</xs:complexType>
```

An object (`data`, or any object inside it) is written in four parts, always
in this order.

**1. Which member has which JSON type: one element per JSON type, an
alternative per key.** The object's content is a `choice`, any number of
times, of the element names its members may have. Each element lists, with
`xs:alternative` (XSD 1.1's conditional type assignment), the keys that may
have that JSON type and the type each has. Keys that share a type share an
alternative: `test="@key = ('state', 'issuer')"`. The last alternative has no
test:

- `type="xs:error"` when the object has no other members: a key not listed,
  or a listed key with another JSON type, makes the message invalid. This is
  JSON Schema's `additionalProperties: false`.
- `type="j:string"` (or the free-form type of the element: `j:any-map`, ...)
  when other members are allowed. Then every element is in the choice, and the
  declared keys that must not have this JSON type get an alternative with
  `type="xs:error"` just before the last one.
- the type of the other members, when they are all of one kind (the object of
  HTTP headers: `j:string`).

A member that may be a string or null appears under both `string` and `null`.
An element name that no key may have is left out of the choice.

**2. `<xs:attribute name="key"/>`**, since an object inside another is a
member and has a key.

**3. Required keys, with an assertion.** One key: `*/@key = 'count'`. Several:
`every $key in ('keyRef', 'type', 'claims') satisfies */@key = $key`.

**4. The rest of the constraints, as assertions (XPath), one per member.**
Each one says what every value of that member satisfies, so it holds
vacuously when the member is absent:

| Constraint | Assertion |
| --- | --- |
| an enumeration | `every $value in j:string[@key = 'keyRef'] satisfies $value = ('corpo', 'self-issued', 'client')` |
| a constant | `every $value in j:string[@key = 'codePkce'] satisfies $value = 'required'` |
| a range | `every $value in j:number[@key = 'count'] satisfies $value >= 1 and $value <= 8` |
| a pattern | `every $value in j:string[@key = 'expires'] satisfies matches($value, '^[0-9]{4}-[0-9]{2}-[0-9]{2}$')` |
| an array's length | `every $value in j:array[@key = 'scopes'] satisfies count($value/*) >= 1` |
| unique items | `every $value in j:array[@key = 'scopes'] satisfies count(distinct-values($value/*)) = count($value/*)` |
| the items of an array | `every $value in j:array[@key = 'grant_types']/j:string satisfies $value = ('authorization_code', 'refresh_token')` |
| one member requires others | `if (j:boolean[@key = 'ok'] = true()) then every $key in ('issuer', 'subject', 'auth_time') satisfies */@key = $key else true()` |
| one of two keys at least | `*/@key = 'ok' or */@key = 'redirect_uri'` |
| exactly one of two keys | `count(*[@key = ('code', 'error')]) = 1` |

Write comparisons with `=`, `>=` and `<=` (general comparisons): they compare
the members' typed values. In an attribute, `<` is `&lt;`.

## The member types (`contracts/json.xsd`)

| Type | JSON |
| --- | --- |
| `j:string` | a string |
| `j:non-empty-string` | a string of at least one character |
| `j:number` | a number |
| `j:integer` | a number with no fractional part |
| `j:boolean` | `true` or `false` |
| `j:null` | `null` |
| `j:strings`, `j:non-empty-strings` | an array of strings (of non-empty strings) |
| `j:string-map` | an object whose members are all strings (headers, a form) |
| `j:any-map`, `j:any-array` | any object, any array: free-form JSON |

**A free-form object** (the claims of a JWT, a JWK, a JSON body) is
`j:any-map`: any members, of any JSON type, to any depth.

```xml
<xs:element name="map">
  <xs:alternative test="@key = 'claims'" type="j:any-map"/>
  <xs:alternative type="xs:error"/>
</xs:element>
```

A member that may be any JSON value is listed under all six elements, with
`j:any-map`, `j:any-array`, `j:string`, `j:number`, `j:boolean` and `j:null`.

An object or an array with members of its own is an anonymous type inside its
alternative, written in the same four parts. An array's items are a `choice`
of the element names they may have, without alternatives (items have no key).

## Documentation

Prose is XHTML (`h:p`) inside `xs:documentation`:

- what a whole file is for, in the schema's first `xs:annotation`;
- what a processor does (verifier), in an `xs:annotation` with its `c:processor`
  before its messages;
- what a message means, in its type's annotation, beside the `c:message`;
- what one member means, in its alternative:

```xml
<xs:alternative test="@key = 'credential'" type="j:string">
  <xs:annotation>
    <xs:documentation>The URL came from metadata a third party controls.</xs:documentation>
  </xs:annotation>
</xs:alternative>
```

A member with documentation gets an alternative of its own. Types and
annotations carry `id`s (the message's name, `data-types`,
`transport-preconditions`), so documents link to `contracts/messages.xsd#crypto-random`.

## Adding a message

1. Copy the type of a message of the same processor; name it
   `<processor>-<event>` with dots as hyphens, the same in `name` and `id`.
2. Set `processor` and `event` in its `c:message` and in its last assertion.
3. Write `data` in the four parts above.
4. Check it: `node compile-contracts.mjs` compiles both contract files (a
   schema error names its line), and the tests that
   exercise the processor validate its messages: `io-contract-compliance-test.mjs`
   for the provider's, `lab-*-test.mjs` for the lab platform's and the lab page's (under Node),
   `verify-*-test.mjs` for the verifier's.

There is no JSON Schema of the contracts. An assertion is XPath, and no
general translation of XPath to JSON Schema exists, so a projection could not
be exact; consumers outside this project read the XSD.
