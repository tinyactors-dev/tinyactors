; async.scm — parse-time context flags: a word that is an operator inside one
; construct and a name everywhere else.
;
; In this small language, as in JavaScript, `await` is an operator inside an
; `async fn` and an ordinary name elsewhere. The difference decides what the
; bytes after it are: in an `async fn`, `await /r/g;` awaits the regular
; expression `/r/g`; in a plain `fn`, the same bytes divide a variable named
; `await` by `r` and then by `g`. The function that decides it can be any number
; of rules above the expression, and a function nested in it decides afresh.
;
; A context flag carries that decision down:
;
;   (with FLAG: X)      set FLAG while X matches
;   (without FLAG: X)   clear FLAG while X matches
;   (if FLAG: X)        match X only while FLAG is set
;   (unless FLAG: X)    match X only while FLAG is clear
;
; Every rule X calls sees the flag, until a nested `with` or `without` changes
; it, and the flag is restored when X ends. Here an `async fn` sets `async`
; around its body, a plain `fn` clears it, and the `await` operator is tried
; only while it is set. Where it is clear, `await` falls through to a Name, so
; the `/` after it is read as division.

(tinyparse version: "0.1")

(module examples.context.async)

(grammar async
  start: Source

  (token Space (regex "[ \t\r\n]+"))
  (token Name  (regex "[a-z]+"))

  ; `/` starts a regular expression where a value starts and divides after one.
  (token slash "/")
  (token Regex (regex "/[^/]*/[a-z]*"))
  (token Div   "/")
  (lex-goal value    slash: Regex)
  (lex-goal operator slash: Div)

  (extras
    (trivia Space))

  (rule Source
    (seq (repeat Function) EOF))

  (rule Function
    (choice
      (seq "async" "fn" (field name: Name) (with async: Body))
      (seq "fn" (field name: Name) (without async: Body))))

  (rule Body
    (seq "{" (repeat (choice Function Statement)) "}"))

  (rule Statement
    (seq Expr ";"))

  (rule Expr
    (seq Term (repeat (seq (goal operator slash) Term))))

  (rule Term
    (choice Await Primary))

  ; The operator exists only inside an `async fn`.
  (rule Await
    (if async: (seq "await" Term)))

  (rule Primary
    (goal value (choice slash Name))))
