; grammar.scm — std.typescript, the JavaScript family with the TypeScript type
; system layered on.
;
; Ported (the LANGUAGE, not the code) from the build-time reference under
; tools/tinyparse/reference/tree-sitter-typescript/ — common/define-grammar.js
; (the shared type grammar) plus the JavaScript base this grammar `(extends)`.
; Node names follow tree-sitter where reasonable (type_annotation, union_type,
; interface_declaration, type_alias_declaration, generic_type, ...).
;
; The grammar `(extends std.javascript)`: every JavaScript token and rule is in
; scope, and this file ADDS the type system and OVERRIDES the handful of JS rules
; the type system has to reach into — the expression ladder (to admit `as`,
; `satisfies`, `<T>` casts and instantiation, and `!` non-null), the binding and
; parameter forms (to admit `: T` annotations), the class body (to admit member
; signatures and accessibility modifiers), and the declaration set (to admit
; interface / type / enum / namespace / declare).
;
; tree-sitter resolves the type system's ambiguities with a GLR conflict table;
; tinyparse resolves them inside the grammar with ordered choice — the type
; forms are tried in a deliberate order, and an expression-vs-type decision is
; made by which keyword or bracket leads. The `<T>`-cast-versus-JSX-element
; ambiguity is settled by the `jsx` parameter: with jsx off (std.typescript) a
; leading `<T>` opens a type assertion or a type-argument list; with jsx on
; (std.tsx) it opens a JSX element and a cast is written `x as T`.

(tinyparse version: "0.1")

(module std.typescript)

(extends std.javascript)

