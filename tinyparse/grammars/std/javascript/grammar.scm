; grammar.scm — std.javascript, a competent core JavaScript grammar.
;
; Ported (the LANGUAGE, not the code) from the build-time reference under
; tools/tinyparse/reference/tree-sitter-javascript/. Node names follow
; tree-sitter where reasonable (program, expression_statement, binary_expression,
; call_expression, member_expression, arrow_function, ...).
;
; Two hard problems tree-sitter solves with a hand-written C scanner and a GLR
; conflict table, this grammar solves inside the grammar with primitives the
; engine already ships:
;
;   * regex-versus-division — the byte `/` opens a regex literal at the start of
;     an expression but divides after a value. A lexical goal (`expr`) redirects
;     a `slash` trigger token to a `regex` literal where a primary is expected;
;     elsewhere `/` is the division operator.
;
;   * automatic semicolon insertion — a statement terminator is OPTIONAL. Where
;     the source omits the `;`, the optional terminator simply does not match and
;     the statement still completes, so newline-terminated statements parse
;     without a host scanner.
;
; Expression precedence is a ladder of ordered choices, lowest precedence at the
; top (the pattern the `jit` example uses): sequence > assignment > ternary >
; nullish/logical-or > logical-and > bitwise > equality > relational > shift >
; additive > multiplicative > exponent > unary > update > postfix (call / member
; / subscript) > primary.

(tinyparse version: "0.1")

(module std.javascript)

