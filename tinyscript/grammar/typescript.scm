; Tinyscript's extension of std.typescript: how a type assertion stands in
; the tree. TypeScript reads `x as T` and `x satisfies T` at the relational
; operators' precedence, and an operator that binds tighter after one takes the
; assertion as its left operand: `1 + 2 as T * 3` is `(1 + 2) * 3`, as tsc
; emits it. So an assertion is a suffix in a relational expression, followed by
; the tighter operators in precedence order (`**`, then `*`, `+` and `<<`, each
; with its own right operand); folded left to right, they group as TypeScript
; does. The suffix carries no value: the compiler erases it. `<T>x` is a prefix
; of a unary expression. This tree is the compiler's, not the language's.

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
      (seq (field operator: (choice "!" "~" unary_minus unary_plus kw_typeof kw_void kw_delete (if await: kw_await)))
           (field argument: unary_expression))))))

  (hidden
    (override (rule update_expression
      (choice
        (seq (field operator: (choice "++" "--")) (field argument: unary_expression))
        (seq (field argument: postfix_expression)
             (optional (not line_break_next (field operator: postfix_operator)))
             (repeat (not line_break_next non_null_bang)))))))

  (hidden
    (override (rule relational_expression
      (seq (field left: shift_expression)
           (repeat (choice
                     (seq (field operator: (choice "<=" ">=" "<" ">" kw_instanceof kw_in))
                          (field right: shift_expression))
                     (seq assertion_suffix
                          (optional (seq (field operator: "**") (field right: exponent_expression)))
                          (repeat (seq (field operator: (choice "*" "%" (goal div slash)))
                                       (field right: exponent_expression)))
                          (repeat (not update_operator_next
                                       (seq (field operator: (choice "+" "-"))
                                            (field right: multiplicative_expression))))
                          (repeat (seq (field operator: (choice "<<" ">>>" ">>"))
                                       (field right: additive_expression))))))))))
)
