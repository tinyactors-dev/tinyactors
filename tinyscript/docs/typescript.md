# TypeScript in Tinyscript

Tinyscript compiles TypeScript by erasing its types: what remains is the
JavaScript that `tsc` emits for the same source, and it runs as that
JavaScript would. This page lists every TypeScript construct the corpus's
sources use, how often, and what Tinyscript does with each.

## How the table was made

- **Files.** The 584 TypeScript files of `corpus/upstream` and
  `corpus/programs` (declaration files left out). `spec/census.xq` lists the
  tree-sitter node kinds each file uses. Kinds that also occur in a sample of
  the vendored JavaScript are left out, so the table holds TypeScript's own.
- **Behaviour.** For each construct, a program that uses it in its usual
  positions was run twice: by Tinyscript (`tinyscript run main.ts`), and by
  Node on `tsc`'s output (TypeScript 6.0.2, `transpileModule`, target
  ES2022). *Erased* means both printed the same thing.
- **Corpus.** Every corpus program compiled from TypeScript gets past type
  erasure: in the recount of 148 programs at 50e257e7, no stop comes from a
  TypeScript construct.

## Constructs

Files: how many of the 584 files use the construct.

| Construct | Kinds | Files | Tinyscript |
|---|---|---:|---|
| Type annotations on variables, parameters, results, fields | `type_annotation`, `required_parameter` | 375 | erased |
| Predefined, literal, union, intersection, array and tuple types | `predefined_type`, `literal_type`, `union_type`, `intersection_type`, `array_type`, `tuple_type`, `rest_type`, `readonly_type`, `parenthesized_type` | 378 | erased |
| Type-only imports and exports, `import { type X }`, `export type *` | `import_statement/type`, `export_statement/type` | 313 | erased |
| Object types, property, method, call, construct and index signatures | `object_type`, `property_signature`, `method_signature`, `call_signature`, `index_signature` | 291 | erased |
| Generic types and type arguments, nested `>>` | `generic_type`, `type_arguments`, `nested_type_identifier` | 258 | erased |
| Type aliases | `type_alias_declaration` | 230 | erased |
| `x as T`, `x as const` | `as_expression` | 214 | erased, grouped as tsc groups it (`1 + 2 as T * 3` is `(1 + 2) * 3`) |
| Relative imports of `.ts` files | `import_statement/relative-ts`, `export_statement/relative-ts` | 133 | resolved as tsc resolves them |
| Type parameters, constraints and defaults, on functions, classes, aliases, methods and arrows (`<T,>`, `<in out T>`) | `type_parameters`, `type_parameter`, `constraint`, `default_type` | 105 | erased |
| `x satisfies T` | `satisfies_expression` | 97 | erased, grouped as `as` |
| Function and constructor types, `abstract new () => T` | `function_type` | 95 | erased |
| Interfaces, `extends`, getter and setter signatures, `export default interface` | `interface_declaration`, `extends_type_clause` | 81 | erased |
| Type predicates, `asserts v is T`, `asserts v`, `asserts this` | `type_predicate`, `type_predicate_annotation`, `asserts_annotation` | 70 | erased |
| Indexed access, `keyof`, `typeof` types | `lookup_type`, `index_type_query`, `type_query` | 67 | erased |
| `x!` | `non_null_expression` | 58 | erased, in reads, calls, optional chains and assignment targets (`x!.y = v`, `n! += 1`, `[n!] = v`) |
| Accessibility, `readonly`, `declare`, `override` and definite (`x!:`) class members | `accessibility_modifier`, `override_modifier` | 36 | erased |
| Conditional, mapped and template literal types, `infer U extends T` | `conditional_type`, `mapped_type_clause`, `infer_type`, `template_literal_type` | 32 | erased |
| Overload signatures, at a module's top, in a function and in a class | `function_signature` | 15 | erased |
| Parameter properties (`constructor(public a: number)`) | `parameter/property` | 10 | compiled to the field assignments tsc emits; in a derived class a `super()` that is not a statement of the constructor's body is a syntax error (tsc refuses it too) |
| `declare` (const, function, class, enum, module, namespace, global) | `ambient_declaration` | 9 | erased at a module's top level, exported or not; inside a block or a function a syntax error (tsc refuses it too) |
| `instantiation_expression` (`f<number>`) and type arguments on calls, `new` and tagged templates | `instantiation_expression` | 4 | erased |
| `implements` | `implements_clause` | 4 | erased |
| Enums, const enums, computed string member names | `enum_declaration` | 4 | compiled as tsc compiles them; what tsc refuses is a syntax error: a computed name that is not a literal, a member without an initializer after one that is not a constant number, a merged declaration whose first member has none |
| `this` types and `this` parameters | `this_type` | 3 | erased |
| `abstract` classes and members | | 1 | erased |
| A namespace of types only (`namespace T { export type X = … }`), nested or exported | `internal_module`, `module` | 0 | erased |
| `namespace N { … }` and `module N { … }` with values | `internal_module`, `module` | 2 | **refused**: "a namespace with values, which erasable TypeScript leaves out", as `--erasableSyntaxOnly` refuses it |
| `let x!: T` at a module's top level | | 0 | erased |
| `import x = require("m")`, `import A = N.B`, `export = x`, `export as namespace N` | `import_alias` | 0 | refused, each with its reason: forms that `--erasableSyntaxOnly` also refuses, or a declaration file's |

Contextual keywords (`type`, `namespace`, `module`, `declare`,
`abstract`, `readonly`, `override`, `is`, `infer`, `keyof`, `asserts`,
`satisfies`) work as names of variables, object properties, class fields
and type members. Triple-slash directives are comments.

Decorators on classes and their members (`@d class C`) and `accessor`
fields are JavaScript proposals, compiled as the decorators proposal
specifies.

## Gaps

A namespace with values compiles to an object in tsc's emit (merged into a
function or class of the same name): `setupAgent` in
`c-stately-agent/src/setup-agent.ts` merges a function with a namespace.
`--erasableSyntaxOnly` refuses it, and Tinyscript does too.
