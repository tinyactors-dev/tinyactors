(: The grammar's symbols and fields as C enums, and the tables that map each
   grammar's own ids onto them (d-tree-input, d-generate-first).

   tinyparse numbers a tree's node kinds and fields by its grammar's interned
   names, one namespace per grammar: JavaScript's ids are not TypeScript's.
   tools/generate-parser.c writes each grammar's names (--names: an id and the
   name's bytes in hexadecimal per line) and node types (--node-types, the
   JSON tinyparse emits). This query writes, with part=header, one enum of
   symbols and one of fields over both grammars, each constant spelled as the
   grammar spells the name, so a symbol both grammars have is one constant;
   and, with part=tables, for each grammar the tables from its ids to the
   enums and from the field enum back to its ids. A symbol the compiler names
   that a grammar change renames or removes is then a compile error.

   A field is a key of a node type's "fields". A symbol is any other interned
   name a tree can report: an identifier-like name as it is, and a name made
   only of punctuation (an anonymous token such as "(") as TOKEN_ and a word
   per character. Interned names that are neither (a literal inside a token,
   such as "0x" or a line break) get no constant. Two names that would make
   one constant stop the build. :)
declare option output:method "text";

declare variable $javascript-names external;
declare variable $javascript-types external;
declare variable $typescript-names external;
declare variable $typescript-types external;
declare variable $part external;

declare variable $words := map {
  '(': 'LEFT_PARENTHESIS', ')': 'RIGHT_PARENTHESIS', '[': 'LEFT_BRACKET', ']': 'RIGHT_BRACKET',
  '{': 'LEFT_BRACE', '}': 'RIGHT_BRACE', ',': 'COMMA', ';': 'SEMICOLON', ':': 'COLON', '.': 'DOT',
  '=': 'EQUALS', '+': 'PLUS', '-': 'MINUS', '*': 'ASTERISK', '/': 'SLASH', '%': 'PERCENT',
  '!': 'EXCLAMATION', '~': 'TILDE', '?': 'QUESTION', '&amp;': 'AMPERSAND', '|': 'BAR', '^': 'CARET',
  '&lt;': 'LESS', '&gt;': 'GREATER', '@': 'AT', '#': 'HASH', '$': 'DOLLAR', '`': 'BACKTICK',
  '"': 'QUOTATION', "'": 'APOSTROPHE', '\': 'BACKSLASH'
};

declare function local:hex($digit as xs:string) as xs:integer {
  string-length(substring-before('0123456789abcdef', $digit))
};

