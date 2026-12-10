(: Audit Tinyscript's spec/tinyscript.xml and spec/host-protocol-v2.xml against
   the pinned tc39/ecma262 spec/ecma262/spec.html.
   Run via: mise run spec:ecma262 :)

declare variable $spec_html external := "spec/ecma262/spec.html";
declare variable $tinyscript_xml external := "spec/tinyscript.xml";
declare variable $host_protocol_xml external := "spec/host-protocol-v2.xml";
declare variable $spec := parse-html(file:read-text($spec_html));

(: Built-ins of Stage 3 proposals Tinyscript implements before the pinned spec.html has them, with
   the headings of their proposal's spec.emu; a clause of spec.html of the same name wins. :)
declare variable $proposal-builtins := (
  <emu-clause id="https://tc39.es/proposal-await-dictionary/#sec-promise.allkeyed"><h1>Promise.allKeyed ( _promises_ )</h1></emu-clause>,
  <emu-clause id="https://tc39.es/proposal-await-dictionary/#sec-promise.allsettledkeyed"><h1>Promise.allSettledKeyed ( _promises_ )</h1></emu-clause>
);

(: A constructor's "length", which its "Properties of the X Constructor" clause states
   ('has a "length" property whose value is 1𝔽'), not its own heading's parameters. :)
declare function local:constructor-length($name as xs:string) as xs:integer? {
  let $properties := $spec//*:emu-clause[normalize-space(string(*:h1[1])) = "Properties of the " || $name || " Constructor"][1]
  let $stated := $properties/*:ul/*:li[matches(string(.), 'has a \*"length"\* property whose value is \*[0-9]+\*')][1]
  return
    if ($stated) then xs:integer(replace(string($stated), '^.*whose value is \*([0-9]+)\*.*$', "$1", "s")) else ()
};

declare function local:spec-length($clause as element()) as xs:integer? {
  let $h1 := normalize-space(string($clause/*:h1[1]))
  let $body := normalize-space(string-join($clause/*:p ! string(.), " "))
  (: Explicit override in prose, e.g. 'The "length" property of the ... function is 1𝔽.' :)
  let $override := analyze-string($body, 'The \*"length"\* property of [^.]* is \*([0-9]+)\*𝔽?')//*:group[string(@nr) = "1"][1]
  let $head := normalize-space(replace($h1, "\s*\(.*$", ""))
  let $constructor := if (matches($head, "^[A-Z][A-Za-z0-9]*$")) then local:constructor-length($head) else ()
  return
    if ($override) then xs:integer(string($override))
    else if (exists($constructor)) then $constructor
    else
      let $m := analyze-string($h1, "\(([^)]*)\)")
      let $params := string($m//*:group[string(@nr) = "1"][1])
      let $trimmed := normalize-space($params)
      return
        if (not(contains($h1, "("))) then ()
        else if ($trimmed = "") then 0
        else
          let $before-opt := replace($trimmed, "\[.*$", "")
          let $before-rest := replace($before-opt, "\.\.\..*$", "")
          let $parts := tokenize($before-rest, ",") ! normalize-space(.)
          let $req := $parts[. != ""]
          return count($req)
};

(: A built-in's heading as native-methods/method/@member names it: X.prototype.m and X.m as X.m,
   %XPrototype%.m (%GeneratorPrototype%.next) as X.m, a symbol-keyed method
   (%AsyncIteratorPrototype% [ %Symbol.asyncIterator% ]) as X.@@asyncIterator, and a constructor
   (GeneratorFunction) as X.X. :)
declare function local:member-key($h1 as xs:string) as xs:string? {
  let $head := normalize-space(replace($h1, "\s*\(.*$", ""))
  let $head := replace($head, "^%([A-Za-z]+)Prototype%", "$1.prototype")
  let $head := replace($head, "\s*\[\s*%Symbol\.([A-Za-z]+)%\s*\]$", ".@@$1")
  return
    if (starts-with($head, "get ") or starts-with($head, "set ")) then ()
    else if (contains($head, ".prototype.")) then replace($head, "\.prototype\.", ".")
    else if (starts-with($head, "%TypedArray%.")) then replace($head, "^%TypedArray%\.", "TypedArray.")
    else if (contains($head, ".")) then $head
    else if (matches($head, "^[A-Z][A-Za-z0-9]*$")) then $head || "." || $head
    else ()
};

let $ts := doc($tinyscript_xml)
let $hp := doc($host_protocol_xml)

let $clauses := $spec//*:emu-clause
let $algs := $spec//*:emu-alg

(: 1. Host-Defined and Implementation-Defined AOs :)
let $host-aos := $clauses[@type = ("host-defined abstract operation", "implementation-defined abstract operation")]
let $hp-methods := $hp//*:methods/*:method/@name ! string(.)
let $decisions := $ts//decision/@id ! string(.)

let $host-report :=
  for $c in $host-aos
  let $h1 := normalize-space(string($c/*:h1[1]))
  let $name := normalize-space(replace($h1, "\s*\(.*$", ""))
  let $id := string($c/@id)
  let $type := if ($c/@type = "host-defined abstract operation") then "host" else "impl"
  let $pat := "(^|[^A-Za-z0-9_])" || $name || "\("
  let $callers := count($algs[matches(string(.), $pat)])
  let $mapping :=
    if ($name = "HostLoadImportedModule") then "protocol: source.read (src/discovery.c) + legacy ta_tinyscript_resolve_source (src/imports.c)"
    else if ($name = "HostEnqueueTimeoutJob") then "protocol: timer.set / timer.cancel"
    else if ($name = "HostEnqueueGenericJob") then "protocol: atomics.waitAsync (src/atomics-host.c, d-shared-memory)"
    else if ($name = "HostEnqueuePromiseJob") then "in-engine: ta_tinyscript_run_jobs (d-jobs-between-events)"
    else if ($name = "HostGrowSharedArrayBuffer") then "executor: ta_tinyscript_shared_memory (d-shared-memory)"
    else if ($name = "HostGetSupportedImportAttributes") then "in-engine: type=json|text|bytes (src/imports.c)"
    else if ($name = ("GetNamedTimeZoneOffsetNanoseconds", "GetNamedTimeZoneEpochNanoseconds", "SystemTimeZoneIdentifier", "AvailableNamedTimeZoneIdentifiers")) then "realm/protocol: ta_tinyscript_time_zone + intl.timeZone (d-date-policy)"
    else if ($name = "LocalizedListSeparator") then "protocol: intl.localeData (default en)"
    else if ($name = "HostGetImportMetaProperties") then "in-engine: import.meta.url at compile time (src/lower-tree-module.c)"
    else if ($name = "HostEnsureCanCompileStrings") then "protocol: compiler.allow, opt-in host_hooks TA_TINYSCRIPT_HOOK_COMPILE_STRINGS (src/linked.c); default allow (spec/ecma262/host-hooks.md)"
    else if ($name = "HostPromiseRejectionTracker") then "protocol: promise.rejection, opt-in host_hooks TA_TINYSCRIPT_HOOK_PROMISE_REJECTION (src/promise.c); default no-op (spec/ecma262/host-hooks.md)"
    else if ($name = "HostEnqueueFinalizationRegistryCleanupJob") then "in-engine no-op (intentional, src/builtin-collection.c)"
    else "in-engine default/no-op"
  return "  [" || $type || "] " || $name || " (" || $id || ", callers=" || $callers || ") -> " || $mapping

(: 2. Built-in .length and @spec cross-check (both <method> and <intrinsic-object>) :)
let $clauses-by-id := map:merge(
  for $c in $clauses[@id]
  return map:entry(lower-case(string($c/@id)), $c),
  map { "duplicates": "use-first" }
)

let $spec-builtins := map:merge(
  for $c in ($clauses[@type = "built-in function"], $proposal-builtins)
  let $h1 := normalize-space(string($c/*:h1[1]))
  let $key := local:member-key($h1)
  let $len := local:spec-length($c)
  where exists($key) and exists($len)
  return map:entry($key, map { "length": $len, "id": string($c/@id), "h1": $h1 }),
  map { "duplicates": "use-first" }
)

let $ts-methods := $ts/tinyscript/native-methods/method[@member and @function-length]
let $checked-methods :=
  for $m in $ts-methods
  let $member := string($m/@member)
  let $ts-len := xs:integer($m/@function-length)
  let $entry := $spec-builtins($member)
  where exists($entry)
  return map {
    "member": $member,
    "name": string($m/@name),
    "ts": $ts-len,
    "spec": $entry("length"),
    "id": $entry("id"),
    "match": $ts-len = $entry("length")
  }
let $method-mismatches := $checked-methods[not(.("match"))]
let $unchecked-methods := $ts-methods[not(string(@member) = $checked-methods ! .("member"))]

let $ts-intrinsics := $ts/tinyscript/native-methods/intrinsic-object[starts-with(string(@spec), "https://tc39.es/ecma262/#")]
let $checked-intrinsics :=
  for $io in $ts-intrinsics
  let $raw-frag := substring-after(string($io/@spec), "#")
  let $id := replace(replace($raw-frag, "%25", "%"), "%20", " ")
  let $clause := $clauses-by-id(lower-case($id))
  let $spec-len := if ($clause and $clause/@type = "built-in function" and string($io/@function-name) != "") then local:spec-length($clause) else ()
  let $ts-len := if ($io/@length) then xs:integer($io/@length) else ()
  return map {
    "name": string($io/@name),
    "id": $id,
    "found": exists($clause),
    "ts_len": $ts-len,
    "spec_len": $spec-len,
    "len_checked": exists($ts-len) and exists($spec-len),
    "len_match": exists($ts-len) and exists($spec-len) and $ts-len = $spec-len
  }
let $missing-ids := $checked-intrinsics[not(.("found"))]
let $io-len-checked := $checked-intrinsics[.("len_checked")]
let $io-len-mismatches := $io-len-checked[not(.("len_match"))]

(: 3. Well-known symbols check :)
let $spec-wks :=
  for $tr in $spec//*:emu-table[@id = "table-well-known-symbols"]//*:tbody/*:tr
  let $sym := normalize-space(string($tr/*:td[1]))
  where starts-with($sym, "%Symbol.")
  return replace(replace($sym, "^%Symbol\.", ""), "%$", "")
let $ts-wks := $ts/tinyscript/well-known-symbols/*/@name ! string(.)
let $missing-wks := $spec-wks[not(. = $ts-wks)]

return string-join((
  "=== ECMA-262 Spec Audit (spec/ecma262/spec.html vs spec/tinyscript.xml) ===",
  "Clauses: " || count($clauses) || " | Algorithms: " || count($algs) || " | Tables: " || count($spec//*:emu-table),
  "Abstract Operations: " || count($clauses[@type = "abstract operation"]) ||
    " | Built-ins: " || count($clauses[@type = "built-in function"]) ||
    " | Host/Impl AOs: " || count($host-aos),
  "Tinyscript native-abi: " || count($ts/tinyscript/native-abi/*) ||
    " (restartable=" || count($ts/tinyscript/native-abi/*[@restartable = "true"]) || ")" ||
    " | IR drivers: " || count($ts//driver),
  "",
  "--- 1. Host-Defined and Implementation-Defined AOs (" || count($host-aos) || ") ---",
  $host-report,
  "",
  "--- 2. Built-in @spec and function.length Audit ---",
  "native-methods <method>: checked " || count($checked-methods) || " / " || count($ts-methods) ||
    " -> " || count($checked-methods[.("match")]) || " match, " || count($method-mismatches) || " mismatch(es)" ||
    (let $ahead := $checked-methods[starts-with(.("id"), "https://")]
     return if (empty($ahead)) then "" else
       " (" || string-join($ahead ! .("member"), ", ") || " against their Stage 3 proposal, not yet in spec.html)"),
  (for $mm in $method-mismatches
   return "  MISMATCH method " || $mm("member") || " (" || $mm("name") || "): tinyscript=" || $mm("ts") ||
          " vs spec=" || $mm("spec") || " (" || $mm("id") || ")"),
  (for $m in $unchecked-methods
   return "  UNCHECKED method " || $m/@member || " (" || $m/@name || "): no built-in function clause in spec.html"),
  "native-methods <intrinsic-object> (ecma262 @spec): " || count($ts-intrinsics) ||
    " total -> " || count($checked-intrinsics[.("found")]) || " valid @id, " || count($missing-ids) || " missing @id",
  (for $mi in $missing-ids
   return "  BROKEN @spec " || $mi("name") || " -> #" || $mi("id")),
  "native-methods <intrinsic-object> @length: checked " || count($io-len-checked) ||
    " -> " || count($io-len-checked[.("len_match")]) || " match, " || count($io-len-mismatches) || " mismatch(es)",
  (for $mm in $io-len-mismatches
   return "  MISMATCH intrinsic " || $mm("name") || " (#" || $mm("id") || "): tinyscript=" || $mm("ts_len") ||
          " vs spec=" || $mm("spec_len")),
  "",
  "--- 3. Well-Known Symbols ---",
  "spec.html: " || count($spec-wks) || " | tinyscript.xml: " || count($ts-wks) ||
    " | missing: " || (if (empty($missing-wks)) then "none" else string-join($missing-wks, ", "))
), "&#10;") || "&#10;"