(grammar javascript
  start: program

  ; ------------------------------------------------------------------ trivia
  ; Whitespace (ECMAScript 12.2) and line terminators (12.3): TAB, VT, FF, LF, CR
  ; and space, U+FEFF, every Zs space separator (U+00A0, U+1680, U+2000-U+200A,
  ; U+202F, U+205F, U+3000), and the line terminators U+2028 / U+2029. The lexer
  ; is byte-oriented, so each Unicode one is spelt as its UTF-8 bytes. The same
  ; byte runs end an identifier and a keyword (below): they are the only non-ASCII
  ; characters that may follow a name outside a string, a comment or a template.
  (token Space
    (repeat (choice (regex "[ \\x09-\\x0D]")
                    (regex "\\xC2\\xA0")                         ; U+00A0
                    (regex "\\xE1\\x9A\\x80")                    ; U+1680
                    (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") ; U+2000-200A, U+2028, U+2029, U+202F
                    (regex "\\xE2\\x81\\x9F")                    ; U+205F
                    (regex "\\xE3\\x80\\x80")                    ; U+3000
                    (regex "\\xEF\\xBB\\xBF"))                   ; U+FEFF
            min: 1))
  ; A line comment, a hash-bang line and the HTML-like comments run to a line
  ; terminator: LF, CR, U+2028 or U+2029.
  (token line_comment
    (seq "//" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))))
  ; A run of stars is taken whole before the character after it is looked at, so
  ; the star that closes the comment is never consumed as part of a `*x` pair:
  ; `/*\n**/` ends at its `**/`.
  (token block_comment
    (seq "/*"
         (repeat (choice (not "*" any)
                         (seq (repeat "*" min: 1) (not "/" any))))
         (repeat "*")
         "/"))
  (token hash_bang (seq "#!" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))))

  ; HTML-style open comment `<!--`, a web-legacy part of the grammar: it opens a
  ; comment that runs to the end of the line, treated as trivia like a `//`
  ; comment. The close form `-->` is NOT trivia -- it would clash with `a-- > b`
  ; -- so it is a statement (html_comment_close) reached only where a statement
  ; is expected, never mid-expression.
  (token html_comment
    (seq "<!--" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))))
  (token html_comment_close
    (seq "-->" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))))

  ; Whitespace attaches on sight (the default, `attach: trailing'): it binds nowhere
  ; anyone queries, so holding it would be pure cost. The three comment kinds attach
  ; `leading': a comment is held and re-emitted at the next sibling boundary, so a
  ; doc comment lands ahead of what it documents (a sibling in the parent) instead of
  ; being swept into the node that is closing (docs/reference/grammar.md, "Extras").
  ; std.typescript and std.tsx inherit this through (extends std.javascript).
  (extras
    (trivia Space)
    (trivia line_comment  attach: leading)
    (trivia block_comment attach: leading)
    (trivia html_comment  attach: leading))

  ; ------------------------------------------------------------------ literals
  ; An identifier (12.7) starts with an ASCII letter, `_`, `$`, a `\u` escape
  ; (`a` or `\u{62}`), or a byte of a non-ASCII character that is not a
  ; space; its later characters may also be ASCII digits. Every non-ASCII
  ; character other than a space is admitted: telling ID_Start and ID_Continue
  ; apart needs Unicode's tables, which a byte lexer does not hold, so a program
  ; that must refuse a name such as `a×b` checks the leaf (as it decodes the
  ; escapes). A token cannot reference another token, so the classes are spelt
  ; out at each use. The reserved words are not identifiers; the contextual ones
  ; (`of`, `as`, `get`, `async`, `let`, `yield`, ...) are.
  (token identifier
    (reserved
      (seq (choice (regex "[A-Za-z_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]")
                   (seq "\\u{" (repeat (regex "[0-9a-fA-F]") min: 1) "}")
                   (seq "\\u" (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")
                              (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")))
           (repeat (choice (regex "[A-Za-z0-9_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]")
                           (seq "\\u{" (repeat (regex "[0-9a-fA-F]") min: 1) "}")
                           (seq "\\u" (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")
                                      (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")))))
      "break" "case" "catch" "class" "const" "continue" "debugger" "default"
      "delete" "do" "else" "enum" "export" "extends" "false" "finally" "for"
      "function" "if" "import" "in" "instanceof" "new" "null" "return" "super"
      "switch" "this" "throw" "try" "typeof" "var" "void" "while" "with"
      "true"))

  ; A property / member name: the same spelling as identifier but NOT reserved,
  ; because `obj.class`, `{ for: 1 }`, and `export { x as default }` are all
  ; legal -- a reserved word is a fine property or member name. Used wherever the
  ; grammar names a member, property key, or import/export name.
  (token identifier_name
    (seq (choice (regex "[A-Za-z_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]")
                 (seq "\\u{" (repeat (regex "[0-9a-fA-F]") min: 1) "}")
                 (seq "\\u" (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")
                            (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")))
         (repeat (choice (regex "[A-Za-z0-9_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]")
                         (seq "\\u{" (repeat (regex "[0-9a-fA-F]") min: 1) "}")
                         (seq "\\u" (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")
                                    (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]"))))))

  (token private_property_identifier
    (seq "#" (choice (regex "[A-Za-z_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]")
                 (seq "\\u{" (repeat (regex "[0-9a-fA-F]") min: 1) "}")
                 (seq "\\u" (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")
                            (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")))
         (repeat (choice (regex "[A-Za-z0-9_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]")
                         (seq "\\u{" (repeat (regex "[0-9a-fA-F]") min: 1) "}")
                         (seq "\\u" (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]")
                                    (regex "[0-9a-fA-F]") (regex "[0-9a-fA-F]"))))))

  ; Number. Built from combinators: the regex subset has no grouping/alternation,
  ; so each numeric shape is its own (seq ...). Order matters inside choice — the
  ; longer/more-specific forms (hex/bin/oct, then bigint `n`, then float) come
  ; before the bare decimal so a prefix is not mistaken for a plain integer.
  ; Numeric literals (ECMA-262 12.9.3): a separator `_` stands only between
  ; two digits, so 1__0, 1_, 0_1 and 1._5 end the literal before it. A legacy
  ; octal or leading-zero decimal (07, 08, 08.5), sloppy code's, takes no
  ; separator and no bigint suffix; strict code refuses it later.
  (token number
    (choice
      ; hex / binary / octal, optional bigint suffix
      (seq (choice "0x" "0X") (regex "[0-9a-fA-F]") (repeat (seq (optional "_") (regex "[0-9a-fA-F]"))) (optional "n"))
      (seq (choice "0b" "0B") (regex "[01]")        (repeat (seq (optional "_") (regex "[01]")))        (optional "n"))
      (seq (choice "0o" "0O") (regex "[0-7]")       (repeat (seq (optional "_") (regex "[0-7]")))       (optional "n"))
      ; .5  .5e6
      (seq "." (regex "[0-9]") (repeat (seq (optional "_") (regex "[0-9]")))
           (optional (seq (regex "[eE]") (optional (regex "[+-]")) (regex "[0-9]") (repeat (seq (optional "_") (regex "[0-9]"))))))
      ; 07 08 08.5: a leading zero and more digits, no separator
      (seq "0" (regex "[0-9]") (repeat (regex "[0-9]"))
           (optional (seq "." (repeat (regex "[0-9]"))))
           (optional (seq (regex "[eE]") (optional (regex "[+-]")) (regex "[0-9]") (repeat (regex "[0-9]")))))
      ; 0 123 123n 123.45 123.45e-6 123e6
      (seq (choice "0" (seq (regex "[1-9]") (repeat (seq (optional "_") (regex "[0-9]")))))
           (choice
             "n"
             (seq (optional (seq "." (optional (seq (regex "[0-9]") (repeat (seq (optional "_") (regex "[0-9]")))))))
                  (optional (seq (regex "[eE]") (optional (regex "[+-]")) (regex "[0-9]") (repeat (seq (optional "_") (regex "[0-9]"))))))))))

  ; Strings: double- and single-quoted, with backslash escapes (any escaped byte).
  (token string
    (choice
      (seq "\"" (repeat (choice (seq "\\" (choice "\r\n" any)) (regex "[^\"\\\\\\r\\n]"))) "\"")
      (seq "'"  (repeat (choice (seq "\\" (choice "\r\n" any)) (regex "[^'\\\\\\r\\n]"))) "'")))

  ; The ambiguous `/` trigger and the two tokens a goal redirects it to. `slash`
  ; is never emitted as a node: in the `expr` goal it becomes a `regex` literal,
  ; in the `div` goal it becomes the division operator `/`.
  (token slash "/")
  ; Adjacent signs form a single update operator even in operand position.
  (token unary_minus (not "--" "-"))
  (token unary_plus (not "++" "+"))
  (token regex
    (seq "/"
         (repeat
           (choice
             (seq "\\" (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))
             (seq "[" (repeat (choice
               (seq "\\" (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))
               (not (regex "\\xE2\\x80[\\xA8\\xA9]") (regex "[^\\]\\r\\n\\\\]")))) "]")
             (not (regex "\\xE2\\x80[\\xA8\\xA9]") (regex "[^/\\\\\\r\\n\\[]"))))
         "/"
         ; The flags are IdentifierPartChars (12.9.5): any of them, or an escape, which the
         ; compiler then refuses as an early error unless it is one of dgimsuvy.
         (repeat (choice (regex "[A-Za-z0-9_$]") (regex "[\\x80-\\xC1\\xC3-\\xE0\\xE4-\\xEE\\xF0-\\xFF]") (regex "\\xC2[\\x80-\\x9F\\xA1-\\xBF]") (regex "\\xE1[\\x80-\\x99\\x9B-\\xBF]") (regex "\\xE1\\x9A[\\x81-\\xBF]") (regex "\\xE2[\\x82-\\xBF]") (regex "\\xE2\\x80[\\x8B-\\xA7\\xAA-\\xAE\\xB0-\\xBF]") (regex "\\xE2\\x81[\\x80-\\x9E\\xA0-\\xBF]") (regex "\\xE3[\\x81-\\xBF]") (regex "\\xE3\\x80[\\x81-\\xBF]") (regex "\\xEF[\\x80-\\xBA\\xBC-\\xBF]") (regex "\\xEF\\xBB[\\x80-\\xBE]") (seq "\\" (regex "[A-Za-z0-9_${}]"))))))
  (token Div "/")

  (lex-goal expr slash: regex)
  (lex-goal div  slash: Div)

  ; Template strings. The chunk between holes is scanned by `template_chars`: any
  ; run of bytes that is not a backtick, a backslash, or a `${` opener. A hole is
  ; `${ expression }`; holes nest because the body is the same expression grammar
  ; (and a template inside a hole re-enters this rule).
  (token backtick "`")
  ; A run of template text: bytes that are not a backtick, a backslash, or a `$`,
  ; plus backslash escapes. A `$` is handled in the template_string rule (it
  ; either opens a `${` substitution or stands as a literal dollar), so it is not
  ; part of this run; that keeps the run from swallowing a closing backtick.
  (token template_chars
    (repeat (choice
              (seq "\\" any)
              (regex "[^`\\\\$]"))
            min: 1))
  (token dollar "$")

  ; ----------------------------------------------------------------------- JSX
  ; JSX text: a run of child text between tags. It stops at the bytes that open
  ; another JSX construct -- `<` (a tag), `{` (an expression hole), `}`, `>` --
  ; and at `&` (a character reference, scanned as its own node). Whitespace is
  ; significant text here, so the jsx child list runs under `extras: none` and
  ; jsx_text carries the spaces verbatim.
  (token jsx_text
    (repeat (regex "[^<>{}&]") min: 1))

  ; An HTML character reference: `&name;`, `&#123;`, or `&#xAF;`. Used both in JSX
  ; child text and inside JSX attribute strings.
  (token html_character_reference
    (seq "&"
         (choice
           (seq "#" (choice "x" "X") (repeat (regex "[0-9a-fA-F]") min: 1))
           (seq "#" (repeat (regex "[0-9]") min: 1))
           (repeat (regex "[A-Za-z]") min: 1))
         ";"))

  ; JSX string fragments: the text inside a `"`/`'` attribute value, up to the
  ; quote or an `&` (which starts a character reference). Unlike a normal JS
  ; string these may contain raw newlines and do not process backslash escapes.
  (token jsx_double_string_fragment (repeat (regex "[^\"&]") min: 1))
  (token jsx_single_string_fragment (repeat (regex "[^'&]") min: 1))

  ; A JSX element/attribute identifier may contain a hyphen (`data-i8n`), which a
  ; normal JS identifier cannot.
  (token jsx_identifier
    (seq (regex "[A-Za-z_$]") (repeat (regex "[A-Za-z0-9_$\\-]"))))

  ; Keywords. Each ends before the next identifier part (an ASCII letter or
  ; digit, `_`, `$`, a `\u` escape or a non-ASCII character that is not a
  ; space), so `returning`, `letters` and `constant` are single identifiers.
  (token kw_accessor (not (seq "accessor" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "accessor"))
  (token kw_as (not (seq "as" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "as"))
  (token kw_assert (not (seq "assert" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "assert"))
  (token kw_async (not (seq "async" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "async"))
  (token kw_await (not (seq "await" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "await"))
  (token kw_break (not (seq "break" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "break"))
  (token kw_case (not (seq "case" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "case"))
  (token kw_catch (not (seq "catch" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "catch"))
  (token kw_class (not (seq "class" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "class"))
  (token kw_const (not (seq "const" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "const"))
  (token kw_continue (not (seq "continue" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "continue"))
  (token kw_debugger (not (seq "debugger" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "debugger"))
  (token kw_default (not (seq "default" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "default"))
  (token kw_defer (not (seq "defer" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "defer"))
  (token kw_delete (not (seq "delete" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "delete"))
  (token kw_do (not (seq "do" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "do"))
  (token kw_else (not (seq "else" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "else"))
  (token kw_enum (not (seq "enum" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "enum"))
  (token kw_export (not (seq "export" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "export"))
  (token kw_extends (not (seq "extends" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "extends"))
  (token kw_false (not (seq "false" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "false"))
  (token kw_finally (not (seq "finally" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "finally"))
  (token kw_for (not (seq "for" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "for"))
  (token kw_from (not (seq "from" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "from"))
  (token kw_function (not (seq "function" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "function"))
  (token kw_get (not (seq "get" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "get"))
  (token kw_if (not (seq "if" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "if"))
  (token kw_import (not (seq "import" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "import"))
  (token kw_in (not (seq "in" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "in"))
  (token kw_instanceof (not (seq "instanceof" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "instanceof"))
  (token kw_let (not (seq "let" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "let"))
  (token kw_meta (not (seq "meta" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "meta"))
  (token kw_new (not (seq "new" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "new"))
  (token kw_null (not (seq "null" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "null"))
  (token kw_of (not (seq "of" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "of"))
  (token kw_return (not (seq "return" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "return"))
  (token kw_set (not (seq "set" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "set"))
  (token kw_source (not (seq "source" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "source"))
  (token kw_static (not (seq "static" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "static"))
  (token kw_super (not (seq "super" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "super"))
  (token kw_switch (not (seq "switch" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "switch"))
  (token kw_target (not (seq "target" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "target"))
  (token kw_this (not (seq "this" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "this"))
  (token kw_throw (not (seq "throw" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "throw"))
  (token kw_true (not (seq "true" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "true"))
  (token kw_try (not (seq "try" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "try"))
  (token kw_typeof (not (seq "typeof" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "typeof"))
  (token kw_undefined (not (seq "undefined" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "undefined"))
  (token kw_using (not (seq "using" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "using"))
  (token kw_var (not (seq "var" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "var"))
  (token kw_void (not (seq "void" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "void"))
  (token kw_while (not (seq "while" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "while"))
  (token kw_with (not (seq "with" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "with"))
  (token kw_yield (not (seq "yield" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "yield"))
  ; =================================================================== program
  ; The context flag `await` is ECMA-262's [Await] parameter: set, `await` is a
  ; unary operator (prefixed_unary_expression); clear, it is an identifier, so
  ; `await/r/g` divides. An async function, method or arrow sets it around its
  ; parameters and body, any other function and method clears it, any other
  ; arrow inherits it in its parameters and clears it in its body, and a class
  ; static block sets it. The top level leaves it as the
  ; host started the parse: clear for a Script, whose top level is [~Await];
  ; a host parsing a Module, whose top level is [+Await], sets it first
  ; (tinyparse_parser_set_flag, `tinyparse run --flag await`).
  (rule program
    (seq (optional hash_bang) (repeat statement) EOF))

  ; A statement terminator: `;`, or nothing where automatic semicolon insertion
  ; (12.10) puts one. Every use is written `(not same_line_next semi)`, so it
  ; matches nothing only when the next token is on a later line, is `}`, or the
  ; input ends.
  (rule semi (optional ";"))

  ; Guards for `not`, never matched as terminals. A `not` whose operand names a
  ; rule or token tries its guard before the extras are consumed, so the guards
  ; see the bytes right after the previous token: spaces and block comments that
  ; hold no line terminator, then the next token. A line comment, or a block
  ; comment that holds a line terminator, counts as a line break (12.3).
  ;   same_line_next: the next token is on this line and is not `;` or `}`, so
  ;     no semicolon can be inserted before it.
  ;   line_break_next: a line terminator comes before the next token, the
  ;     [no LineTerminator here] of `return`, `throw`, `break`, `continue`,
  ;     `yield`, `async`, `await using`, `using`, postfix `++` and `--`, and
  ;     `=>`.
  ;   update_operator_next: the next token is `++` or `--`, which the `+` and
  ;     `-` of an additive expression must not take half of (`x`, line break,
  ;     `++y` is `x; ++y`).
  ;   using_of_next: the next tokens are `using` and `of`, the [lookahead ≠
  ;     using of] of a for-of head's declaration (14.7.5).
  (token same_line_next (seq (repeat (choice (regex "[ \\x09\\x0B\\x0C]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "/*" (repeat (not (choice "*/" "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]")) any)) "*/"))) (not (choice "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]") "//" "/*" "<!--" ";" "}"))))
  (token line_break_next (seq (repeat (choice (regex "[ \\x09\\x0B\\x0C]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "/*" (repeat (not (choice "*/" "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]")) any)) "*/"))) (choice "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]") "//" "/*" "<!--")))
  (token update_operator_next (seq (repeat (choice (regex "[ \\x09-\\x0D]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "//" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))) (seq "/*" (repeat (choice (not "*" any) (seq "*" (not "/" any)))) "*/"))) (choice "++" "--")))
  (token using_of_next (seq (repeat (choice (regex "[ \\x09-\\x0D]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "//" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))) (seq "/*" (repeat (choice (not "*" any) (seq "*" (not "/" any)))) "*/")))
                            "using"
                            (repeat (choice (regex "[ \\x09-\\x0D]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "//" (repeat (not (choice (regex "[\\r\\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))) (seq "/*" (repeat (choice (not "*" any) (seq "*" (not "/" any)))) "*/")))
                            (not (seq "of" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "of")))

  ; A postfix operator: a rule, so that a `not` guards it.
  (hidden (rule postfix_operator (choice "++" "--")))

  ; =============================================================== statements
  (hidden
    (rule statement
      (choice
        empty_statement
        html_comment_statement
        import_statement
        export_statement
        declaration
        statement_block
        if_statement
        switch_statement
        for_statement
        while_statement
        do_statement
        try_statement
        with_statement
        break_statement
        continue_statement
        return_statement
        throw_statement
        debugger_statement
        labeled_statement
        expression_statement))
  )

  (rule empty_statement (field semi: ";"))

  ; An HTML close comment `-->` standing as a statement. It is reported under the
  ; alias html_comment so the node name matches the web-legacy comment form.
  (rule html_comment_statement (alias html_comment: html_comment_close))

  (rule statement_block
    (seq (field open: "{") (repeat statement) (field close: "}")))

  ; A leading `{` is a block; `class`, `function`, `let`/`const`/`var` start
  ; declarations; everything else is an expression statement. Ordered choice in
  ; `statement` resolves which (declarations and blocks come before the
  ; expression_statement fallback).

  (hidden
    (rule declaration
      (choice
        function_declaration
        class_declaration
        lexical_declaration
        variable_declaration))
  )

  ; `using` and `await using` declarations (explicit resource management):
  ; `await` [no LineTerminator here] `using` [no LineTerminator here] a list of
  ; names, each with an initializer, never a destructuring pattern. Where these
  ; do not hold, `using` is an identifier: `using[0] = x`, `using = 1`.
  (rule using_declarator
    (seq (field name: identifier) "=" (field value: assignment_expression)))

  (rule lexical_declaration
    (choice
      (seq kw_await (not line_break_next kw_using)
           (not line_break_next
                (seq (alias variable_declarator: using_declarator)
                     (repeat (seq "," (alias variable_declarator: using_declarator)))))
           (not same_line_next semi))
      (seq (field kind: kw_using)
           (not line_break_next
                (seq (alias variable_declarator: using_declarator)
                     (repeat (seq "," (alias variable_declarator: using_declarator)))))
           (not same_line_next semi))
      (seq (field kind: (choice kw_let kw_const))
           variable_declarator
           (repeat (seq "," variable_declarator))
           (not same_line_next semi))))

  (rule variable_declaration
    (seq (field kind: kw_var)
         variable_declarator
         (repeat (seq "," variable_declarator))
         (not same_line_next semi)))

  (rule variable_declarator
    (seq (field name: binding_target)
         (optional (seq "=" (field value: assignment_expression)))))

  ; A binding target: a name or a destructuring pattern.
  (rule binding_target
    (choice identifier array_pattern object_pattern))

  (rule array_pattern
    (seq "[" (optional pattern_element) (repeat (seq "," (optional pattern_element))) "]"))

  (rule object_pattern
    (seq "{" (optional (seq pattern_property (repeat (seq "," (optional pattern_property))))) "}"))

  (rule pattern_element
    (choice
      rest_pattern
      (seq binding_target (optional (seq "=" (field value: assignment_expression))))))

  (rule pattern_property
    (choice
      rest_pattern
      (seq (field key: property_key) ":" (field value: pattern_element))
      (seq (field shorthand: identifier) (optional (seq "=" (field value: assignment_expression))))))

  (rule rest_pattern (seq "..." binding_target))

  (rule expression_statement
    (seq expression_sequence (not same_line_next semi)))

  (rule if_statement
    (seq kw_if (field condition: parenthesized_expression)
         (field consequence: statement)
         (optional else_clause)))

  (rule else_clause (seq kw_else (field alternative: statement)))

  (rule switch_statement
    (seq kw_switch (field value: parenthesized_expression) (field body: switch_body)))

  (rule switch_body
    (seq "{" (repeat (choice switch_case switch_default)) "}"))

  (rule switch_case
    (seq kw_case (field value: expression_sequence) ":" (repeat statement)))

  (rule switch_default
    (seq kw_default ":" (repeat statement)))

  ; for ( init ; cond ; incr ) body   and   for ( decl in/of expr ) body
  (rule for_statement
    (seq kw_for
         (optional kw_await)
         "("
         (choice for_in_of for_classic)
         (field body: statement)))

  (rule for_classic
    (seq
      (choice
        lexical_declaration_noterm
        variable_declaration_noterm
        (seq (optional expression_sequence) ";"))
      (optional expression_sequence) ";"
      (optional expression_sequence)
      ")"))

  ; for ( [kind] target in/of expr ) — the head of a for-in / for-of loop. The
  ; declaration kind may be `let`/`const`/`var`, or a `using`/`await using`
  ; binding (the explicit-resource-management forms). An optional `= init` on the
  ; left covers the quirky `for (var x = y in z)`.
  (rule for_in_of
    (seq
      (choice
        ; A declared binding: `for (let x in …)`. The kind is tried with its
        ; binding_target as one unit, so a bare `for (let in {})` -- where `let`
        ; is itself the loop variable, not a kind -- falls through to the
        ; kind-less form below instead of committing to `kind: let`. The optional
        ; `= init` after a declared binding covers `for (var foo = bar in baz)`;
        ; the initializer must not itself read the `in`, so it is a no-`in`
        ; expression. `for (using of of x)` is no declaration (14.7.5): it
        ; iterates `of[x]`, `of(x)` or `of` into the name `using`, the kind-less
        ; form below; `for (await using of of x)` is one.
        (seq (field kind: (choice (seq kw_await kw_using) (not using_of_next kw_using) kw_let kw_const kw_var))
             (field left: binding_target)
             (optional (seq "=" (field init: expression_no_in))))
        ; A kind-less left: an assignment target such as `x.y`, `x[i]`, or a bare
        ; name, OR a destructuring pattern, OR a parenthesized name. member_or_call
        ; is tried before the bare binding_target so `x[i]`/`x.y` are consumed
        ; whole rather than stopping after `x`; parenthesized_expression covers
        ; `for ((a) in b)`.
        (field left: (choice array_pattern object_pattern member_or_call parenthesized_expression)))
      (field operator: (choice kw_in kw_of))
      (field right: expression_sequence)
      ")"))

  ; A no-`in` expression: the ternary ladder entered below relational, so the
  ; `in` relational operator is unavailable. Used for the initializer of a
  ; for-in binding, where a trailing `in` belongs to the loop header, not the
  ; initializer (`for (var foo = bar in baz)`).
  (rule expression_no_in (field value: shift_expression))

  ; for-classic declarations consume their own `;`, so they are written without
  ; the trailing semi the statement-level forms carry.
  (rule lexical_declaration_noterm
    (choice
      (seq kw_await (not line_break_next kw_using)
           (not line_break_next
                (seq (alias variable_declarator: using_declarator)
                     (repeat (seq "," (alias variable_declarator: using_declarator)))))
           ";")
      (seq (field kind: kw_using)
           (not line_break_next
                (seq (alias variable_declarator: using_declarator)
                     (repeat (seq "," (alias variable_declarator: using_declarator)))))
           ";")
      (seq (field kind: (choice kw_let kw_const))
           variable_declarator (repeat (seq "," variable_declarator)) ";")))
  (rule variable_declaration_noterm
    (seq (field kind: kw_var)
         variable_declarator (repeat (seq "," variable_declarator)) ";"))

  (rule while_statement
    (seq kw_while (field condition: parenthesized_expression) (field body: statement)))

  ; After a do-while a `;` is inserted on the same line too (12.10.1).
  (rule do_statement
    (seq kw_do (field body: statement) kw_while
         (field condition: parenthesized_expression) semi))

  (rule try_statement
    (seq kw_try (field body: statement_block)
         (optional catch_clause)
         (optional finally_clause)))

  (rule catch_clause
    (seq kw_catch
         (optional (seq "(" (field parameter: binding_target) ")"))
         (field body: statement_block)))

  (rule finally_clause (seq kw_finally (field body: statement_block)))

  (rule with_statement
    (seq kw_with (field object: parenthesized_expression) (field body: statement)))

  (rule break_statement    (seq kw_break    (optional (not line_break_next (field label: identifier))) (not same_line_next semi)))
  (rule continue_statement (seq kw_continue (optional (not line_break_next (field label: identifier))) (not same_line_next semi)))
  (rule return_statement   (seq kw_return   (optional (not line_break_next expression_sequence)) (not same_line_next semi)))
  (rule throw_statement    (seq kw_throw    (not line_break_next expression_sequence) (not same_line_next semi)))
  (rule debugger_statement (seq kw_debugger (not same_line_next semi)))

  ; A labeled statement: NAME : statement. Ordered after the keyword statements
  ; in `statement`, but it must not swallow them, so the label is a plain
  ; identifier followed by a colon.
  (rule labeled_statement
    (seq (field label: identifier) ":" (field body: statement)))

  ; --------------------------------------------------------------- import/export
  ; The `import` statement. A trailing import-attributes clause -- `with { type:
  ; "json" }` (or the older `assert { ... }`) -- is optional after the source.
  ; The import phases (the import-defer and source-phase-imports proposals):
  ; `import defer * as ns from "m"` and `import source s from "m"`. Each is tried
  ; before the plain clause, which takes `import defer from "m"` and
  ; `import source from "m"` (a default import of that name) when the phase form
  ; finds no namespace or no `from` after its name.
  (rule import_statement
    (seq kw_import
         (choice
           (seq (field phase: kw_defer) namespace_import kw_from (field source: string))
           (seq (field phase: kw_source) identifier kw_from (field source: string))
           (seq import_clause kw_from (field source: string))
           (field source: string))
         (optional import_attributes)
         (not same_line_next semi)))

  (rule import_attributes
    (seq (choice kw_with kw_assert)
         "{" (optional (seq pair (repeat (seq "," (optional pair))))) "}"))

  (rule import_clause
    (choice
      namespace_import
      named_imports
      (seq identifier (optional (seq "," (choice namespace_import named_imports))))))

  (rule namespace_import (seq "*" kw_as identifier_name))

  (rule named_imports
    (seq "{" (optional (seq import_specifier (repeat (seq "," (optional import_specifier))))) "}"))

  (rule import_specifier
    (seq (field name: import_name) (optional (seq kw_as (field alias: identifier_name)))))

  (rule import_name (choice identifier_name string))

  ; Decorators may precede an `export class`, so the statement accepts a leading
  ; run of decorators before the `export` keyword.
  ; LEFT-FACTORED (W14-1): the `export` keyword is parsed once and the four forms
  ; branch on what follows, instead of each alternative re-matching `export` after
  ; the previous one failed. The distinguishing second token (`*`, `{`/specifier,
  ; `default`, or a declaration lead) selects the branch.
  ; `export default` before `function`, `async function` or `class` exports a
  ; declaration, named or not, which ends at its closing brace: no semicolon
  ; follows it (`export default class {} if (x) ...`). An anonymous one keeps
  ; the expression's node. A re-export may carry import attributes (`with {}`).
  (rule export_statement
    (seq (repeat decorator)
      kw_export
      (choice
        (seq "*" (optional (seq kw_as import_name)) kw_from (field source: string) (optional import_attributes) (not same_line_next semi))
        (seq export_clause (optional (seq kw_from (field source: string) (optional import_attributes))) (not same_line_next semi))
        (seq kw_default (choice declaration function_expression class_expression (seq expression (not same_line_next semi))))
        declaration)))

  (rule export_clause
    (seq "{" (optional (seq export_specifier (repeat (seq "," (optional export_specifier))))) "}"))

  (rule export_specifier
    (seq (field name: import_name) (optional (seq kw_as (field alias: import_name)))))

  ; =============================================================== functions
  ; An async function reads its parameters and body with `await` set, any other
  ; with it clear.
  (rule function_declaration
    (choice
      (seq kw_async (not line_break_next kw_function) (optional "*")
           (field name: identifier)
           (with await: (seq (field parameters: formal_parameters) (field body: statement_block))))
      (seq kw_function (optional "*")
           (field name: identifier)
           (without await: (seq (field parameters: formal_parameters) (field body: statement_block))))))

  (rule function_expression
    (choice
      (seq kw_async (not line_break_next kw_function) (optional "*")
           (optional (field name: identifier))
           (with await: (seq (field parameters: formal_parameters) (field body: statement_block))))
      (seq kw_function (optional "*")
           (optional (field name: identifier))
           (without await: (seq (field parameters: formal_parameters) (field body: statement_block))))))

  (rule formal_parameters
    (seq "(" (optional (seq formal_parameter (repeat (seq "," (optional formal_parameter))))) ")"))

  (rule formal_parameter
    (choice
      rest_pattern
      (seq binding_target (optional (seq "=" (field value: assignment_expression))))))

  ; Arrow functions. The head is a bare identifier or a parenthesized parameter
  ; list, optionally preceded by `async`. `async` is also a valid parameter name
  ; (`async => async + 1`).
  ;
  ; The engine's ordered choice commits to the first matching alternative and the
  ; enclosing seq does not re-enter it, so each alternative must carry the
  ; disambiguating `=>` itself rather than sharing one after the choice. The
  ; `async`-prefixed form comes first so `async (x) =>` is not misread as a call.
  ;
  ; LEFT-FACTORED (W14-1): the parameter list -- a parenthesized formal_parameters
  ; or a single identifier -- was spelled out twice per prefix (once for each
  ; form); it folds into one `(choice formal_parameters identifier)`, whose two
  ; arms have disjoint first tokens (`(` versus an identifier) so neither re-parses
  ; the other. A bare `async => …` still parses as an arrow whose parameter is
  ; named `async`: the async branch fails to find a `=>` after consuming `async`
  ; as the keyword, and the choice falls through to the non-async branch.
  ;
  ; An async arrow sets `await` around its parameters and body. Any other arrow
  ; inherits it in its parameters, so `(a = await/r/g) => {}` awaits a regular
  ; expression in an async function and divides in any other, and clears it in
  ; its body (ECMA-262's ConciseBody is [~Await]), so `() => await/r/g` divides
  ; even inside an async function.
  (rule arrow_function
    (choice
      (seq kw_async (with await: (seq (not line_break_next (field parameters: (choice formal_parameters identifier))) (not line_break_next (seq "=>" arrow_body)))))
      (seq (field parameters: (choice formal_parameters identifier)) (not line_break_next (seq "=>" (without await: arrow_body))))))

  (rule arrow_body (field body: (choice statement_block assignment_expression)))

  ; =============================================================== classes
  (rule class_declaration
    (seq (repeat decorator) kw_class (field name: identifier)
         (optional class_heritage) (field body: class_body)))

  (rule class_expression
    (seq (repeat decorator) kw_class (optional (field name: identifier))
         (optional class_heritage) (field body: class_body)))

  (rule class_heritage (seq kw_extends (field value: expression)))

  (rule class_body
    (seq "{"
         (repeat (choice
                   ";"
                   class_static_block
                   method_definition
                   field_definition))
         "}"))

  ; A static block's statements are [+Await], where `await` is an operator the
  ; compiler then refuses (15.7.1).
  (rule class_static_block
    (seq kw_static (with await: (field body: statement_block))))

  ; A method definition. `get`, `set`, and `async` are also valid method NAMES
  ; (`{ get() {...} }`), and the engine's ordered choice does not re-enter after a
  ; committed optional, so the accessor/async/generator prefixes are tried as full
  ; alternatives that each end in a name, with a bare name as the final fallback.
  ;
  ; An async method reads its parameters and body with `await` set and any other
  ; method with it clear, so the two are alternatives: the async head is a rule
  ; of its own, which the tree shows as a method_head. If the async head finds no
  ; name (a method named `async`, as in `{ async() {} }`), the second alternative
  ; reads `async` as the name.
  (rule method_definition
    (seq (repeat decorator)
         (choice
           (seq (choice (seq kw_static (alias method_head: async_method_head))
                        (alias method_head: async_method_head))
                (with await: (seq (field parameters: formal_parameters) (field body: statement_block))))
           (seq (choice (seq kw_static method_head) method_head)
                (without await: (seq (field parameters: formal_parameters) (field body: statement_block)))))))

  ; LEFT-FACTORED (W14-1): the two `async` forms (`async *m` and `async m`) share
  ; one head with an optional `*`.
  (rule async_method_head
    (seq kw_async (not line_break_next (seq (optional "*") (field name: property_key)))))

  (rule method_head
    (choice
      (seq kw_get (field name: property_key))
      (seq kw_set (field name: property_key))
      (seq "*" (field name: property_key))
      (field name: property_key)))

  ; `accessor` before a name on the same line makes an auto-accessor field
  ; (`accessor x = 1`, the decorators proposal); alone, or before a line break,
  ; `accessor` is the field's own name (`accessor;`, `accessor = 1`). As with
  ; `static`, each prefix is a full alternative ending in a name.
  (rule field_definition
    (seq (repeat decorator)
         (choice (seq kw_static kw_accessor (not line_break_next (field property: property_key)))
                 (seq kw_static (field property: property_key))
                 (seq kw_accessor (not line_break_next (field property: property_key)))
                 (field property: property_key))
         (optional (seq "=" (field value: assignment_expression)))
         (not same_line_next semi)))

  ; A decorator: `@` then a name, member path, or call (`@x`, `@x.y`, `@x()`).
  ; `member_or_call` already covers all three, so the decorator reuses the
  ; expression chain rather than re-listing the forms.
  (rule decorator
    (seq "@" member_or_call))

  ; =============================================================== expressions
  ; The precedence ladder. `expression_sequence` is the comma operator at the top
  ; (lowest precedence); each rule below binds tighter than the one above.

  (hidden
    (rule expression_sequence
      (seq (field expression: expression)
           (repeat (seq "," (field expression: expression)))))
  )

  (hidden
    (rule expression
      (choice assignment_expression))
  )

  ; Assignment (right-associative). LEFT-FACTORED (explore W2): the operand is
  ; parsed ONCE as a ternary_expression, then an optional assignment tail decides
  ; whether it was the left-hand side of an `=`/compound assignment. The earlier
  ; shape tried `lhs_expression "=" rhs` first and, on a non-assignment, threw that
  ; whole parse away and re-parsed the same operand as a ternary -- the quadratic/
  ; exponential re-work the React corpus exposed. Parsing the operand once removes
  ; that source. arrow_function and yield keep their distinctive prefixes ahead of
  ; it (they fail fast on a non-arrow/non-yield without descending the operand).
  (hidden
    (rule assignment_expression
      (choice
        arrow_function
        yield_expression
        (seq (field left: ternary_expression)
             (optional (seq (field operator: (choice "=" "+=" "-=" "*=" "/=" "%=" "**=" "<<=" ">>=" ">>>="
                                                       "&=" "|=" "^=" "&&=" "||=" "??="))
                            (field right: assignment_expression))))))
  )

  (rule yield_expression
    (seq kw_yield (optional (not line_break_next (choice (seq "*" assignment_expression) assignment_expression)))))

  ; A left-hand side for assignment: member/subscript/identifier/pattern.
  (hidden
    (rule lhs_expression
      (choice
        member_or_call
        array_pattern
        object_pattern))
  )

  ; Ternary (right-associative). LEFT-FACTORED (W14-1): the operand is parsed
  ; ONCE as a nullish_expression, then an optional `? … : …` tail decides whether
  ; it was the condition of a conditional. The earlier shape tried the full
  ; conditional first and, on a non-ternary, threw the whole condition parse away
  ; and re-parsed the same operand as a bare nullish_expression -- the same
  ; quadratic/exponential re-descent assignment_expression had, compounded on
  ; every nested level.
  (hidden
    (rule ternary_expression
      (seq (field condition: nullish_expression)
           (optional (seq "?" (field consequence: assignment_expression)
                          ":" (field alternative: assignment_expression)))))
  )

  (hidden
    (rule nullish_expression
      (seq (field left: logical_or_expression)
           (repeat (seq (field operator: "??") (field right: logical_or_expression)))))
  )

  (hidden
    (rule logical_or_expression
      (seq (field left: logical_and_expression)
           (repeat (seq (field operator: "||") (field right: logical_and_expression)))))
  )

  (hidden
    (rule logical_and_expression
      (seq (field left: bitwise_or_expression)
           (repeat (seq (field operator: "&&") (field right: bitwise_or_expression)))))
  )

  (hidden
    (rule bitwise_or_expression
      (seq (field left: bitwise_xor_expression)
           (repeat (seq (field operator: "|") (field right: bitwise_xor_expression)))))
  )

  (hidden
    (rule bitwise_xor_expression
      (seq (field left: bitwise_and_expression)
           (repeat (seq (field operator: "^") (field right: bitwise_and_expression)))))
  )

  (hidden
    (rule bitwise_and_expression
      (seq (field left: equality_expression)
           (repeat (seq (field operator: "&") (field right: equality_expression)))))
  )

  (hidden
    (rule equality_expression
      (seq (field left: relational_expression)
           (repeat (seq (field operator: (choice "===" "!==" "==" "!="))
                        (field right: relational_expression)))))
  )

  (hidden
    (rule relational_expression
      (seq (field left: shift_expression)
           (repeat (seq (field operator: (choice "<=" ">=" "<" ">" kw_instanceof kw_in))
                        (field right: shift_expression)))))
  )

  (hidden
    (rule shift_expression
      (seq (field left: additive_expression)
           (repeat (seq (field operator: (choice "<<" ">>>" ">>"))
                        (field right: additive_expression)))))
  )

  (hidden
    (rule additive_expression
      (seq (field left: multiplicative_expression)
           (repeat (not update_operator_next
                        (seq (field operator: (choice "+" "-"))
                             (field right: multiplicative_expression))))))
  )

  ; Multiplicative: `*`, `%`, and division. Division reads its `/` in the `div`
  ; goal so the lexer scans a division operator, not a regex literal.
  (hidden
    (rule multiplicative_expression
      (seq (field left: exponent_expression)
           (repeat (seq (field operator: (choice "*" "%" (goal div slash)))
                        (field right: exponent_expression)))))
  )

  (hidden
    (rule exponent_expression
      ; Only an UpdateExpression may precede **. Parentheses turn a unary
      ; expression into a primary, so (-2) ** 2 and 2 ** -2 are both legal.
      (choice prefixed_unary_expression
        (seq (field left: update_expression)
             (optional (seq (field operator: "**") (field right: exponent_expression))))))
  )

  (hidden (rule unary_expression (choice prefixed_unary_expression update_expression)))
  (hidden
    (rule prefixed_unary_expression
      (seq (field operator: (choice "!" "~" unary_minus unary_plus kw_typeof kw_void kw_delete (if await: kw_await)))
           (field argument: unary_expression)))
  )

  (hidden
    (rule update_expression
      (choice
        (seq (field operator: (choice "++" "--")) (field argument: unary_expression))
        (seq (field argument: postfix_expression) (optional (not line_break_next (field operator: postfix_operator))))))
  )

  (hidden
    (rule postfix_expression (field expr: member_or_call))
  )

  ; Member / call / subscript chain over a primary. Left-associative tail: each
  ; `.prop`, `[index]`, `(args)`, `?.x`, or template-tag binds tighter than the
  ; binary operators above.
  ; The chain stops where `chain_stop`, a guard that never matches here, matches:
  ; std.typescript overrides it to stop before a non-null `!` on a later line.
  (token chain_stop (not any))

  (hidden
    (rule member_or_call
      (seq (field head: call_head)
           (repeat (not chain_stop call_tail))))
  )

  (hidden
    (rule call_head
      (choice
        new_expression
        primary_expression))
  )

  ; A chain link. Optional chaining `?.` may stand before a member (`a?.b`), a
  ; subscript (`a?.[i]`), or a call (`a?.(x)`); a plain `.member`, `[index]`,
  ; `(args)` call, or a tagged-template `fn`...`` are the non-optional links.
  (rule call_tail
    (choice
      (seq "?." (field property: member_property))
      (seq "?." "[" (field index: expression_sequence) "]")
      (seq "?." (field arguments: arguments))
      (seq "." (field property: member_property))
      (seq "[" (field index: expression_sequence) "]")
      (field arguments: arguments)
      (field template: template_string)))

  (hidden
    (rule member_property (choice identifier_name private_property_identifier))
  )

  ; member_expression / subscript_expression / call_expression as standalone
  ; rules so decorators and a few other spots can name them. They reuse the chain.
  (rule member_expression
    (seq (field object: primary_expression)
         (repeat (seq (optional "?.") "." (field property: member_property)))))
  ; (member_property already permits reserved words via identifier_name.)

  (rule call_expression
    (seq (field function: primary_expression)
         (repeat (not chain_stop call_tail)) (field arguments: arguments)))

  ; `new MemberExpression Arguments?` (13.3): properties, subscripts and tagged
  ; templates bind tighter than `new`, and the first arguments are the `new`'s.
  ; So `new c.B()` constructs `c.B`, `new f().g()` calls `g` on the new object,
  ; and `new new X()()` constructs what `new X()` returns. The constructor has
  ; the shape of a call chain with no calls in it (member_or_call).
  (rule new_expression
    (seq kw_new (field constructor: new_constructor) (optional (field arguments: arguments))))

  ; With members, the constructor is a member_or_call whose links are all
  ; members; without, it is its head alone.
  (hidden
    (rule new_constructor
      (choice
        (alias member_or_call: new_member_chain)
        call_head)))

  (rule new_member_chain
    (seq (field head: call_head)
         (not chain_stop (alias call_tail: member_tail))
         (repeat (not chain_stop (alias call_tail: member_tail)))))

  (rule member_tail
    (choice
      (seq "." (field property: member_property))
      (seq "[" (field index: expression_sequence) "]")
      (field template: template_string)))

  (rule arguments
    (seq "(" (optional (seq argument (repeat (seq "," (optional argument))))) ")"))

  (hidden
    (rule argument (choice spread_element assignment_expression))
  )

  (rule spread_element (seq "..." (field value: assignment_expression)))

  (rule parenthesized_expression
    (seq "(" expression_sequence ")"))

  ; Primary expressions. The `expr` goal is active here so a leading `/` opens a
  ; regex literal (the `slash` trigger redirects to `regex`).
  ;
  ; `identifier` is reserved-word-guarded (see its token), so a keyword spelling
  ; is not eaten here as a plain identifier. The keyword-led forms still precede
  ; `identifier` so the more specific production wins where both could start
  ; (e.g. `function` opens a function_expression, not an error).
  (hidden
    (rule primary_expression
      (goal expr
        (choice
          slash
          number
          string
          template_string
          private_property_identifier
          function_expression
          class_expression
          kw_true
          kw_false
          kw_null
          kw_undefined
          kw_this
          kw_super
          meta_property
          import_expression
          jsx_element
          array
          object
          parenthesized_expression
          identifier)))
  )

  ; `import.meta` (a meta-property) and `new.target`. The dotted forms are spelt
  ; out because both halves are reserved words, so neither is a member chain over
  ; a plain identifier.
  (rule meta_property
    (choice (seq kw_import "." kw_meta)
            (seq kw_new "." kw_target)))

  ; Dynamic import: `import(specifier)` is a call expression whose callee is the
  ; `import` keyword. The arguments tail in the member/call chain then applies, so
  ; `import("a").then(...)` chains like any other call.
  ; `import.defer(m)` and `import.source(m)` name an import phase.
  (rule import_expression
    (choice (seq kw_import "." (field phase: (choice kw_defer kw_source)) (field arguments: arguments))
            (seq kw_import (field arguments: arguments))))

  ; =============================================================== JSX
  ; A JSX element is either a paired element with children, or a self-closing
  ; tag. A fragment `<>...</>` is the paired form with an empty element name.
  ; The self-closing form is tried first so `<Foo />` is not misread as an
  ; opening tag with a stray `/`.
  (rule jsx_element
    (choice jsx_self_closing_element jsx_paired_element))

  (rule jsx_paired_element
    (seq (field open_tag: jsx_opening_element)
         (field children: jsx_children)
         (field close_tag: jsx_closing_element)))

  ; The child list scans under `extras: none` so whitespace between and inside
  ; children stays significant text; a `{ ... }` expression hole re-enables
  ; extras for the JS expression it holds.
  (rule jsx_children extras: none
    (repeat (choice jsx_element jsx_expression html_character_reference jsx_text)))

  ; The tag rules re-enable extras (`extras: all`) because a tag may be reached
  ; from inside the `extras: none` child list (a nested element), yet a tag's
  ; internals -- the spaces between attributes -- are ordinary whitespace.
  (rule jsx_opening_element extras: all
    (seq "<" (optional (seq (field name: jsx_element_name)
                            (repeat (field attribute: jsx_attribute_item))))
         ">"))

  (rule jsx_closing_element extras: all
    (seq "</" (optional (field name: jsx_element_name)) ">"))

  (rule jsx_self_closing_element extras: all
    (seq "<" (field name: jsx_element_name)
         (repeat (field attribute: jsx_attribute_item))
         "/>"))

  ; An element name: a dotted member path (`Foo.Bar.Baz`), a namespaced name
  ; (`Foo:Bar`), or a bare name. The member and namespace forms are tried before
  ; the bare name so the whole path is consumed.
  (rule jsx_element_name
    (choice
      jsx_member_name
      jsx_namespace_name
      jsx_name))

  (rule jsx_name (choice jsx_identifier identifier))

  (rule jsx_member_name
    (seq jsx_name "." jsx_name (repeat (seq "." jsx_name))))

  (rule jsx_namespace_name (seq jsx_name ":" jsx_name))

  ; An attribute is either a `name` / `name=value` pair or a spread expression
  ; (`{...props}`).
  (rule jsx_attribute_item
    (choice jsx_attribute jsx_expression))

  (rule jsx_attribute
    (seq (field name: jsx_attribute_name)
         (optional (seq "=" (field value: jsx_attribute_value)))))

  (rule jsx_attribute_name
    (choice jsx_namespace_name jsx_name))

  (rule jsx_attribute_value
    (choice jsx_string jsx_expression jsx_element))

  ; A JSX attribute string: like a JS string but with raw newlines allowed and
  ; `&entity;` references scanned as their own nodes. `extras: none` keeps the
  ; quote-to-quote content from being split by whitespace handling.
  (rule jsx_string extras: none
    (choice
      (seq "\"" (repeat (choice html_character_reference jsx_double_string_fragment)) "\"")
      (seq "'"  (repeat (choice html_character_reference jsx_single_string_fragment)) "'")))

  ; A JSX expression hole `{ ... }`. It may be empty (`{}`), hold an expression
  ; sequence, or hold a spread. `extras: all` restores ordinary whitespace and
  ; comment handling for the JS expression, since the enclosing child list runs
  ; under `extras: none`.
  (rule jsx_expression extras: all
    (seq "{" (optional (choice spread_element expression_sequence)) "}"))

  ; Arrays allow elision (empty slots), so a comma may stand with no element on
  ; either side: `[ , item2 ]`, `[ a, , b ]`. Each slot is an optional element
  ; and commas separate slots.
  (rule array
    (seq "[" (optional (seq (optional array_element)
                            (repeat (seq "," (optional array_element))))) "]"))

  (rule array_element (choice spread_element assignment_expression))

  (rule object
    (seq "{" (optional (seq object_member (repeat (seq "," (optional object_member))))) "}"))

  ; A shorthand member with an initializer, `{x = 1}`, is valid only where the
  ; object is read as an assignment pattern (13.2.5.1, CoverInitializedName):
  ; `({x = 1} = o)`, `for ({x = 1} of xs)`, an arrow's parameters. It has the
  ; shape of pattern_property's; the compiler refuses it in an object that
  ; stays an expression.
  (rule object_member
    (choice
      spread_element
      method_definition
      pair
      (seq (field shorthand: identifier) "=" (field value: assignment_expression))
      (field shorthand: identifier)))

  (rule pair
    (seq (field key: property_key) ":" (field value: assignment_expression)))

  (rule property_key
    (choice
      identifier_name
      private_property_identifier
      string
      number
      computed_property_name))

  (rule computed_property_name
    (seq "[" (field expression: assignment_expression) "]"))

  ; Template string: backtick, then runs of template chars / escapes / `${ ... }`
  ; substitutions, then a closing backtick. Substitutions hold a full expression,
  ; and a template literal inside a substitution re-enters this rule, so nesting
  ; works.
  ; Template string: backtick, then a run of substitutions, literal text, and
  ; lone dollars, then a closing backtick. Substitution is tried before the lone
  ; `$` so `${...}` is read as a hole and a bare `$` falls through to `dollar`.
  ; `extras: none` keeps comments and whitespace from being consumed between the
  ; parts of a template literal -- a `//` or a run of spaces inside backticks is
  ; literal content, not trivia. The substitution re-enables extras (`extras:
  ; all`) so the expression in a `${ ... }` hole gets ordinary whitespace and
  ; comment handling back.
  (rule template_string extras: none
    (seq backtick
         (repeat (choice template_substitution template_chars dollar))
         "`"))

  (rule template_substitution extras: all
    (seq "${" expression_sequence "}")))
