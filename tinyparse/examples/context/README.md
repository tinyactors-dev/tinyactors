# context: let an enclosing function decide what a word is

`async.scm` parses functions of a small language in which, as in JavaScript,
`await` is an operator inside an `async fn` and an ordinary name everywhere
else. The bytes `await /r/g;` await a regular expression in an `async fn` and
divide a variable named `await` twice in any other. The function that decides
can be any number of rules above the expression, and a function nested in it
decides again. The grammar carries the decision in a
[context flag](../../docs/reference/grammar.md#context-flags):
`(with async: …)` and `(without async: …)` set and clear it around a function's
body, and `(if async: …)` tries the operator only where it is set.
[Lex tokens that depend on context](../../docs/how-to/context-sensitive-lexing.md#let-an-enclosing-construct-decide)
covers when to use it.

## Prerequisites

Run the commands from the `tinyparse/` directory with `tinyparse` on your
`PATH`, as [Examples](../README.md) describes.

## Run it

Parse a plain function, then an async one with a plain one inside it:

```sh
printf 'fn plain { await / r / g; }\nasync fn fetch { await /r/g; fn inner { await / r; } }\n' |
  tinyparse run examples/context/async.scm --input - --dump-tree
```

In `plain` and `inner`, `await` is a `Name` and each `/` a `Div`. In `fetch`,
the statement is an `Await` whose operand is the `Regex` `/r/g`:

```text
      Statement [45-56] [1,17]-[1,28]
        Expr [45-55] [1,17]-[1,27]
          Term [45-55] [1,17]-[1,27]
            Await [45-55] [1,17]-[1,27]
              await [45-50] [1,17]-[1,22]
              Space [50-51] [1,22]-[1,23]
              Term [51-55] [1,23]-[1,27]
                Primary [51-55] [1,23]-[1,27]
                  Regex [51-55] [1,23]-[1,27]
```

## Limits

- `await` outside an `async fn` followed by a name, as in `fn f { await x; }`,
  is a syntax error: there `await` is a name, and two names in a row are no
  expression.
- Keywords are literals, so `fnord` starts with the keyword `fn`; the grammar
  reserves no words.
