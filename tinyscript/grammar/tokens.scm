(tinyparse version: "0.1")
(module tinyscript.tokens)
(grammar tokens
  start: program
  (token space (regex "[ \t\r\n]+"))
  (token line_comment (seq "//" (repeat (not "\n" any))))
  (token block_comment (seq "/*" (repeat (not "*/" any)) "*/"))
  (extras (trivia space) (trivia line_comment) (trivia block_comment))
  (token word (regex "[A-Za-z_$][A-Za-z0-9_$]*"))
  (token number (seq (regex "[0-9]+") (optional (seq "." (regex "[0-9]+")))))
  (token string
    (choice
      (seq "\"" (repeat (choice (seq "\\" (not "\n" any)) (regex "[^\"\\\\\n\r]"))) "\"")
      (seq "'" (repeat (choice (seq "\\" (not "\n" any)) (regex "[^'\\\\\n\r]"))) "'")))
  (token operator
    (choice "!==" "===" "==" "!=" "<=" ">=" "&&" "||" "++" "--" "+=" "-="
      "{" "}" "(" ")" "[" "]" "." "," ";" ":" "+" "-" "*" "/" "%" "=" "!" "<" ">" "?" "^" "|" "\\"))
  (rule program (seq (repeat (choice word number string operator)) EOF)))
