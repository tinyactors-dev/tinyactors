(: Cluster test262/expected-failures.txt by ECMA-262 clause ID (esid),
   resolved against spec/ecma262/spec.html.
   Run via: mise run spec:clauses :)

declare variable $spec_html external := "spec/ecma262/spec.html";
declare variable $entries_tsv external;
declare variable $top external := 40;

let $spec := parse-html(file:read-text($spec_html))
let $clauses-by-id := map:merge(
  for $c in $spec//*:emu-clause[@id]
  return map:entry(lower-case(string($c/@id)), map {
    "id": string($c/@id),
    "type": string($c/@type),
    "h1": normalize-space(string($c/*:h1[1]))
  }),
  map { "duplicates": "use-first" }
)

let $rows :=
  for $line in tokenize(file:read-text($entries_tsv), "&#10;")
  where normalize-space($line) != ""
  let $parts := tokenize($line, "&#9;")
  let $raw-esid := normalize-space($parts[1])
  let $path := normalize-space($parts[2])
  let $key :=
    if ($raw-esid != "") then $raw-esid
    else
      let $segs := tokenize($path, "/")
      return "(no-esid) " || string-join($segs[position() <= 2], "/")
  return map { "key": $key, "esid": $raw-esid, "path": $path }

let $total := count($rows)
let $with-esid := count($rows[.("esid") != ""])
let $resolved := count($rows[.("esid") != "" and exists($clauses-by-id(lower-case(.("esid"))))])

let $clusters :=
  for $r in $rows
  group by $k := $r("key")
  let $cnt := count($r)
  let $info := $clauses-by-id(lower-case($k))
  let $tag := if (exists($info)) then (if ($info("type") != "") then $info("type") else "clause") else if (starts-with($k, "(no-esid)")) then "path-fallback" else "legacy-or-intl402"
  let $title := if (exists($info)) then replace($info("h1"), "\s*\(.*$", "") else $k
  let $sample := ($r ! .("path"))[1]
  order by $cnt descending, $k ascending
  return map { "count": $cnt, "key": $k, "tag": $tag, "title": $title, "sample": $sample }

let $shown := $clusters[position() <= xs:integer($top)]

return string-join((
  "=== test262 Expected Failures by ECMA-262 Clause (esid) ===",
  "Total failures: " || $total || " | with esid: " || $with-esid ||
    " (" || (if ($total > 0) then round($with-esid * 1000 div $total) div 10 else 0) || "%)" ||
    " | matched in spec.html: " || $resolved || " | distinct clusters: " || count($clusters),
  "",
  "Top " || count($shown) || " clusters:",
  (for $c in $shown
   return "  " || $c("count") || "  [" || $c("tag") || "] " || $c("key") ||
          (if ($c("title") != $c("key")) then " — " || $c("title") else "") ||
          "  (e.g. " || $c("sample") || ")")
), "&#10;") || "&#10;"