(grammar typescript
  start: program

  ; ------------------------------------------------------------------ tokens
  ; TypeScript's contextual keywords, each ending before the next identifier part
  ; as std.javascript's keywords do (`typeName` is one identifier, not `type`
  ; and `Name`). std.javascript holds the keywords both languages share.
  (token kw_abstract (not (seq "abstract" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "abstract"))
  (token kw_any (not (seq "any" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "any"))
  (token kw_asserts (not (seq "asserts" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "asserts"))
  (token kw_boolean (not (seq "boolean" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "boolean"))
  (token kw_declare (not (seq "declare" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "declare"))
  (token kw_global (not (seq "global" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "global"))
  (token kw_implements (not (seq "implements" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "implements"))
  (token kw_infer (not (seq "infer" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "infer"))
  (token kw_interface (not (seq "interface" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "interface"))
  (token kw_is (not (seq "is" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "is"))
  (token kw_keyof (not (seq "keyof" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "keyof"))
  (token kw_module (not (seq "module" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "module"))
  (token kw_namespace (not (seq "namespace" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "namespace"))
  (token kw_never (not (seq "never" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "never"))
  (token kw_number (not (seq "number" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "number"))
  (token kw_object (not (seq "object" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "object"))
  (token kw_out (not (seq "out" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "out"))
  (token kw_override (not (seq "override" (not (choice (regex "\xC2\xA0") (regex "\xE1\x9A\x80") (regex "\xE2\x80[\x80-\x8A\xA8\xA9\xAF]") (regex "\xE2\x81\x9F") (regex "\xE3\x80\x80") (regex "\xEF\xBB\xBF")) (regex "[A-Za-z0-9_$\\\x80-\xFF]"))) "override"))
  (token kw_private (not (seq "private" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "private"))
  (token kw_protected (not (seq "protected" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "protected"))
  (token kw_public (not (seq "public" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "public"))
  (token kw_readonly (not (seq "readonly" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "readonly"))
  (token kw_require (not (seq "require" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "require"))
  (token kw_satisfies (not (seq "satisfies" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "satisfies"))
  (token kw_string (not (seq "string" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "string"))
  (token kw_symbol (not (seq "symbol" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "symbol"))
  (token kw_type (not (seq "type" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "type"))
  (token kw_unique (not (seq "unique" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "unique"))
  (token kw_unknown (not (seq "unknown" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "unknown"))

  ; ============================================================ expressions
  ; TypeScript adds `as` and `satisfies`, the `<T>` type assertion, instantiation
  ; expressions, and internal modules used as values. `x as T` and
  ; `x satisfies T` bind as the relational operators do, so `a + b as T` asserts
  ; `a + b` and `x = y as T` assigns `y as T`; they reach every place an
  ; assignment expression does, an initializer and a call argument included.
  (hidden
    (override (rule relational_expression
      (seq (field left: shift_expression)
           (repeat (choice
                     (seq (field operator: (choice "<=" ">=" "<" ">" kw_instanceof kw_in))
                          (field right: shift_expression))
                     (seq (field operator: kw_as) (field type: (choice kw_const type)))
                     (seq (field operator: kw_satisfies) (field type: type)))))))
  )

  ; A `<T>x` type assertion is a unary expression. This is a typescript-dialect
  ; form only: in tsx a leading `<` opens a JSX element instead, and std.tsx
  ; overrides prefixed_unary_expression to drop it.
  (hidden
    (override (rule prefixed_unary_expression
      (choice
        type_assertion
        (seq (field operator: (choice "!" "~" unary_minus unary_plus kw_typeof kw_void kw_delete (if await: kw_await)))
             (field argument: unary_expression)))))
  )
  (rule type_assertion
    (seq (field type_arguments: type_arguments)
         (field expression: unary_expression)))

  ; primary_expression: re-list the JS base's primary forms, dropping the
  ; unconditional jsx_element and re-adding it behind (when jsx: …) so std.tsx
  ; (jsx on) keeps JSX as a primary and std.typescript (jsx off) does not, leaving
  ; a leading `<` free to open a type assertion / type-argument list.
  (hidden
    (override (rule primary_expression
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
          (when jsx: jsx_element)
          array
          object
          parenthesized_expression
          identifier))))
  )

  ; A postfix `!` is a non-null assertion, unless it begins `!=` or `!==`. A
  ; line break before it ends the chain instead: `x`, a line break, `!y` is two
  ; statements. A chain link is a rule, which consumes the extras at its entry, so
  ; the line break is seen where the chain repeats, by std.javascript's guard
  ; `chain_stop`: spaces and comments that hold a line break, then a `!` that
  ; does not begin `!=`.
  (token non_null_bang (not "!=" "!"))
  (override (token chain_stop
    (seq (repeat (choice (regex "[ \\x09\\x0B\\x0C]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "/*" (repeat (not (choice "*/" "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]")) any)) "*/"))) (choice "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]") "//" "/*" "<!--")
         (repeat (choice (regex "[ \\x09-\\x0D]") (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF") (seq "//" (repeat (not (choice (regex "[\r\n]") (regex "\\xE2\\x80[\\xA8\\xA9]")) any))) (seq "/*" (repeat (choice (not "*" any) (seq "*" (not "/" any)))) "*/"))) (not "!=" "!"))))

  ; A non-null assertion `expr!` and a `<T>(...)` instantiation/call ride on the
  ; member/call chain. Extend the JS call_tail with the TS links: a postfix `!`,
  ; and optional `<type-args>` before a call's arguments or template.
  (override (rule call_tail
    (choice
      (seq "?." (field property: member_property))
      (seq "?." "[" (field index: expression_sequence) "]")
      (seq "?." (optional (field type_arguments: type_arguments)) (field arguments: arguments))
      (seq "." (field property: member_property))
      (seq "[" (field index: expression_sequence) "]")
      non_null_bang
      (seq (field type_arguments: type_arguments) (field arguments: arguments))
      (field type_arguments: type_arguments_instantiation)
      (field arguments: arguments)
      (field template: template_string))))

  ; A non-null assertion `expr!` can also follow an update expression (`foo++!`),
  ; which the call-chain `!` cannot reach (the `++` is applied above the chain).
  ; Override update_expression to admit a trailing run of `!`.
  (hidden
    (override (rule update_expression
      (choice
        (seq (field operator: (choice "++" "--")) (field argument: unary_expression))
        (seq (field argument: postfix_expression)
             (optional (not line_break_next (field operator: postfix_operator)))
             (repeat (not line_break_next non_null_bang))))))
  )

  ; A standalone `<T>` after a value, with nothing following — an instantiation
  ; expression `f<T>`. Distinguished from a type-assertion (which leads) and a
  ; generic call (which is followed by `(`). It must be a real type-argument list,
  ; so it reuses type_arguments.
  ; An instantiation expression `f<T>` (a type-argument list with no call after
  ; it) must end before a new value on the same line: otherwise the call tail
  ; would take the first two operands of a relational expression such as
  ; `x < y > z`. After the `>` and any spaces or one-line block comments, an
  ; identifier part, a literal or a prefix operator opens a value; `in`,
  ; `instanceof`, `as` and `satisfies` continue the expression instead. The
  ; spaces are std.javascript's but the line terminators, spelt out again
  ; since a token cannot reference another. A `>` right before `=` is the `>=`
  ; operator, as tsc scans it: `[a < b, a >= b]` holds two comparisons.
  (token instantiation_end
    (not (choice (seq ">" "=")
                 (seq ">"
              (repeat (choice (regex "[ \\x09\\x0B\\x0C]")
                              (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xAF]")
                              (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")
                              (seq "/*" (repeat (not (choice "*/" "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]")) any)) "*/")))
              (choice
                (not (choice
                       (not (seq "in" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "in")
                       (not (seq "instanceof" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "instanceof")
                       (not (seq "as" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "as")
                       (not (seq "satisfies" (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]"))) "satisfies"))
                     (not (choice (regex "\\xC2\\xA0") (regex "\\xE1\\x9A\\x80") (regex "\\xE2\\x80[\\x80-\\x8A\\xA8\\xA9\\xAF]") (regex "\\xE2\\x81\\x9F") (regex "\\xE3\\x80\\x80") (regex "\\xEF\\xBB\\xBF")) (regex "[A-Za-z0-9_$\\\\\\x80-\\xFF]")))
                "'" "\"" "{" "[" "~" "+" "-" "<" ">" (not "!=" "!") (regex "[.][0-9]"))))
         ">"))
  (rule type_arguments_instantiation
    (seq "<" type (repeat (seq "," type)) (optional ",") instantiation_end))

  ; A parenthesized expression may carry a type annotation on a single
  ; expression — `(document: any).selection` — or hold a comma sequence.
  ;
  ; LEFT-FACTORED: the contents are parsed ONCE, as an expression_sequence, and
  ; the annotation is an optional tail. The earlier `(choice (seq expression
  ; (optional type)) expression_sequence)` parsed the same expression twice
  ; whenever the first arm failed, so every unclosed `(` doubled the work, and
  ; because the first arm commits on `(a`, a comma sequence `(a, b)` never reached
  ; the second arm and was a syntax error. expression_sequence is hidden and
  ; collapses to its single child, so `(a)` and `(a: T)` keep their trees. The
  ; grammar now also admits `(a, b: T)`, which TypeScript rejects; a parser that
  ; accepts slightly more than the language is the price of parsing it once.
  (override (rule parenthesized_expression
    (seq "("
         expression_sequence
         (optional (field type: type_annotation))
         ")")))

  ; new with optional type arguments: `new C<T>(...)`.
  (override (rule new_expression
    (seq kw_new (field constructor: new_constructor)
         (optional (field type_arguments: type_arguments))
         (optional (field arguments: arguments)))))

  ; ============================================================ declarations
  ; Bindings carry an optional `: T` annotation and a definite-assignment `!`.
  (override (rule using_declarator
    (seq (field name: identifier)
         (optional (field type: type_annotation))
         "=" (field value: assignment_expression))))

  (override (rule variable_declarator
    (seq (field name: binding_target)
         (optional "!")
         (optional (field type: type_annotation))
         (optional (seq "=" (field value: assignment_expression))))))

  ; declaration set: the JS forms plus the TypeScript declarations.
  ;
  ; `function_declaration` MUST precede `function_signature`. The two share a
  ; head — `[async] function name call_signature` — and differ only in the tail:
  ; a declaration carries a `{ … }` body, a signature is terminated by `semi`
  ; (which is `(optional ";")`, so it can also end by ASI). Under ordered choice
  ; the body-bearing form has to be tried first; if it were second, the signature
  ; would match the head, accept an empty `semi`, and leave the body to be
  ; mis-parsed as a free-standing `statement_block` statement. So we try for a
  ; body, and only a genuinely body-less head (an overload or an ambient
  ; function) falls through to `function_signature`.
  (hidden
    (override (rule declaration
      (choice
        function_declaration
        function_signature
        abstract_class_declaration
        class_declaration
        lexical_declaration
        variable_declaration
        type_alias_declaration
        enum_declaration
        interface_declaration
        import_alias
        module_declaration
        internal_module
        ambient_declaration)))
  )

  ; type T = ...
  (rule type_alias_declaration
    (seq kw_type (field name: identifier)
         (optional (field type_parameters: type_parameters))
         "=" (field value: type) (not same_line_next semi)))

  ; [const] enum Name { ... }
  (rule enum_declaration
    (seq (optional kw_const) kw_enum (field name: identifier)
         (field body: enum_body)))

  (rule enum_body
    (seq "{"
         (optional (seq enum_member (repeat (seq "," (optional enum_member)))))
         "}"))

  (rule enum_member
    (seq (field name: property_key)
         (optional (seq "=" (field value: assignment_expression)))))

  ; interface Name<T> extends A, B { body }
  (rule interface_declaration
    (seq kw_interface (field name: identifier)
         (optional (field type_parameters: type_parameters))
         (optional extends_type_clause)
         (field body: object_type)))

  (rule extends_type_clause
    (seq kw_extends
         (field type: extends_type)
         (repeat (seq "," (field type: extends_type)))))

  (rule extends_type (choice generic_type nested_type_identifier identifier))

  ; namespace / module Name { ... }   (internal modules)
  (rule internal_module
    (seq kw_namespace module_name (optional (field body: statement_block))))

  (rule module_declaration
    (seq kw_module module_name (optional (field body: statement_block))))

  (rule module_name (choice string nested_identifier identifier))

  (rule nested_identifier
    (seq identifier (repeat (seq "." identifier_name))))

  ; import X = require("...")   and   import X = A.B
  (rule import_alias
    (seq kw_import (field name: identifier) "="
         (choice import_require nested_identifier identifier) (not same_line_next semi)))

  (rule import_require
    (seq kw_require "(" (field source: string) ")"))

  ; declare ...  (ambient)
  (rule ambient_declaration
    (seq kw_declare
         (choice
           (seq kw_global (field body: statement_block))
           (seq kw_module "." (field property: identifier_name) ":" (field type: type) (not same_line_next semi))
           declaration)))

  ; A function signature (no body), e.g. an overload or an ambient function.
  (rule function_signature
    (seq (choice (seq kw_async (not line_break_next kw_function)) kw_function) (field name: identifier)
         call_signature (not same_line_next semi)))

  ; ============================================================ functions
  ; Function/arrow/method heads gain type parameters, parameter type annotations,
  ; and a return-type annotation. The JS forms are overridden to add them; as
  ; there, an async function sets the context flag `await` around its parameters
  ; and body and any other function clears it.
  (override (rule function_declaration
    (choice
      (seq kw_async (not line_break_next kw_function) (optional "*")
           (field name: identifier)
           (with await: (seq (optional (field type_parameters: type_parameters))
                             (field parameters: formal_parameters)
                             (optional (field return_type: return_type_annotation))
                             (field body: statement_block))))
      (seq kw_function (optional "*")
           (field name: identifier)
           (without await: (seq (optional (field type_parameters: type_parameters))
                                (field parameters: formal_parameters)
                                (optional (field return_type: return_type_annotation))
                                (field body: statement_block)))))))

  (override (rule function_expression
    (choice
      (seq kw_async (not line_break_next kw_function) (optional "*")
           (optional (field name: identifier))
           (with await: (seq (optional (field type_parameters: type_parameters))
                             (field parameters: formal_parameters)
                             (optional (field return_type: return_type_annotation))
                             (field body: statement_block))))
      (seq kw_function (optional "*")
           (optional (field name: identifier))
           (without await: (seq (optional (field type_parameters: type_parameters))
                                (field parameters: formal_parameters)
                                (optional (field return_type: return_type_annotation))
                                (field body: statement_block)))))))

  ; A parameter: accessibility/readonly modifiers (parameter properties), a
  ; binding target, optional `?`, optional `: T`, optional `= default`. Rest
  ; params too.
  (override (rule formal_parameter
    (choice
      rest_parameter
      ; A modifier before a rest parameter parses, so that the compiler reports
      ; tsc's early error for it (TS1317) instead of a syntax error.
      (seq (repeat (choice accessibility_modifier kw_readonly kw_override) min: 1) rest_parameter)
      ; A parameter property's modifiers lead the name; when they leave no name,
      ; the word is the parameter's own name (`function f(readonly: number)`).
      (seq (repeat decorator)
           (choice (seq (optional accessibility_modifier)
                        (optional kw_override)
                        (optional kw_readonly)
                        (field pattern: (choice binding_target kw_this)))
                   (field pattern: (choice binding_target kw_this)))
           (optional "?")
           (optional (field type: type_annotation))
           (optional (seq "=" (field value: assignment_expression)))))))

  (rule rest_parameter
    (seq "..." binding_target (optional (field type: type_annotation))))

  (rule accessibility_modifier (choice kw_public kw_private kw_protected))

  ; Arrow functions gain type parameters, parameter type annotations, and a
  ; return type. The async-prefixed forms still come first.
  ;
  ; LEFT-FACTORED (W14-1): the `async` keyword is parsed once and the parenthesized
  ; head (type params + formal_parameters + return type) and the bare-identifier
  ; head fold into one inner choice, instead of re-matching `async` for the
  ; identifier form. The parenthesized head leads with `(` or `<` and the
  ; identifier head with a name, so the inner arms have disjoint first tokens and
  ; neither re-parses the other. `async => …` (parameter named `async`) still
  ; parses: the async branch finds no `=>` after the keyword and the choice falls
  ; through to the non-async branch.
  ; An async arrow sets `await` around its head and body; any other arrow
  ; inherits it in its head and clears it in its body, as in std.javascript.
  (override (rule arrow_function
    (choice
      (seq kw_async
           (with await: (seq
             (not line_break_next (choice
               (seq (optional (field type_parameters: type_parameters))
                    (field parameters: formal_parameters)
                    (optional (field return_type: return_type_annotation)))
               (field parameters: identifier)))
             (not line_break_next (seq "=>" arrow_body)))))
      (seq
           (choice
             (seq (optional (field type_parameters: type_parameters))
                  (field parameters: formal_parameters)
                  (optional (field return_type: return_type_annotation)))
             (field parameters: identifier))
           (not line_break_next (seq "=>" (without await: arrow_body)))))))

  ; catch (e: T) { ... }
  (override (rule catch_clause
    (seq kw_catch
         (optional (seq "(" (field parameter: binding_target)
                        (optional (field type: type_annotation)) ")"))
         (field body: statement_block))))

  ; ============================================================ classes
  (override (rule class_declaration
    (seq (repeat decorator) kw_class (field name: identifier)
         (optional (field type_parameters: type_parameters))
         (optional class_heritage) (field body: class_body))))

  ; A class expression's name is optional, and `class implements I {}` has none: `implements` there
  ; opens the clause, tried first, since an optional name that took the word would not give it back.
  (override (rule class_expression
    (seq (repeat decorator) kw_class
         (choice
           (seq implements_clause (field body: class_body))
           (seq (optional (field name: identifier))
                (optional (field type_parameters: type_parameters))
                (optional class_heritage) (field body: class_body))))))

  (rule abstract_class_declaration
    (seq (repeat decorator) kw_abstract kw_class (field name: identifier)
         (optional (field type_parameters: type_parameters))
         (optional class_heritage) (field body: class_body)))

  ; class heritage: extends <expr>[<T>] and/or implements <type>, ...
  (override (rule class_heritage
    (choice
      (seq extends_clause (optional implements_clause))
      implements_clause)))

  ; A class `extends` clause may list several heritage expressions (the
  ; flow-style `class F extends G, H<T>`), each with optional type arguments.
  (rule extends_clause
    (seq kw_extends extends_clause_single
         (repeat (seq "," extends_clause_single))))

  ; The heritage is a left-hand-side expression (ECMAScript 15.7, ClassHeritage),
  ; not a relational one, so `extends A<X, Y> {` reads `<X, Y>` as the type
  ; arguments rather than `A < X` followed by `, Y >`.
  (rule extends_clause_single
    (seq (field value: member_or_call)
         (optional (field type_arguments: type_arguments))))

  (rule implements_clause
    (seq kw_implements (field type: type) (repeat (seq "," (field type: type)))))

  ; The class body admits member signatures (no body), index signatures, and
  ; accessibility / abstract / readonly modifiers on members.
  (override (rule class_body
    (seq "{"
         (repeat (choice
                   ";"
                   class_static_block
                   index_signature_member
                   method_definition
                   class_method_signature
                   ambient_field_definition
                   field_definition))
         "}")))

  (rule index_signature_member (seq index_signature class_member_terminator))

  ; A class member terminator: an explicit `;`, a flow-style `,` (ambient class
  ; members can be comma-separated), or nothing at all (ASI at a newline).
  (rule class_member_terminator (optional (choice ";" ",")))

  ; A method definition. The TS form adds modifiers, type params, a `?`, and
  ; parameter and return types.
  (override (rule method_definition
    (seq (repeat decorator)
         (optional accessibility_modifier)
         (optional kw_static)
         (optional kw_override)
         (optional kw_readonly)
         (optional kw_abstract)
         ; As in std.javascript, an async method sets `await` around the rest
         ; of the method and any other method clears it.
         (choice
           (seq (alias method_head: async_method_head)
                (with await: (seq (optional "?")
                                  (optional (field type_parameters: type_parameters))
                                  (field parameters: formal_parameters)
                                  (optional (field return_type: return_type_annotation))
                                  (field body: statement_block))))
           (seq method_head
                (without await: (seq (optional "?")
                                     (optional (field type_parameters: type_parameters))
                                     (field parameters: formal_parameters)
                                     (optional (field return_type: return_type_annotation))
                                     (field body: statement_block))))))))

  ; A method with no body: an overload signature (`total(): number;` before the
  ; implementation, constructors too) or an abstract method. It defines nothing
  ; at run time.
  (rule class_method_signature
    (seq (repeat decorator)
         (optional accessibility_modifier)
         (optional kw_static)
         (optional kw_override)
         (optional kw_readonly)
         (optional kw_abstract)
         (choice (alias method_head: async_method_head) method_head)
         (optional "?")
         (optional (field type_parameters: type_parameters))
         (field parameters: formal_parameters)
         (optional (field return_type: return_type_annotation))
         class_member_terminator))

  ; A field that defines nothing at run time: `declare x: T` (its value comes from
  ; elsewhere) or `abstract x: T` (a subclass defines it), with any other
  ; modifiers before it and no initializer. Methods are tried first, so
  ; `abstract m(): T` stays a method; `declare: T` and `declare = 1` fall through
  ; to field_definition as fields named `declare`.
  (rule ambient_field_definition
    (seq (repeat decorator)
         (repeat (choice accessibility_modifier kw_static kw_override kw_readonly))
         (choice kw_declare kw_abstract)
         ; As in TypeScript, a modifier and what follows it share a line:
         ; `declare` then a line break is a field named `declare`.
         (not line_break_next
              (seq (repeat (choice accessibility_modifier kw_static kw_override kw_readonly kw_declare kw_abstract))
                   (field property: property_key)))
         (optional (choice "?" "!"))
         (optional (field type: type_annotation))
         class_member_terminator))

  ; A field/property definition or signature, with modifiers and a `: T`.
  (override (rule field_definition
    (seq (repeat decorator)
         ; Contextual modifiers can themselves name fields (static = 1).
         ; Retry the full prefix as a single name if it has no property.
         (choice
           ; `declare` and `abstract` fields are ambient_field_definition's.
           (seq (optional accessibility_modifier)
                (optional kw_static)
                (optional kw_override)
                (optional kw_readonly)
                (optional kw_accessor)
                (field property: property_key))
           (field property: identifier_name))
         (optional (choice "?" "!"))
         (optional (field type: type_annotation))
         (optional (seq "=" (field value: assignment_expression)))
         class_member_terminator)))

  ; ============================================================ export
  ; TypeScript adds `export type { … }`, `export type * [as N] from`, `export = expr`, and
  ; `export as namespace N`. Re-list the JS export with these forms.
  ; LEFT-FACTORED (W14-1): parse the `export` keyword once and branch on what
  ; follows, instead of each alternative re-matching `export` after the prior one
  ; failed. (The `type`-led form keeps its place ahead of the bare export_clause,
  ; so `export type { … }` is not read as exporting a name `type`.)
  (override (rule export_statement
    (seq (repeat decorator)
      kw_export
      (choice
        (seq "*" (optional (seq kw_as import_name)) kw_from (field source: string) (optional import_attributes) (not same_line_next semi))
        (seq kw_type export_clause (optional (seq kw_from (field source: string) (optional import_attributes))) (not same_line_next semi))
        (seq kw_type "*" (optional (seq kw_as import_name)) kw_from (field source: string) (optional import_attributes) (not same_line_next semi))
        (seq export_clause (optional (seq kw_from (field source: string) (optional import_attributes))) (not same_line_next semi))
        (seq "=" expression (not same_line_next semi))
        (seq kw_as kw_namespace identifier (not same_line_next semi))
        (seq kw_default (choice declaration function_expression class_expression (seq expression (not same_line_next semi))))
        declaration))))

  ; import [type] ... ; an import specifier may carry a `type` modifier.
  (override (rule import_specifier
    (seq (optional (choice kw_typeof kw_type))
         (field name: import_name) (optional (seq kw_as (field alias: identifier_name))))))

  (override (rule export_specifier
    (seq (optional (choice kw_typeof kw_type))
         (field name: import_name) (optional (seq kw_as (field alias: import_name))))))

  ; import [type|typeof] <clause> from "src"  |  import "src"  |  import X = ...
  ; The `type`/`typeof` modifier is tricky: `import type from "x"` is a DEFAULT
  ; import named `type`, not a type-only import of nothing. So the modifier form
  ; is only taken when a real clause (a `{`, a `*`, or an identifier that is NOT
  ; immediately `from`) follows. The plain clause form (which admits `type` as a
  ; default name through import_clause) is tried first so `import type from "x"`
  ; reads `type` as the imported name.
  (override (rule import_statement
    (seq kw_import
         (choice
           (seq (field phase: kw_defer) namespace_import kw_from (field source: string))
           (seq (field phase: kw_source) identifier kw_from (field source: string))
           (seq import_clause kw_from (field source: string))
           (seq (choice kw_typeof kw_type) import_clause kw_from (field source: string))
           (field source: string))
         (optional import_attributes)
         (not same_line_next semi))))

  ; import_clause: a namespace import, named imports, or a default import that may
  ; be followed by `, { … }` / `, * as ns`. The default name may be `type`.
  (override (rule import_clause
    (choice
      namespace_import
      named_imports
      (seq import_default_name
           (optional (seq "," (choice namespace_import named_imports)))))))

  (rule import_default_name (choice identifier (alias identifier: kw_type)))

  ; A named import specifier may carry a per-name `type`/`typeof` modifier:
  ; `{ type User }`, `{ type as addUser }`, `{ addUser as type }`. The modifier
  ; is only a modifier when a further name follows; a bare `{ type }` imports the
  ; name `type`.
  (override (rule import_specifier
    (choice
      (seq (field name: import_name) kw_as (field alias: identifier_name))
      (seq (choice kw_typeof kw_type) (field name: import_name) kw_as (field alias: identifier_name))
      (seq (choice kw_typeof kw_type) (field name: import_name))
      (field name: import_name))))

  ; =================================================================== types
  ; A type annotation `: T` and a return-type annotation `: T` / `: asserts …` /
  ; `: x is T`.
  (rule type_annotation (seq ":" (field type: type)))

  (rule return_type_annotation
    (seq ":" (field type: (choice asserts type_predicate type))))

  ; A type. The ordered choice resolves the type-form ambiguities: function and
  ; constructor types (which lead with `(`/`<`/`new`) before the primary forms,
  ; conditional/union/intersection layered over the primaries.
  (rule type
    (choice
      function_type
      constructor_type
      infer_type
      flow_maybe_type
      conditional_or_type))

  ; A flow-style maybe type `?T` (a leading `?` before a primary type).
  (rule flow_maybe_type (seq "?" primary_type))

  ; readonly T[], readonly [A, B]: a type operator over one operand, as keyof is,
  ; so it may stand in a union or an intersection (`string | readonly string[]`).
  (rule readonly_type (seq kw_readonly primary_type))

  ; infer X [extends T]
  (rule infer_type
    (seq kw_infer identifier (optional (seq kw_extends type))))

  ; A union/intersection chain, optionally completed by a conditional
  ; (`A extends B ? C : D`). union binds looser than intersection. The right
  ; side may be `readonly [...]` or `readonly T[]`, as in
  ; `P extends readonly [infer H, ...infer R] ? H : never`.
  ; It may also be `infer U`, with a constraint: in
  ; `T extends infer U extends string ? U : 2` the `extends string` is U's.
  (rule conditional_or_type
    (seq (field left: union_type)
         (optional (seq kw_extends
                        (field right: (choice function_type flow_maybe_type infer_type union_type))
                        "?" (field consequence: type)
                        ":" (field alternative: type)))))

  ; A leading `|`/`&` is allowed (the "flow" leading-bar style).
  (rule union_type
    (seq (optional "|") intersection_type (repeat (seq "|" intersection_type))))

  (rule intersection_type
    (seq (optional "&") intersection_operand (repeat (seq "&" intersection_operand))))

  (hidden
    (rule intersection_operand (choice readonly_type primary_type))
  )

  ; A primary type, with postfix `[]` (array) and `[K]` (lookup/indexed-access).
  (rule primary_type
    (seq primary_type_head
         (repeat (choice
                   (seq "[" "]")
                   (seq "[" type "]")))))

  (rule primary_type_head
    (choice
      parenthesized_type
      predefined_type
      import_type
      type_query
      index_type_query
      this_type
      existential_type
      literal_type
      template_literal_type
      object_type
      tuple_type
      generic_type
      nested_type_identifier
      type_identifier))

  (rule parenthesized_type (seq "(" type ")"))

  (rule predefined_type
    (choice kw_any kw_number kw_boolean kw_string kw_symbol
            (seq kw_unique kw_symbol)
            kw_void kw_unknown kw_never kw_object))

  (rule this_type (field this: kw_this))

  (rule existential_type (field star: "*"))

  ; A literal type: a string/number/boolean/null/undefined, or a signed number.
  (rule literal_type
    (choice
      (seq (choice "-" "+") number)
      number
      string
      kw_true
      kw_false
      kw_null
      kw_undefined))

  (rule type_identifier (field name: identifier))

  ; A.B.C — a dotted type name (at least one `.`).
  (rule nested_type_identifier
    (seq (field module: identifier)
         "." (field name: identifier_name)
         (repeat (seq "." identifier_name))))

  ; A generic type Name<T, U>.
  (rule generic_type
    (seq (field name: (choice nested_type_identifier type_identifier))
         (field type_arguments: type_arguments)))

  ; typeof X  /  keyof X
  (rule type_query (seq kw_typeof type_query_operand))

  (rule type_query_operand
    (seq (choice identifier kw_this kw_import_kw)
         (repeat (choice
                   (seq "." identifier_name)
                   (seq "?." identifier_name)
                   (seq "[" (choice predefined_type string number) "]")
                   (field arguments: arguments)))
         (optional (field type_arguments: type_arguments))))

  (token kw_import_kw "import")

  (rule index_type_query (seq kw_keyof primary_type))

  ; An import type `import("mod").A.B<T>` — a type that names an export of another
  ; module by the module's specifier, with an optional dotted path into it and
  ; optional type arguments. (`typeof import(...)` is the value form and is handled
  ; by `type_query` through `kw_import_kw`.) It leads with the `import` keyword, so
  ; it is unambiguous against the plain `type_identifier` that follows it here.
  (rule import_type
    (seq kw_import "(" (field source: string) ")"
         (repeat (seq "." (field name: identifier_name)))
         (optional (field type_arguments: type_arguments))))

  ; An object/interface type body: a brace-delimited list of members, separated
  ; by `,` or `;` (or newline ASI), with an optional leading/trailing separator.
  ; An object/interface type body. Members are separated by `,`, `;`, or — at a
  ; newline — by nothing at all (automatic semicolon insertion), so the separator
  ; between members is optional. A leading and trailing separator are allowed.
  (rule object_type
    (seq (choice "{|" "{")
         (optional (choice "," ";"))
         (repeat (seq object_type_member (optional (choice "," ";"))))
         (choice "|}" "}")))

  (rule object_type_member
    (choice
      export_statement
      construct_signature
      call_signature
      index_signature
      method_signature
      property_signature))

  ; A modifier word can itself be the member's name (`override?: T`,
  ; `readonly(): T`): when the modifiers leave no name, the whole prefix is
  ; retried as a bare name, as field_definition does.
  (rule property_signature
    (seq (choice
           (seq (optional accessibility_modifier)
                (optional kw_static)
                (optional kw_override)
                (optional kw_readonly)
                (field name: property_key))
           (field name: property_key))
         (optional "?")
         (optional (field type: type_annotation))))

  (rule method_signature
    (seq (choice
           (seq (optional accessibility_modifier)
                (optional kw_static)
                (optional kw_override)
                (optional kw_readonly)
                (optional kw_async)
                (optional (choice kw_get kw_set "*"))
                (field name: property_key))
           (field name: property_key))
         (optional "?")
         call_signature))

  (rule call_signature
    (seq (optional (field type_parameters: type_parameters))
         (field parameters: formal_parameters)
         (optional (field return_type: return_type_annotation))))

  (rule construct_signature
    (seq (optional kw_abstract) kw_new
         (optional (field type_parameters: type_parameters))
         (field parameters: formal_parameters)
         (optional (field type: type_annotation))))

  ; An index signature: [k: K]: V, or a mapped-type clause [K in T]: V.
  (rule index_signature
    (seq (optional (seq (optional (choice "-" "+")) kw_readonly))
         "["
         (choice
           (seq (field name: identifier) ":" (field index_type: type))
           mapped_type_clause)
         "]"
         (field type: (choice
                        type_annotation
                        (seq "-?:" type)
                        (seq "+?:" type)
                        (seq "?:" type)))))

  (rule mapped_type_clause
    (seq (field name: identifier) kw_in (field type: type)
         (optional (seq kw_as (field alias: type)))))

  ; A tuple type [A, B?, ...C], with labelled members.
  (rule tuple_type
    (seq "["
         (optional (seq tuple_member (repeat (seq "," tuple_member)) (optional ",")))
         "]"))

  (rule tuple_member
    (choice
      (seq "..." (field name: identifier) (field type: type_annotation))
      rest_type
      (seq (field name: identifier) "?" (field type: type_annotation))
      (seq (field name: identifier) (field type: type_annotation))
      optional_type
      type))

  (rule optional_type (seq type "?"))
  (rule rest_type (seq "..." type))

  ; A function type (T) => R, with type parameters. The return position admits a
  ; predicate (`x is T`) or an `asserts` clause as well as an ordinary type, and
  ; the order matters: `asserts` and a `type_predicate` head both also read as a
  ; plain `type` (an identifier named `asserts`, or the bare `x` of `x is T`), so
  ; under ordered choice they must be tried before `type` — otherwise `type` wins,
  ; consumes just the head, and leaves the rest of the predicate to be mis-parsed
  ; as a following statement. This mirrors the order in `return_type_annotation`.
  (rule function_type
    (seq (optional (field type_parameters: type_parameters))
         (field parameters: formal_parameters)
         "=>" (field return_type: (choice asserts type_predicate type))))

  ; A constructor type new (T) => R.
  (rule constructor_type
    (seq (optional kw_abstract) kw_new
         (optional (field type_parameters: type_parameters))
         (field parameters: formal_parameters)
         "=>" (field type: type)))

  ; A type predicate `x is T` and an `asserts` clause.
  (rule type_predicate
    (seq (field name: (choice identifier kw_this predefined_type)) kw_is (field type: type)))

  (rule asserts
    (seq kw_asserts (choice type_predicate identifier kw_this)))

  ; A template literal type `a${T}b`.
  (rule template_literal_type extras: none
    (seq backtick
         (repeat (choice template_type_substitution template_chars dollar))
         "`"))

  (rule template_type_substitution extras: all
    (seq "${" type "}"))

  ; Type parameters <T extends U = D, ...>.
  (rule type_parameters
    (seq "<" type_parameter (repeat (seq "," type_parameter)) (optional ",") ">"))

  ; Variance annotations `in` and `out` (`<in out T>`) and `const` lead the name;
  ; `out` alone may also be the parameter's name (`<out>`), the bare-name fallback.
  (rule type_parameter
    (seq (choice (seq (optional kw_const) (optional kw_in) (optional kw_out) (field name: identifier))
                 (field name: identifier))
         (optional (field constraint: constraint))
         (optional (seq "=" (field value: type)))))

  (rule constraint (seq (choice kw_extends ":") (field type: type)))

  ; Type arguments <T, U>.
  (rule type_arguments
    (seq "<" type (repeat (seq "," type)) (optional ",") ">")))
