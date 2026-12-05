(: The parts of the host protocol's implementation the specification can describe, written from
   spec/host-protocol-v2.xml: the frame kinds, their validators' rules, the built-in methods, the
   status values and the state transitions. $target names the output:
     engine  src/host-protocol.inc, included by src/wire.c
     states  protocol/host-protocol-states.inc, the transition table the C engine adapter checks
     js      protocol/generated.mjs, the same tables for the harness and the host adapter
   mise run protocol-generate writes all three; make test fails when a checked-in one is stale. :)
declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/host-protocol";
declare namespace output = "http://www.w3.org/2010/xslt-xquery-serialization";
declare option output:method "text";
declare variable $target external := "engine";

declare variable $spec := /host-protocol;
declare variable $frames := $spec/frames/frame;
declare variable $width := max($frames/xs:integer(@arity));
declare variable $calls := distinct-values($spec/states/transitions/transition/@call);
declare variable $cases := ("none", distinct-values($spec/states/transitions/transition/@case));

declare function local:constant($name as xs:string) as xs:string {
  upper-case(replace(replace($name, "^ta_tinyscript_", ""), "[^A-Za-z0-9]+", "_"))
};

declare function local:status($name as xs:string) as xs:string {
  "TA_TINYSCRIPT_" || $name
};

declare function local:field-rule($field as element(field)) as xs:string {
  let $least := if ($field/@cbor = "unsigned") then ($field/@equals, $field/@min, 0)[1]
                else if ($field/@non-empty = "true") then 1 else 0
  return "{TA_WIRE_CBOR_" || upper-case($field/@cbor) || ", " || $least || "}"
};

declare function local:js-string($value as xs:string?) as xs:string {
  if (empty($value)) then "null"
  else '"' || replace(replace($value, "\\", "\\\\"), '"', '\\"') || '"'
};

