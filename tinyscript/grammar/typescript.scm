; The upstream TypeScript grammar treats a bare ! literal as a postfix
; assertion. Use a lexical token so != and !== reach the equality rule.

(tinyparse version: "0.1")
(module tinyscript.typescript)
(extends std.typescript)

(grammar typescript
  start: program

  (token non_null_bang
    (not "!=" "!"))

  ; A standalone instantiation must end before a new value on the
  ; same line. Without this guard, the call tail takes the first two
  ; operands of a relational expression such as x < y > z.
  (token instantiation_end
    (not (seq ">"
              (repeat (choice (regex "[ \\x09\\x0B\\x0C\\x83]")
                              (seq "/*" (repeat (not (choice "*/" "\n" "\r" (regex "\\xE2\\x80[\\xA8\\xA9]")) any)) "*/")))
              (choice
                (not (choice
                       (not (seq "in" (regex "[A-Za-z0-9_$\\x80-\\x81]")) "in")
                       (not (seq "instanceof" (regex "[A-Za-z0-9_$\\x80-\\x81]")) "instanceof")
                       (not (seq "as" (regex "[A-Za-z0-9_$\\x80-\\x81]")) "as")
                       (not (seq "satisfies" (regex "[A-Za-z0-9_$\\x80-\\x81]")) "satisfies"))
                     (choice (regex "[A-Za-z0-9_$\\x80\\x81]") "\\u"))
                "'" "\"" "{" "[" "~" "+" "-" "<" ">" (not "!=" "!") (regex "[.][0-9]")))
         ">"))
  (override (rule type_arguments_instantiation
    (seq "<" type (repeat (seq "," type)) (optional ",") instantiation_end)))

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
