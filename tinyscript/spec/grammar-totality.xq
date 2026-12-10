(: Build-time grammar totality check for Tinyscript (P5).
   Verifies that every symbol in build/javascript-names.txt and
   build/typescript-names.txt is explicitly accounted for:
     - lowered in one of src/lower-tree*.c's ta_tree_*_rows[] tables,
     - explicitly rejected with a named TA_TINYSCRIPT_UNSUPPORTED diagnostic,
     - consumed inside a TA_TREE_OPAQUE parent (never visited by the walker),
     - root or trivia skipped by the walker, or
     - a hidden/aliased grammar rule, lookahead predicate, or lexer-internal token.

   Fails with an XQuery error if a grammar update introduces an unaccounted
   reachable symbol, if a lowering row duplicates or references an unknown
   symbol, or if any explicit exception becomes stale. :)
declare option output:method "text";

declare variable $javascript-names as xs:string external := 'build/dev/javascript-names.txt';
declare variable $javascript-types as xs:string external := 'build/dev/javascript-node-types.json';
declare variable $typescript-names as xs:string external := 'build/dev/typescript-names.txt';
declare variable $typescript-types as xs:string external := 'build/dev/typescript-node-types.json';
declare variable $src as xs:string external := 'src';

declare variable $words := map {
  '(': 'LEFT_PARENTHESIS', ')': 'RIGHT_PARENTHESIS', '[': 'LEFT_BRACKET', ']': 'RIGHT_BRACKET',
  '{': 'LEFT_BRACE', '}': 'RIGHT_BRACE', ',': 'COMMA', ';': 'SEMICOLON', ':': 'COLON', '.': 'DOT',
  '=': 'EQUALS', '+': 'PLUS', '-': 'MINUS', '*': 'ASTERISK', '/': 'SLASH', '%': 'PERCENT',
  '!': 'EXCLAMATION', '~': 'TILDE', '?': 'QUESTION', '&amp;': 'AMPERSAND', '|': 'BAR', '^': 'CARET',
  '&lt;': 'LESS', '&gt;': 'GREATER', '@': 'AT', '#': 'HASH', '$': 'DOLLAR', '`': 'BACKTICK',
  '"': 'QUOTATION', "'": 'APOSTROPHE', '\': 'BACKSLASH'
};

(: Root and trivia symbols handled outside ta_tree_*_rows[] (module entry,
   export wrapper, and scanner/resolve trivia skips). :)
declare variable $root-and-trivia := (
  'program', 'kw_export', 'hash_bang', 'html_comment_close'
);

(: Hidden/aliased grammar rules in tinyparse's JS/TS grammars: these are
   declared inside (hidden ...) or rewritten via (alias ...) and never
   materialize as concrete nodes of that kind in syntax trees. :)
declare variable $hidden-or-aliased-rules := (
  'argument', 'call_head', 'declaration', 'expression', 'member_property',
  'member_tail', 'new_constructor', 'new_member_chain', 'postfix_expression',
  'postfix_operator', 'primary_expression', 'statement', 'unary_expression',
  'using_declarator'
);

(: Zero-width lookahead predicates and lex-goal trigger tokens in grammar.scm:
   used only during parsing/lexing and never materialized as tree nodes. :)
declare variable $lookahead-and-lex-tokens := (
  'chain_stop', 'line_break_next', 'same_line_next', 'slash',
  'update_operator_next', 'using_of_next'
);

(: Lowering handlers whose sole purpose is rejecting a construct with a named
   TA_TINYSCRIPT_UNSUPPORTED diagnostic. :)
declare variable $explicit-rejection-handlers := (
  'ta_tree_jsx_unsupported'
);

declare function local:hex($digit as xs:string) as xs:integer {
  string-length(substring-before('0123456789abcdef', $digit))
};

declare function local:text($hex as xs:string) as xs:string? {
  let $bytes := for $at in 1 to string-length($hex) idiv 2
    return local:hex(substring($hex, 2 * $at - 1, 1)) * 16 + local:hex(substring($hex, 2 * $at, 1))
  return if (every $byte in $bytes satisfies $byte gt 32 and $byte lt 127)
    then codepoints-to-string($bytes) else ()
};

declare function local:spelling($name as xs:string) as xs:string? {
  if (matches($name, '^[A-Za-z_][A-Za-z0-9_]*$')) then $name
  else if (every $character in string-to-codepoints($name) ! codepoints-to-string(.)
           satisfies map:contains($words, $character))
    then 'TOKEN_' || string-join(string-to-codepoints($name) ! $words(codepoints-to-string(.)), '_')
  else ()
};

declare function local:names($path as xs:string) as xs:string* {
  for $line in unparsed-text-lines($path)
  let $parts := tokenize($line, ' ')
  return local:text($parts[2])
};

declare function local:fields($path as xs:string) as xs:string* {
  json-doc($path)?* ! map:keys(?fields)
};

declare function local:reach($visited as xs:string*, $frontier as xs:string*,
                             $edges as map(xs:string, xs:string*),
                             $opaque as xs:string*) as xs:string* {
  if (empty($frontier)) then $visited
  else
    let $next := distinct-values(
      for $n in $frontier
      where not($n = $opaque)
      return $edges($n)[not(. = $visited)]
    )
    return local:reach(($visited, $next), $next, $edges, $opaque)
};

let $js-names := local:names($javascript-names)
let $ts-names := local:names($typescript-names)
let $nodes := (json-doc($javascript-types)?*, json-doc($typescript-types)?*)
let $all-types := distinct-values($nodes ! string(?type))
let $named-types := distinct-values($nodes[?named = true()] ! string(?type))
let $fields := distinct-values((local:fields($javascript-types), local:fields($typescript-types)))

