declare default element namespace "https://www.tinyactors.dev/ns/tinyscript/cases";

(: A file of command-line cases (spec/cases.xsd) as JSON for the runner, mise/lib/tinyscript/cases.rb.
   The text of a <file> or an expected stream is passed as written; the runner trims it. :)

declare function local:parts($e as element()) as array(*) {
  array {
    for $n in $e/node()
    return typeswitch ($n)
      case text() return map { "text": string($n) }
      case element(repeat) return map {
        "repeat": map {
          "count": xs:integer($n/@count),
          "from": xs:integer(($n/@from, 0)[1]),
          "parts": local:parts($n)
        }
      }
      case element(i) return map {
        "index": map {
          "mod": if ($n/@mod) then xs:integer($n/@mod) else 0,
          "plus": xs:integer(($n/@plus, 0)[1])
        }
      }
      default return ()
  }
};

declare function local:attributes($e as element()) as map(*) {
  map:merge(for $a in $e/@* return map { local-name($a): string($a) })
};

declare function local:expectations($es as element()*) as array(*) {
  array {
    for $e in $es
    return map:merge((
      map { "kind": local-name($e), "text": string($e) },
      local:attributes($e),
      if ($e/self::one-of)
      then map { "groups": array { for $g in $e/expect return local:expectations($g/*) } }
      else ()
    ))
  }
};

array {
  for $c in /cases/case
  return map:merge((
    map {
      "id": string($c/@id),
      "file": document-uri(/),
      "description": normalize-space($c/description),
      "steps": array {
        for $s in $c/(file | append | files | command | same)
        return map:merge((
          map { "kind": local-name($s) },
          local:attributes($s),
          if ($s/self::file or $s/self::append or $s/self::files) then map { "parts": local:parts($s) } else (),
          if ($s/self::command)
          then (map {
            "argv": array {
              if ($s/@args) then tokenize(normalize-space($s/@args), " ") else $s/arg/string()
            },
            "expect": local:expectations($s/(* except (arg, stdin)))
          }, if ($s/stdin) then map { "stdin": string($s/stdin) } else ())
          else ()
        ))
      }
    },
    if ($c/@fails) then map { "fails": string($c/@fails) } else ()
  ))
}
