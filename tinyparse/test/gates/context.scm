; context.scm -- every context form in both places a generated parser emits it,
; for gate:cc-diff and gate:go-diff. A form around a pattern that calls no rule
; is emitted inline; one around a rule call is emitted in the rule's flat frame
; code. Each form appears both ways: `+` and `-` set and clear the flag `on'
; around a nested Item (flat), `<...>` and `[...]` around patterns that test it
; with no rule call (inline), `*` and `/` test it inline, and `#` tests it
; around a rule call (flat).

(tinyparse version: "0.1")

(module test.context)

(grammar context
  start: Source

  (token Space (regex "[ \t\r\n]+"))
  (token Word  (regex "[a-z]+"))

  (extras
    (trivia Space))

  (rule Source
    (seq (repeat Item) EOF))

  (rule Item
    (choice
      (seq "+" (with on: Item))
      (seq "-" (without on: Item))
      (with on: (seq "<" (if on: Word) ">"))
      (without on: (seq "[" (unless on: Word) "]"))
      (seq (if on: "*") Word)
      (seq (unless on: "/") Word)
      (if on: Marked)
      (unless on: Plain)
      Word))

  (rule Marked
    (seq "#" (field marked: Word)))

  (rule Plain
    (seq "#" "#" (field plain: Word))))