let $symbols := sort(distinct-values(
  for $name in ($js-names, $ts-names)
  where exists(local:spelling($name)) and not($name = $fields and not($name = $all-types))
  return $name))
let $symbol-spellings := $symbols ! local:spelling(.)

let $row-files := (
  $src || '/lower-tree.c',
  $src || '/lower-tree-expression.c',
  $src || '/lower-tree-statement.c',
  $src || '/lower-tree-pattern.c',
  $src || '/lower-tree-function.c',
  $src || '/lower-tree-class.c',
  $src || '/lower-tree-enum.c',
  $src || '/lower-tree-module.c'
)

let $rows :=
  for $f in $row-files
  let $ast := tree-sitter:parse(file:read-text($f), 'c')
  for $decl in $ast//init_declarator[ends-with(normalize-space(string((.//identifier)[1])), '_rows')]
  for $row in $decl/initializer_list/initializer_list
  let $ids := $row//identifier ! normalize-space(string(.))
  where starts-with($ids[1], 'TA_GRAMMAR_')
  return map {
    'file': $f,
    'sym': substring-after($ids[1], 'TA_GRAMMAR_'),
    'cov': $ids[2],
    'enter': $ids[3],
    'leave': $ids[4]
  }

let $row-syms := $rows ! ?sym
let $conflicting-rows := distinct-values(
  for $r in $rows
  let $sym := $r?sym
  group by $sym
  let $sigs := distinct-values($r ! (?cov || ':' || ?enter || ':' || ?leave))
  where count($sigs) gt 1
  return $sym || ' (' || string-join($sigs, ' vs ') || ')'
)
let $unknown-rows := distinct-values($row-syms[not(. = $symbol-spellings)])

let $rejected-syms := distinct-values(
  $rows[?enter = $explicit-rejection-handlers or ?leave = $explicit-rejection-handlers] ! ?sym
)
let $opaque-syms := distinct-values($rows[?cov = 'TA_TREE_OPAQUE'] ! ?sym)
let $lowered-syms := distinct-values($row-syms[not(. = $rejected-syms)])

let $edge-map := map:merge(
  for $n in $nodes
  let $t := string($n?type)
  let $kids := distinct-values((
    $n?children?types?* ! string(?type),
    for $k in map:keys($n?fields) return $n?fields($k)?types?* ! string(?type),
    $n?subtypes?* ! string(?type)
  ))
  group by $t
  return map:entry($t, distinct-values($kids))
)
let $opaque-names := distinct-values($symbols[local:spelling(.) = $opaque-syms])
let $reachable := local:reach(('program'), ('program'), $edge-map, $opaque-names)

let $allowed-unlisted := ($root-and-trivia, $hidden-or-aliased-rules, $lookahead-and-lex-tokens)
let $stale-allowed := $allowed-unlisted[not(. = $symbols)]

let $unaccounted-reachable := sort(distinct-values(
  for $r in $reachable
  let $sp := local:spelling($r)
  where exists($sp)
    and not($sp = $row-syms)
    and not($r = $allowed-unlisted)
  return $r
))

(: Partition all $symbols so every single grammar symbol has an explicit classification. :)
let $c-lowered := $symbols[local:spelling(.) = $lowered-syms]
let $c-rejected := $symbols[local:spelling(.) = $rejected-syms]
let $c-trivia := $symbols[. = $root-and-trivia and not(local:spelling(.) = $row-syms)]
let $c-hidden := $symbols[. = ($hidden-or-aliased-rules, $lookahead-and-lex-tokens) and not(local:spelling(.) = $row-syms)]
let $c-consumed-opaque := $symbols[
  not(local:spelling(.) = $row-syms)
  and not(. = $allowed-unlisted)
  and . = $named-types
  and not(. = $reachable)
]
let $c-lexer-only := $symbols[
  not(local:spelling(.) = $row-syms)
  and not(. = $allowed-unlisted)
  and not(. = $named-types)
  and not(. = $reachable)
]
let $classified-count := count($c-lowered) + count($c-rejected) + count($c-trivia) +
                         count($c-hidden) + count($c-consumed-opaque) + count($c-lexer-only)
let $unclassified := $symbols[not(. = ($c-lowered, $c-rejected, $c-trivia, $c-hidden, $c-consumed-opaque, $c-lexer-only))]

return (
  if (exists($conflicting-rows))
    then error(xs:QName('local:conflict'), 'conflicting lowering rows: ' || string-join($conflicting-rows, ', '))
    else (),
  if (exists($unknown-rows))
    then error(xs:QName('local:unknown'), 'lowering rows reference unknown grammar symbols: ' || string-join($unknown-rows, ', '))
    else (),
  if (exists($stale-allowed))
    then error(xs:QName('local:stale'), 'stale grammar-totality exception(s): ' || string-join($stale-allowed, ', '))
    else (),
  if (exists($unaccounted-reachable))
    then error(xs:QName('local:unaccounted'), 'reachable grammar symbol(s) missing lowering row: ' || string-join($unaccounted-reachable, ', '))
    else (),
  if (exists($unclassified) or $classified-count ne count($symbols))
    then error(xs:QName('local:unclassified'), 'unclassified grammar symbol(s): ' || string-join($unclassified, ', '))
    else (),
  'Grammar totality valid: ' || count($symbols) || ' symbols (' ||
  count($c-lowered) || ' lowered, ' ||
  count($c-rejected) || ' explicitly rejected, ' ||
  count($c-consumed-opaque) || ' consumed by opaque parents, ' ||
  count($c-trivia) || ' root/trivia, ' ||
  count($c-hidden) || ' hidden/lookahead, ' ||
  count($c-lexer-only) || ' lexer/literal tokens)&#10;'
)
