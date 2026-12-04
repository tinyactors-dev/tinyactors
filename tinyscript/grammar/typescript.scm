; The upstream TypeScript grammar treats a bare ! literal as a postfix
; assertion. Use a lexical token so != and !== reach the equality rule.

(tinyparse version: "0.1")
(module tinyscript.typescript)
(extends std.typescript)

(grammar typescript
  start: program

  (token non_null_bang
    (not "!=" "!"))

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

  (hidden
    (override (rule update_expression
      (choice
        (seq (field operator: (choice "++" "--")) (field argument: unary_expression))
        (seq (field argument: postfix_expression)
             (optional (field operator: (choice "++" "--")))
             (repeat non_null_bang)))))))