(: A name's text, or the empty sequence for bytes that are not printable ASCII. :)
declare function local:text($hex as xs:string) as xs:string? {
  let $bytes := for $at in 1 to string-length($hex) idiv 2
    return local:hex(substring($hex, 2 * $at - 1, 1)) * 16 + local:hex(substring($hex, 2 * $at, 1))
  return if (every $byte in $bytes satisfies $byte gt 32 and $byte lt 127)
    then codepoints-to-string($bytes) else ()
};

(: A grammar's names in id order: map { 'id': ..., 'name': ... }. :)
declare function local:names($path as xs:string) as map(*)* {
  for $line in unparsed-text-lines($path)
  let $fields := tokenize($line, ' ')
  return map { 'id': xs:integer($fields[1]), 'name': local:text($fields[2]) }
};

declare function local:fields($path as xs:string) as xs:string* {
  json-doc($path)?* ! map:keys(?fields)
};

(: The constant's spelling after its prefix, or nothing for a name with none. :)
declare function local:spelling($name as xs:string) as xs:string? {
  if (matches($name, '^[A-Za-z_][A-Za-z0-9_]*$')) then $name
  else if (every $character in string-to-codepoints($name) ! codepoints-to-string(.)
           satisfies map:contains($words, $character))
    then 'TOKEN_' || string-join(string-to-codepoints($name) ! $words(codepoints-to-string(.)), '_')
  else ()
};

declare variable $grammars := (
  map { 'name': 'javascript', 'names': local:names($javascript-names), 'fields': local:fields($javascript-types) },
  map { 'name': 'typescript', 'names': local:names($typescript-names), 'fields': local:fields($typescript-types) }
);

declare variable $fields := sort(distinct-values($grammars ! ?fields));
declare variable $types := distinct-values(
  for $path in ($javascript-types, $typescript-types) return json-doc($path)?*?type);
declare variable $symbols := sort(distinct-values(
  for $name in $grammars ! ?names ! ?name
  where exists(local:spelling($name)) and not($name = $fields and not($name = $types))
  return $name));

declare variable $symbol-constants := $symbols ! ('TA_GRAMMAR_' || local:spelling(.));
declare variable $field-constants := $fields ! ('TA_GRAMMAR_FIELD_' || .);

declare function local:check() as empty-sequence() {
  let $all := ('TA_GRAMMAR_NO_SYMBOL', 'TA_GRAMMAR_SYMBOL_COUNT', 'TA_GRAMMAR_NO_FIELD', 'TA_GRAMMAR_FIELD_COUNT',
               $symbol-constants, $field-constants)
  let $twice := distinct-values($all[index-of($all, .)[2]])
  let $untyped := $types[not(. = $grammars ! ?names ! ?name)]
  return (
    if (exists($twice)) then error(xs:QName('local:twice'), 'two grammar names make ' || string-join($twice, ', ')) else (),
    if (exists($untyped)) then error(xs:QName('local:unknown'), 'node types not interned: ' || string-join($untyped, ', ')) else ()
  )
};

declare function local:enumerators($constants as xs:string*) as xs:string* {
  for $constant at $position in $constants return '    ' || $constant || ' = ' || $position || ','
};

declare function local:header() as xs:string* {
  '/* Generated by tools/grammar-symbols.xq from the grammars; do not edit. */',
  '#ifndef TA_GRAMMAR_SYMBOLS_H', '#define TA_GRAMMAR_SYMBOLS_H', '#include &lt;stdint.h&gt;', '',
  '/* A node kind of JavaScript''s or TypeScript''s syntax tree. */',
  'typedef enum {', '    TA_GRAMMAR_NO_SYMBOL = 0,', local:enumerators($symbol-constants),
  '    TA_GRAMMAR_SYMBOL_COUNT = ' || count($symbols) + 1, '} ta_grammar_symbol;', '',
  '/* A field: the role a child holds in its parent. */',
  'typedef enum {', '    TA_GRAMMAR_NO_FIELD = 0,', local:enumerators($field-constants),
  '    TA_GRAMMAR_FIELD_COUNT = ' || count($fields) + 1, '} ta_grammar_field;', '',
  '/* One grammar''s ids, which its trees report, against the enums. */',
  'typedef struct {',
  '    const uint16_t *symbols;   /* id -> ta_grammar_symbol, TA_GRAMMAR_NO_SYMBOL for none */',
  '    const uint8_t *fields;     /* id -> ta_grammar_field, TA_GRAMMAR_NO_FIELD for none */',
  '    uint32_t count;            /* ids the two tables cover */',
  '    const uint32_t *field_ids; /* ta_grammar_field -> id, UINT32_MAX where the grammar has none */',
  '} ta_grammar_table;', '',
  '#endif'
};

declare function local:tables() as xs:string* {
  '/* Generated by tools/grammar-symbols.xq from the grammars; do not edit. */',
  for $grammar in $grammars
  let $prefix := 'ta_' || $grammar?name
  let $names := $grammar?names
  return (
    '',
    'static const uint16_t ' || $prefix || '_symbols[' || count($names) || '] = {',
    for $entry in $names[exists(?name)]
    let $index := index-of($symbols, $entry?name)
    where exists($index) and not($entry?name = $grammar?fields and not($entry?name = $types))
    return '    [' || $entry?id || '] = ' || $symbol-constants[$index] || ',',
    '};',
    'static const uint8_t ' || $prefix || '_fields[' || count($names) || '] = {',
    for $entry in $names[exists(?name)]
    let $index := index-of($fields, $entry?name)
    where exists($index) and $entry?name = $grammar?fields
    return '    [' || $entry?id || '] = ' || $field-constants[$index] || ',',
    '};',
    'static const uint32_t ' || $prefix || '_field_ids[TA_GRAMMAR_FIELD_COUNT] = {',
    '    [TA_GRAMMAR_NO_FIELD] = UINT32_MAX,',
    for $field at $position in $fields
    let $entry := $names[?name = $field]
    return '    [' || $field-constants[$position] || '] = ' ||
      (if (exists($entry) and $field = $grammar?fields) then $entry?id else 'UINT32_MAX') || ',',
    '};',
    'static const ta_grammar_table ' || $prefix || '_grammar = {',
    '    ' || $prefix || '_symbols, ' || $prefix || '_fields, ' || count($names) || ', ' || $prefix || '_field_ids',
    '};'
  )
};

local:check(),
string-join(if ($part = 'header') then local:header() else local:tables(), '&#10;') || '&#10;'