declare function local:engine() as xs:string {
  string-join((
    "/* Generated from spec/host-protocol-v2.xml by spec/host-protocol-generate.xq (mise run",
    "   protocol-generate); do not edit. The frame kinds, each frame's validation rules, the built-in",
    "   methods and the status values of the host protocol's version " || $spec/@version || ". */",
    "",
    "enum { TA_HOST_PROTOCOL_NEWEST = " || $spec/frames/versioning/@newest || " };",
    "",
    "/* Slot 0 of every frame. */",
    "enum ta_wire_kind {",
    for $f in $frames return "    TA_WIRE_" || local:constant($f/@id) || " = " || $f/@tag || ",",
    "    TA_WIRE_KINDS = " || (max($frames/xs:integer(@tag)) + 1),
    "};",
    "",
    "enum ta_wire_cbor { TA_WIRE_CBOR_UNSIGNED, TA_WIRE_CBOR_TEXT, TA_WIRE_CBOR_ARRAY, TA_WIRE_CBOR_ANY };",
    "enum ta_wire_direction { TA_WIRE_ENGINE_TO_HOST, TA_WIRE_HOST_TO_ENGINE };",
    "enum { TA_WIRE_FIELDS = " || $width || " };",
    "",
    "/* A field's CBOR item and its least value: an unsigned's (slot 0's is the kind itself), or 1 for",
    "   a text that must not be empty. */",
    "typedef struct { uint8_t cbor; uint8_t least; } ta_wire_field_rule;",
    "typedef struct { uint8_t arity, direction; ta_wire_field_rule fields[TA_WIRE_FIELDS]; } ta_wire_frame_rule;",
    "",
    "static const ta_wire_frame_rule ta_wire_frame_rules[TA_WIRE_KINDS] = {",
    for $f in $frames
    return "    [TA_WIRE_" || local:constant($f/@id) || "] = {" || $f/@arity || ", TA_WIRE_" ||
      local:constant($f/@direction) || ", {" || string-join(for $field in $f/field return local:field-rule($field), ", ") || "}},",
    "};",
    "",
    "/* The built-in methods: the frame each is sent in, its argument count, and whether a thrown",
    "   reply answers it. */",
    "enum ta_wire_method {",
    for $m in $spec/methods/method[@wire] return "    TA_WIRE_METHOD_" || local:constant($m/@wire) || ",",
    "    TA_WIRE_METHODS",
    "};",
    "typedef struct { const char *name; uint8_t kind, arguments_min, arguments_max; bool thrown_reply; } ta_wire_method_rule;",
    "static const ta_wire_method_rule ta_wire_method_rules[TA_WIRE_METHODS] = {",
    for $m in $spec/methods/method[@wire]
    return "    [TA_WIRE_METHOD_" || local:constant($m/@wire) || "] = {""" || $m/@wire || """, TA_WIRE_" ||
      local:constant($m/@frame) || ", " || $m/@arguments-min || ", " || $m/@arguments-max || ", " || $m/@thrown-reply || "},",
    "};",
    "",
    "/* The public header's statuses have the values the protocol gives them. */",
    for $s in $spec/states/status
    return "_Static_assert(" || $s/@c-name || " == " || $s/@value || ", """ || $s/@c-name || " is " || $s/@value || """);",
    ""
  ), "&#10;")
};

declare function local:states() as xs:string {
  string-join((
    "/* Generated from spec/host-protocol-v2.xml by spec/host-protocol-generate.xq (mise run",
    "   protocol-generate); do not edit. The host protocol's state transitions: from a status, a call",
    "   that returns a status leaves the invocation in another; a reply's case says which reply it was. */",
    "",
    "enum ta_protocol_call {",
    for $c in $calls return "    TA_PROTOCOL_CALL_" || local:constant($c) || ",",
    "    TA_PROTOCOL_CALLS",
    "};",
    "enum ta_protocol_case {",
    for $c in $cases return "    TA_PROTOCOL_CASE_" || local:constant($c) || ",",
    "    TA_PROTOCOL_CASES",
    "};",
    "typedef struct { uint8_t from, call, returns, to, reply; } ta_protocol_transition;",
    "static const ta_protocol_transition ta_protocol_transitions[] = {",
    for $t in $spec/states/transitions/transition
    return "    {" || string-join((local:status($t/@from), "TA_PROTOCOL_CALL_" || local:constant($t/@call),
      local:status($t/@returns), local:status($t/@to), "TA_PROTOCOL_CASE_" || local:constant(($t/@case, "none")[1])), ", ") || "},",
    "};",
    ""
  ), "&#10;")
};

declare function local:js() as xs:string {
  string-join((
    "// Generated from spec/host-protocol-v2.xml by spec/host-protocol-generate.xq (mise run",
    "// protocol-generate); do not edit. The host protocol's frames, built-in methods, statuses and",
    "// state transitions, for the harness and the host adapter.",
    "",
    "export const NEWEST = " || $spec/frames/versioning/@newest || ";",
    "",
    "export const KIND = Object.freeze({",
    for $f in $frames return "  " || local:constant($f/@id) || ": " || $f/@tag || ",",
    "});",
    "",
    "export const frames = Object.freeze([",
    for $f in $frames
    return "  { id: " || local:js-string($f/@id) || ", kind: " || $f/@tag || ", arity: " || $f/@arity ||
      ", direction: " || local:js-string($f/@direction) || ", syntax: " || local:js-string($f/syntax) ||
      ", example: " || local:js-string($f/@example) || ", fields: [" ||
      string-join(for $field in $f/field
        return "{ name: " || local:js-string($field/@name) || ", cbor: " || local:js-string($field/@cbor) ||
          ", least: " || (if ($field/@cbor = "unsigned") then ($field/@equals, $field/@min, 0)[1]
                          else if ($field/@non-empty = "true") then 1 else 0) || " }", ", ") || "] },",
    "]);",
    "",
    "export const methods = Object.freeze([",
    for $m in $spec/methods/method
    return "  { name: " || local:js-string($m/@name) || ", wire: " || local:js-string($m/@wire) ||
      ", kind: " || $frames[@id = $m/@frame]/@tag || ", argumentsMin: " || ($m/@arguments-min, "null")[1] ||
      ", argumentsMax: " || ($m/@arguments-max, "null")[1] || ", thrownReply: " || $m/@thrown-reply || " },",
    "]);",
    "",
    "export const STATUS = Object.freeze({",
    for $s in $spec/states/status return "  " || $s/@name || ": " || $s/@value || ",",
    "});",
    "",
    "export const transitions = Object.freeze([",
    for $t in $spec/states/transitions/transition
    return "  { from: " || local:js-string($t/@from) || ", call: " || local:js-string($t/@call) ||
      ", returns: " || local:js-string($t/@returns) || ", to: " || local:js-string($t/@to) ||
      ", case: " || local:js-string(($t/@case, "none")[1]) || " },",
    "]);",
    ""
  ), "&#10;")
};

if ($target = "engine") then local:engine()
else if ($target = "states") then local:states()
else if ($target = "js") then local:js()
else error(xs:QName("local:target"), "unknown target: " || $target)
