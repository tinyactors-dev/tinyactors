; Tinyscript's extension of std.typescript: where a type assertion stands in
; the tree. std.typescript reads `x as T` and `x satisfies T` only around a
; whole expression and `<T>x` only before one. Tinyscript discards the types
; but must see every assertion's operand, also in initializers and call
; arguments, whose grammar uses assignment_expression directly. So an
; assertion is recorded at the operand: `as` and `satisfies` as suffixes of an
; update expression, `<T>x` as a prefix of a unary one. The compiler then
; applies TypeScript's relational precedence to each recorded boundary
; (`a + b as T` asserts `a + b`), which a parse at the operand cannot give, so
; this tree is the compiler's, not the language's.

(tinyparse version: "0.1")
(module tinyscript.typescript)
(extends std.typescript)

(grammar typescript
  start: program

  ; The expression is the JavaScript one: the assertions are below.
  (hidden (override (rule expression (choice assignment_expression))))
  (rule assertion_suffix
    (choice (seq kw_as (field type: (choice kw_const type)))
            (seq kw_satisfies (field type: type))))
  (override (rule type_assertion
    (seq (field type_arguments: type_arguments) (field expression: unary_expression))))
  (hidden (override (rule prefixed_unary_expression
    (choice type_assertion
      (seq (field operator: (choice "!" "~" unary_minus unary_plus kw_typeof kw_void kw_delete kw_await))
           (field argument: unary_expression))))))

  (hidden
    (override (rule update_expression
      (choice
        (seq (field operator: (choice "++" "--")) (field argument: unary_expression) (repeat assertion_suffix))
        (seq (field argument: postfix_expression)
             (optional (not line_break_next (field operator: postfix_operator)))
             (repeat (not line_break_next non_null_bang))
             (repeat assertion_suffix)))))))
