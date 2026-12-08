# Compiler and runtime profile for Phase p7

Native Tinyscript at `0d0a28bceb69` retires fewer Callgrind instructions than the vendored
QuickJS-ng on four of the seven real npm libraries and on `orders.js`. It retires 31 % to 41 %
more on zod, semver, yaml and xstate. On those four, most of the gap is in calls and the generic
intrinsic path, not in the compiled code. Every call fills a frame padded to the module-wide
`program->arity` (16 or 17 parameters in these bundles). Hot intrinsics such as constructors,
generators, `ITER_MAKE` and a missed field read go through a stack-copying slow step that costs
340 to 550 instructions each. So `p7-calling-convention` should land first. It is the packet whose
work removes the measured cost on all four libraries that trail.

This report gives the measured numbers (wall clock and Callgrind, one warm call of `main()` per
library), the hottest functions per workload, where `ta_run_bc` spends its instructions, why zod,
preact and marked crept up during Phase p5, and what each of the three compiler packets can
save, with the code that each saving changes.

## Tinyscript trails on zod, semver, yaml and xstate

Instructions are the instructions Callgrind counts as retired (Ir below) inside one warm call of `main()`, after one warm-up call, in a
realm opened once (the bundle's top level runs once, outside the count). Wall clock is the median
of 11 warm calls. Both engines run the same esbuild bundle and return the same number. QuickJS-ng
is the vendored copy in `tinyactors-core/third_party/quickjs-ng`, built `-O2` with the pinned clang
22, as `mise run bench` builds it. `orders.js` runs `bench/profiles.c`'s `repeated` profile (load,
then `main(seed)` and `summary()` for seeds 1 to 50). Its Callgrind count covers the 50 calls,
and its wall clock includes the load.

| Workload | Tinyscript Ir | QuickJS-ng Ir | Ir ratio (TS/QJS) | Tinyscript ms | QuickJS-ng ms | Speed (QJS/TS) |
|---|---:|---:|---:|---:|---:|---:|
| zod 4.6.7, 100 orders | 32,484,835 | 23,117,163 | 1.41 | 2.93 | 2.77 | 0.94x |
| valibot 1.6.0, 100 orders | 15,290,981 | 15,420,595 | 0.99 | 1.27 | 1.41 | 1.11x |
| preact 11.3.0 SSR, 20 tables | 169,842,198 | 189,167,607 | 0.90 | 14.23 | 17.02 | 1.20x |
| marked 18.4.1, 25 documents | 119,917,399 | 171,097,522 | 0.70 | 12.41 | 15.69 | 1.26x |
| semver 7.8.6, 250 ranges | 254,371,559 | 194,194,784 | 1.31 | 21.28 | 17.43 | 0.82x |
| diff 8.0.4, 25 order logs | 269,673,296 | 362,290,013 | 0.74 | 20.28 | 26.77 | 1.32x |
| yaml 2.9.1, 30 configs | 433,451,018 | 315,546,508 | 1.37 | 41.36 | 35.31 | 0.85x |
| xstate 6.0.0-beta.8, 40 checkouts | 314,228,504 | 227,507,628 | 1.38 | 42.29 | 34.01 | 0.80x |
| `orders.js`, repeated | 2,641,292,639 | 2,981,697,808 | 0.89 | 52.22 | 53.08 | 1.02x |

The other two `orders.js` profiles take 6.41 ms against 2.19 ms (`once`, which compiling
dominates) and 103.8 ms against 147.8 ms (`sessions`). The eighteen microbenchmarks of
`mise run bench` still run 1.51x (closures) to 7.79x (recent) faster than QuickJS-ng.

Compiling is reported separately. It is 22 to 120 ms for these bundles, against 0.4 to 8.5 ms for
QuickJS-ng. Compiling yaml retires 736 M instructions. Of those, `ta_build_dispatch` takes 34.8 %,
`ta_collect_bc_positions` 8.3 % self, `ta_ir_share_boxes` 4.0 %, and `ta_node_at` 3.1 %, called
almost entirely from `ta_inferred` ([binding.c:814-825](../../src/binding.c)).

The wasm-host and quickjs-wasi rows were not measured for this report.

## Where the instructions go

Self instructions by category, in percent of each workload's total (a function counts in the
first category whose name pattern matches):

| Category | zod | valibot | preact | marked | semver | diff | yaml | xstate | orders |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ta_run_bc` dispatch and inline opcodes | 44.5 | 51.6 | 42.1 | 30.0 | 38.9 | 58.5 | 40.7 | 32.0 | 27.5 |
| property and shape access | 21.6 | 17.2 | 10.6 | 14.7 | 18.1 | 11.1 | 18.0 | 27.2 | 7.7 |
| frame setup and call machinery | 8.0 | 3.6 | 3.6 | 7.4 | 9.1 | 4.7 | 8.5 | 11.5 | 10.9 |
| slow intrinsic step (generic stack path) | 2.9 | 3.7 | 6.2 | 2.7 | 6.1 | 5.4 | 6.7 | 7.1 | 7.0 |
| garbage collection and heap | 9.3 | 5.5 | 8.7 | 1.4 | 1.9 | 2.3 | 5.6 | 4.5 | 9.7 |
| generators, iterators and drivers | 3.0 | 4.7 | 1.8 | 0.6 | 4.1 | 4.2 | 8.1 | 3.8 | 12.0 |
| RegExp | 2.5 | 3.5 | 7.2 | 28.4 | 7.4 | 4.1 | 2.0 | 0.0 | 3.5 |
| strings | 2.9 | 2.6 | 10.0 | 7.5 | 5.6 | 1.4 | 5.0 | 2.2 | 8.1 |
| object construction and literals | 0.5 | 0.4 | 0.7 | 1.8 | 2.4 | 3.0 | 1.4 | 1.9 | 2.0 |
| other | 4.9 | 7.2 | 9.1 | 5.6 | 6.4 | 5.4 | 3.8 | 9.9 | 11.6 |

`ta_run_bc`'s direct callees, inclusive, where a slow path leaves the run loop:

| Callee of `ta_run_bc` | zod | semver | yaml | xstate | orders |
|---|---:|---:|---:|---:|---:|
| `ta_bc_intrinsic_slow` | 20.3 | 15.6 | 21.6 | 35.7 | 29.7 |
| `ta_bc_dispatch_slow` | 6.6 | 17.0 | 13.6 | 15.3 | 11.5 |
| `ta_bc_record_read` | 7.3 | 3.0 | 11.3 | 7.9 | 0.5 |
| `ta_record_write_plain` | 4.3 | 7.1 | 1.9 | 3.5 | |
| `ta_unreachable` (driver resume) | 0.5 | | | | 15.1 |

### A bytecode instruction costs 92 to 224 Callgrind instructions

The loop head of `ta_run_bc` (the `ip->cost` fetch at [interpreter.c:3734](../../src/interpreter.c)
runs once per bytecode instruction) counts the instructions that ran:

| | zod | valibot | preact | marked | semver | diff | yaml | xstate | orders |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| bytecode instructions | 241,302 | 137,206 | 1,529,049 | 552,551 | 1,520,460 | 2,943,329 | 2,724,796 | 1,800,680 | 11,810,375 |
| Ir per bytecode instruction | 135 | 111 | 111 | 217 | 167 | 92 | 159 | 175 | 224 |
| loop head and code Callgrind cannot place on a line, % | 15.4 | 18.0 | 16.3 | 9.8 | 12.7 | 20.9 | 13.0 | 11.4 | 9.3 |
| `DISPATCH_CALL` case, self, % | 6.5 | 7.3 | 6.8 | 5.9 | 4.8 | 6.8 | 6.3 | 5.0 | 2.6 |
| `VALUE_READ_FIELD` case, self, % | 4.2 | | | 2.8 | 2.9 | | 2.1 | 1.5 | 0.9 |

The cheap opcodes are not the problem. The cost per instruction is high because about one
instruction in ten leaves the loop for a slow path that costs hundreds of instructions. Fewer
`mov`, `pack_word` and `jmp` instructions (together 20 % to 25 % of the static code, below) save
the loop head's share and little else.

Static opcode mix of the bundles' code (from `tinyscript inspect`):

| | zod | semver | yaml | xstate |
|---|---:|---:|---:|---:|
| `mov` | 9.2 % | 8.0 % | 11.0 % | 12.8 % |
| `value_read_field` | 8.7 % | 7.7 % | 8.8 % | 7.6 % |
| `dispatch_call` | 7.2 % | 7.1 % | 7.2 % | 6.3 % |
| `jmp` | 6.4 % | 5.5 % | 7.8 % | 8.6 % |
| `pack_word` | 5.6 % | 5.3 % | 4.8 % | 4.5 % |
| `call_intrinsic` | 4.5 % | 8.1 % | 4.8 % | 4.4 % |
| mean registers per function | 32.6 | 37.5 | 42.5 | 37.2 |
| lowest register a function writes (most common) | r21 | r20 | r20 | r20 |

The last row is the calling convention's padding. Registers r0 to r19 (r20 in zod) hold the
receiver, `program->arity` parameter slots, the callee, `new.target` and the argument count
([compiler.c:897-917](../../src/compiler.c)). So the arity is 16 in these bundles (17 in zod),
even though most of their functions take one to three parameters.

### The slow intrinsics that run most

Counted with a probe in `ta_bc_intrinsic_slow`, in one warm call:

| Workload | Slow intrinsic calls | Most frequent |
|---|---:|---|
| zod | 18,300 | `ITER_MAKE` 900, `VALUE_READ_FIELD` 783, `VALUE_UPDATE` 375, `CALL_NATIVE_FRAME` 350 |
| semver | 117,060 | `CONSTRUCT_WITH_TARGET` 11,400, `CONSTRUCT_RESULT` 11,400, `VALUE_NUMERIC_PLUS` 11,200, `STRING_COERCE` 11,200 |
| yaml | 233,984 | `GENERATOR_START` 22,890, `GENERATOR_RETURN` 22,890, `GENERATOR_DELEGATE` 14,220, `VALUE_UPDATE` 7,140 |
| xstate | 205,058 | `ITER_MAKE` 19,494, `VALUE_READ_FIELD` 18,156, `ARRAY_APPEND` 11,132, `LINKED_CALL_FRAME` 5,464 |
| preact | 103,299 | `OBJECT_PROTOTYPE` 11,040, `VALUE_UPDATE` 9,080, `OWN_ENUMERABLE` 7,460, `OBJECT_KEYS` 5,520 |
| diff | 108,818 | `PROPERTY_WRITE` 30,387, `OBJECT_PROTOTYPE` 15,175 |

Every one copies its arguments to the value stack, sets `frame->position`, and goes through
`ta_step_intrinsic`'s switch ([interpreter.c:3099-3140](../../src/interpreter.c)). That is
340 Ir (semver) to 550 Ir (xstate) per call, the callee's work included.

## Top 15 functions by self instructions

### zod

| # | Function | Ir | % |
|---:|---|---:|---:|
| 1 | `ta_run_bc` | 14,449,949 | 44.48 |
| 2 | `ta_bc_record_read` | 1,518,310 | 4.67 |
| 3 | `ta_heap_copy_out` | 951,445 | 2.93 |
| 4 | `ta_trace_reachable` | 794,931 | 2.45 |
| 5 | `ta_map_get` | 557,605 | 1.72 |
| 6 | `ta_run_fast_bc` | 537,700 | 1.66 |
| 7 | `ta_bc_linked_guest` | 520,300 | 1.60 |
| 8 | `ta_call_window` | 516,337 | 1.59 |
| 9 | `ta_bc_intrinsic_slow` | 497,801 | 1.53 |
| 10 | `ta_mark_typed` | 440,125 | 1.35 |
| 11 | `ta_record_own` | 432,348 | 1.33 |
| 12 | `ta_chain_find` | 428,861 | 1.32 |
| 13 | `ta_start_frame` | 422,908 | 1.30 |
| 14 | `ta_regexp_run` | 411,475 | 1.27 |
| 15 | `ta_equal_units` | 395,463 | 1.22 |

Inclusive: `ta_bc_intrinsic_slow` 20.3 %, of which `ta_collect_under_pressure` is 9.8 % (eight
collections in one call of 100 parses), `ta_vm_property_on` 2.5 %. `ta_bc_dispatch_slow` 6.6 %.

### semver

| # | Function | Ir | % |
|---:|---|---:|---:|
| 1 | `ta_run_bc` | 99,024,574 | 38.93 |
| 2 | `ta_run_fast_bc` | 9,953,700 | 3.91 |
| 3 | `ta_start_frame` | 8,006,856 | 3.15 |
| 4 | `ta_record_write_plain` | 6,735,290 | 2.65 |
| 5 | `ta_regexp_run` | 6,659,900 | 2.62 |
| 6 | `ta_bc_intrinsic_slow` | 6,582,230 | 2.59 |
| 7 | `ta_bc_record_read` | 6,107,166 | 2.40 |
| 8 | `ta_call_window` | 4,833,577 | 1.90 |
| 9 | `ta_step_intrinsic` | 4,372,638 | 1.72 |
| 10 | `ta_cached_function_record` | 4,354,350 | 1.71 |
| 11 | `ta_map_get` | 3,811,908 | 1.50 |
| 12 | `ta_put_data_field` | 3,624,958 | 1.43 |
| 13 | `ta_shape_step_to` | 3,573,708 | 1.40 |
| 14 | `ta_string_view_beyond` | 3,104,078 | 1.22 |
| 15 | `ta_record_own` | 2,928,666 | 1.15 |

Inclusive: `ta_bc_dispatch_slow` 17.0 %, nearly all `ta_call_native`, `ta_call_window` and
`ta_invoke_text_method`. `String.prototype.match` with a RegExp alone is 9.6 %
(`ta_regexp_builtin_exec` 7.7 %). `ta_construct_receiver` is 4.7 % (`new SemVer`, `new Comparator`,
`new Range`: `ta_constructor_prototype` 2.1 %, `ta_constructs` 1.3 %). `ta_record_write_plain`
is 7.1 %: constructors adding fields one shape step at a time (`ta_put_data_field`,
`ta_shape_step_to`).

### yaml

| # | Function | Ir | % |
|---:|---|---:|---:|
| 1 | `ta_run_bc` | 176,480,163 | 40.72 |
| 2 | `ta_bc_record_read` | 15,702,667 | 3.62 |
| 3 | `ta_copy_long` | 11,580,621 | 2.67 |
| 4 | `ta_bc_dispatch_slow` | 11,561,851 | 2.67 |
| 5 | `ta_bc_intrinsic_slow` | 11,436,801 | 2.64 |
| 6 | `ta_bc_strings_equal` | 11,389,080 | 2.63 |
| 7 | `ta_run_fast_bc` | 10,901,640 | 2.52 |
| 8 | `ta_step_intrinsic` | 10,571,618 | 2.44 |
| 9 | `ta_compute_property_key` | 9,827,358 | 2.27 |
| 10 | `ta_chain_find` | 9,157,117 | 2.11 |
| 11 | `ta_call_window` | 8,843,592 | 2.04 |
| 12 | `ta_generator_resume` | 7,747,740 | 1.79 |
| 13 | `ta_start_frame` | 6,918,567 | 1.60 |
| 14 | `ta_record_own` | 6,670,975 | 1.54 |
| 15 | `ta_map_get` | 6,125,453 | 1.41 |

Inclusive: `ta_effect` 7.9 %, of which generator start, return, delegate and yield are 5.3 %
(yaml's lexer and composer are generators, `yield*` included). `ta_bc_record_read` is 11.3 %:
`ta_bc_cache_slow_result` 2.5 %, `ta_chain_lookup` 2.2 %, `ta_compute_property_key` 1.9 %. These
are reads of methods on prototypes and of computed keys that the record-read cache misses.
`ta_collect_under_pressure` is 3.5 %.

### xstate

| # | Function | Ir | % |
|---:|---|---:|---:|
| 1 | `ta_run_bc` | 100,416,651 | 31.96 |
| 2 | `ta_call_window` | 13,084,675 | 4.16 |
| 3 | `ta_bc_intrinsic_slow` | 12,567,340 | 4.00 |
| 4 | `ta_chain_find` | 11,501,627 | 3.66 |
| 5 | `ta_map_get` | 9,334,294 | 2.97 |
| 6 | `ta_bc_record_read` | 8,566,302 | 2.73 |
| 7 | `ta_parent_ref` | 8,452,683 | 2.69 |
| 8 | `ta_record_own` | 7,581,208 | 2.41 |
| 9 | `ta_step_intrinsic` | 6,820,406 | 2.17 |
| 10 | `ta_property_access_plan` | 6,799,790 | 2.16 |
| 11 | `ta_start_frame` | 6,751,718 | 2.15 |
| 12 | `ta_bc_dispatch_slow` | 6,324,150 | 2.01 |
| 13 | `ta_compute_property_key` | 5,291,139 | 1.68 |
| 14 | `ta_heap_copy_out` | 4,174,843 | 1.33 |
| 15 | `ta_iterator_make` | 3,906,106 | 1.24 |

Inclusive: `ta_vm_property_on` (the `VALUE_READ_FIELD` and `PROPERTY_READ` slow paths, through
`ta_property_access_plan`) is 9.1 %. `ta_collect_under_pressure` is 4.3 %, `ta_object_spread`
2.1 %, and `ITER_MAKE` with `ta_iter_instruction` 2.5 %.

### `orders.js` (repeated)

| # | Function | Ir | % |
|---:|---|---:|---:|
| 1 | `ta_run_bc` | 725,897,715 | 27.48 |
| 2 | `ta_call_window` | 94,080,685 | 3.56 |
| 3 | `ta_bc_intrinsic_slow` | 92,526,910 | 3.50 |
| 4 | `ta_start_frame` | 70,796,355 | 2.68 |
| 5 | `ta_heap_copy_out` | 57,254,945 | 2.17 |
| 6 | `ta_copy_long` | 55,907,300 | 2.12 |
| 7 | `ta_step_intrinsic` | 50,686,830 | 1.92 |
| 8 | `ta_bc_dispatch_slow` | 47,045,805 | 1.78 |
| 9 | `ta_json_quote` | 38,912,275 | 1.47 |
| 10 | `ta_regexp_run` | 38,880,085 | 1.47 |
| 11 | `ta_mark_typed` | 35,080,905 | 1.33 |
| 12 | `ta_driver_resume` | 31,765,570 | 1.20 |
| 13 | `ta_map_get` | 31,236,260 | 1.18 |
| 14 | `ta_bc_string_add` | 29,764,470 | 1.13 |
| 15 | `ta_heap_root` | 29,732,780 | 1.13 |

Inclusive: the async generator and promise driver (`ta_driver_resume` through `ta_unreachable`)
is 13.7 %, `ta_collect_under_pressure` 8.6 % (6.0 % from intrinsics, 2.6 % from the driver),
`ta_parse_json` 3.5 %, and `ta_call_native` from intrinsics 4.5 %. `ta_start_frame` runs 309,405
times, more often than any other workload's.

## Why zod, preact and marked crept up in Phase p5

The same harness linked against `0882661e`, the last commit before Phase p5, gives:

| Workload | `0882661e` Ir | `0d0a28bc` Ir | Change |
|---|---:|---:|---:|
| zod | 31,876,402 | 32,484,835 | +1.91 % |
| preact | 167,614,230 | 169,842,198 | +1.33 % |
| marked | 117,894,178 | 119,917,399 | +1.72 % |
| valibot | 15,423,620 | 15,290,981 | −0.86 % |
| semver | 257,972,546 | 254,371,559 | −1.40 % |
| diff | 267,790,889 | 269,673,296 | +0.70 % |
| yaml | 419,651,335 | 433,451,018 | +3.29 % |
| xstate | 285,598,925 | 314,228,504 | +10.02 % |

These workloads differ in their data from the site's (zod's payloads, preact's table), so the
percentages differ a little from the ones `db562da29` recorded (+2.2, +1.5, +1.4). They point the
same way. yaml and xstate crept up more than the three named, and the cause is the same.

The cause is the call path from a bytecode built-in to a guest callback. Phase p5 moved the
callback built-ins (array visitors, `Object.keys` and `forEach` paths, iteration and generators)
from C drivers into `builtins/*.ts`, compiled into `ta_builtins_module`. A call into such a
built-in enters it through `ta_call_builtin_bc` ([builtins.c:17-21](../../src/builtins.c)). That
switches `state->module` and starts the frame with the generic `ta_start_frame`
([interpreter.c:169-190](../../src/interpreter.c)), which copies `type->count` slots from the
value stack and zeroes the rest of the roots. The built-in's own `DISPATCH_CALL` of the guest
callback cannot take the program's inline frame push at
[interpreter.c:5293-5370](../../src/interpreter.c), which needs the running module's
`plain_dispatch`. It goes to `ta_bc_linked_guest`
([interpreter.c:3656-3680](../../src/interpreter.c)) instead. Where that refuses (a call from
another realm, a slot outside the program's table, more arguments than the program's arity), the
call falls to `ta_bc_dispatch_slow` ([interpreter.c:3472](../../src/interpreter.c)), then
`ta_dispatch_padded`, then `ta_start_frame_padded`
([interpreter.c:2306-2338](../../src/interpreter.c)), which writes `undefined` into every padding
slot up to the program's arity. The counts below show the slow route is taken. Which of the
refusals fires at each call was not traced.

The call counts show it:

| | zod | preact | marked | xstate | yaml |
|---|---|---|---|---|---|
| `ta_start_frame` calls | 3,748 → 4,828 | 5,637 → 6,785 | 5,515 (same) | 28,764 → 48,924 | 31,524 → 48,080 |
| `ta_bc_intrinsic_slow` calls | 13,676 → 18,300 | 98,273 → 103,299 | 21,428 → 30,045 | 158,809 → 205,058 | 217,491 → 233,984 |
| `ta_bc_dispatch_slow` calls | | 8,467 → 9,723 | | 45,463 → 55,084 | 98,279 → 112,450 |
| `ta_visit_next` (the retired C driver) | | 1,960 → 0 | | 12,954 → 0 | 16,560 → 0 |

In xstate at `0d0a28bc`, 9,621 of `ta_start_frame`'s calls come from `ta_bc_dispatch_slow` and
7,429 from `ta_call_builtin_bc`. Neither caller existed at `0882661e`. In marked, the increase is
8,617 more slow intrinsics. These are the array element and `ITER_STEP` steps that `arr_native`
and the array leaves now take as intrinsics, plus `ta_json_leaf` and `ta_regexp_leaf` (650 calls
each, new).

The fix belongs in `p7-calling-convention`:

1. A `DISPATCH_CALL` inside `ta_builtins_module` of a program function pushes the callee's frame
   inline, with its exact arity, in every case `ta_bc_linked_guest` refuses today. It never goes
   through `ta_bc_dispatch_slow` and the padded frame.
2. `ta_call_builtin_bc` starts its frame with the exact arity of the built-in's entry, with no
   copy through the value stack.

Together these remove the `ta_bc_dispatch_slow` and `ta_start_frame` rows of the table above. By
the deltas measured, that is about 1 % of zod, preact and marked, and 5 % to 7 % of xstate.

## What each packet saves

The savings below are estimates. Each is the measured Ir of the code a packet changes or
removes, times the share of it the packet can remove, which is stated each time. Treat them as
budgets to check with `mise run callgrind:compare` and this report's harness, not as results.

### 1. `p7-calling-convention`: the largest saving, land first

The measured costs it removes:

- **Padding to the module-wide arity.** `program->arity` is the largest parameter count of any
  function, at least four with dynamic visitors ([compiler.c:897-917](../../src/compiler.c)). It
  is 16 or 17 here. Every frame push writes `undefined` into each slot from `supplied` to `arity`
  ([interpreter.c:5351](../../src/interpreter.c), [3703](../../src/interpreter.c),
  [3020](../../src/interpreter.c), [2325](../../src/interpreter.c)) and zeroes every root after
  them ([interpreter.c:184](../../src/interpreter.c), [2330](../../src/interpreter.c),
  [5355](../../src/interpreter.c)). Each frame is 20 slots wider than its function needs, which
  also widens what the collector scans. Exact-arity frames remove about 15 stores per call and
  shrink `frame_width` by the same.
- **Slow dispatch.** `ta_bc_dispatch_slow` is 6.6 % (zod), 17.0 % (semver), 13.6 % (yaml) and
  15.3 % (xstate) inclusive. It includes the built-in to guest path above and calls to natives
  through `ta_call_native`, `ta_call_window` and `ta_invoke_native`, whose route is found on every
  call. A monomorphic call-site cache that remembers the resolved route (guest function, native
  id, or built-in entry) skips the route search. The native's own work stays, so this packet
  removes about half of that 7 % to 17 % at most.
- **Closures resolved per call.** The inline `DISPATCH_CALL` looks up a closure's slot with
  `ta_session_object_at` on every call ([interpreter.c:5304](../../src/interpreter.c)). That is
  97,020 calls in semver and 299,761 in yaml. A call-site cache keyed by the closure's handle
  skips it.
- **Constructors and generators as frames.** `CONSTRUCT_WITH_TARGET` and `CONSTRUCT_RESULT`
  (22,800 slow intrinsics in semver, 5.1 % with `ta_construct_receiver`) and
  `GENERATOR_START`, `GENERATOR_RETURN` and `GENERATOR_DELEGATE` (60,000 in yaml, 5.3 %) all go
  through `ta_bc_intrinsic_slow` ([interpreter.c:5221-5242](../../src/interpreter.c)). Giving
  `new C(...)` of a known class and a generator's start, resume and return their own frame entry,
  with the prototype cached at the call site, removes the stack copy and switch.
- **Property inline caches**, which this packet's brief owns. Two kinds of read miss today.
  `VALUE_READ_FIELD`'s inline layout cache ([interpreter.c:4263-4300](../../src/interpreter.c))
  answers only own shaped fields: 18,156 slow reads in xstate, 783 in zod, through
  `ta_property_access_plan` (9.1 % of xstate). `ta_bc_record_read`'s chain and computed-key reads
  are 11.3 % of yaml and 7.3 % of zod. A per-site cache for a prototype's method (receiver
  layout, holder layout and slot, checked by the layout epoch already in `layout_fields`) answers
  these without `ta_chain_lookup` or `ta_compute_property_key`. It must live in per-program or
  executor-shared slots so idle session bytes stay at zero (g-memory).

Expected saving, as a share of today's Ir:

| Workload | Calls and frames | Property caches | Total |
|---|---:|---:|---:|
| zod | 4–6 % | 4–6 % | 8–12 % |
| semver | 10–14 % | 2–3 % | 12–17 % |
| yaml | 8–11 % | 6–8 % | 14–19 % |
| xstate | 9–13 % | 6–8 % | 15–21 % |
| preact | 3–5 % | 2–3 % | 5–8 % |
| marked | 3–5 % | 2–3 % | 5–8 % |
| valibot | 2–3 % | 3–4 % | 5–7 % |
| diff | 3–5 % | 1–2 % | 4–7 % |
| `orders.js` | 8–12 % | 1 % | 9–13 % |

The packet alone does not close the gap on zod, yaml or xstate (QuickJS-ng is 27 % to 29 % lower
there). It does close semver's and most of the others'.

### 2. `p7-temp-locals-and-opt`: fewer instructions and smaller frames

What the compiler does today:

- **Optimization.** `ta_ir_optimize` ([ir-opt.c:1104-1115](../../src/ir-opt.c)) runs local
  rewrites, one constant propagation (`ta_ir_const_prop`, [ir-opt.c:589](../../src/ir-opt.c)),
  dead stores ([ir-opt.c:739](../../src/ir-opt.c)), TDZ removal, loop rotation
  ([ir-opt.c:916](../../src/ir-opt.c)), and, after representation, box sharing within a block
  (`ta_ir_share_boxes`, [ir-opt.c:1063](../../src/ir-opt.c)). There is no SCCP, GVN, LICM, or
  cross-block box elimination.
- **Temporary locals.** `ta_tree_take_temporary` ([lower-tree.c:672-690](../../src/lower-tree.c))
  reuses a spare slot only of the same type, from a list of 256
  ([compiler-internal.h:328](../../src/compiler-internal.h)). Otherwise it appends a local, up to
  `TA_MAX_LOCALS` 4096 ([internal.h:86](../../src/internal.h)).
- **Registers.** The emitter's temporaries are a stack (`ta_bc_alloc_temp`,
  [emit-bc.c:180-189](../../src/emit-bc.c), reset to `saved_temp` at each block end). A temporary
  never shares a register with a dead local, so functions average 33 to 43 registers.
- **Re-lowering.** A function whose Math guard fails is lowered again from the start
  (`ta_tree_math_guard`, [lower-tree.c:1184-1198](../../src/lower-tree.c)), as is one whose
  binding widens (`ta_tree_widen`, [lower-tree.c:435](../../src/lower-tree.c)).
- **Root-descent walks.** `ta_node_at` descends from the tree's root for each lookup
  ([place.c:102-130](../../src/place.c)). It is called from `ta_inferred`
  ([binding.c:814-825](../../src/binding.c)), from class planning
  ([binding.c:1208-1210](../../src/binding.c)), and through resolve's own copy
  ([resolve.c:388](../../src/resolve.c), [554](../../src/resolve.c), [661](../../src/resolve.c),
  [757](../../src/resolve.c)).

Run-time savings. Moves, `pack_word` and jumps are 20 % to 25 % of the static code. Liveness
register allocation and copy coalescing would remove roughly a third of the moves and the
`pack_word` pairs that box a value only to unbox it in the next block. At the measured loop-head
share (10 % to 21 %) and with these opcodes' own cheap cases, that is 2 % to 4 % of Ir. Smaller
frames save another 1 % to 2 % in root zeroing and collector scans. Lowering for-of over a value
known to be an array to an index loop removes `ITER_MAKE` and the iterator object. That is 19,494
slow intrinsics in xstate, about 3 % with `ta_iterator_make`, and 900 in zod. Template parts
already known to be strings skip `STRING_COERCE` (11,200 in semver,
[lower-tree-expression.c:4066-4080](../../src/lower-tree-expression.c)), and unary plus on a
known number skips `VALUE_NUMERIC_PLUS` (11,200 in semver,
[lower-tree-expression.c:1333](../../src/lower-tree-expression.c)). Each needs the type facts
SCCP and inlining provide.

Expected saving: 4–7 % on zod, semver, yaml and xstate (xstate at the top, from the iterators),
3–5 % on preact, marked, valibot and diff, and 2–4 % on `orders.js`. Compiling also gets faster:
`ta_node_at` is 3.1 % of yaml's compile, and a node index built once removes it.

### 3. `p7-typed-shapes`: small on these libraries, larger on TypeScript

All seven libraries and xstate ship plain JavaScript. They have no annotations, so the shape
sources this packet reads are object literals and, once added, a constructor's `this`
assignments. On these workloads the measured targets are:

- the shape steps of constructors: `ta_record_write_plain`, `ta_put_data_field` and
  `ta_shape_step_to` are 7.1 % of semver. A constructor whose `this` fields are predicted gets its
  final layout at once.
- field reads that `VALUE_READ_FIELD`'s cache already answers, which a guarded load hoisted out of
  a loop makes cheaper: 1.5 % to 4.2 % self.

Expected saving: 3–5 % on semver, 1–3 % on zod, yaml, xstate, preact and valibot, under 1 % on
marked and diff. On typed TypeScript (`orders.js` once ported to types, the SCXML benchmarks) it
is larger. This packet should keep its place after the other two, as the plan orders it.

### Ranked plan

| Rank | Change | Packet | Main workloads | Expected Ir saved |
|---:|---|---|---|---|
| 1 | Built-in to guest calls on the inline `DISPATCH_CALL` path; exact-arity `ta_call_builtin_bc` frames | calling-convention | xstate, yaml, zod, preact, marked | 1–7 %, reverses the p5 creep |
| 2 | Exact-arity frames, no `program->arity` padding | calling-convention | all, most in `orders.js`, semver, yaml | 3–5 % |
| 3 | Monomorphic call-site cache for natives and closures | calling-convention | semver, yaml, xstate, `orders.js` | 4–7 % |
| 4 | Prototype-chain and computed-key read caches | calling-convention | yaml, xstate, zod | 4–8 % |
| 5 | Constructor and generator frame entries out of the slow intrinsic path | calling-convention | semver, yaml | 3–5 % |
| 6 | for-of over arrays as an index loop; no `ITER_MAKE` | temp-locals-and-opt | xstate, zod, valibot | 1–3 % |
| 7 | Liveness register allocation and copy coalescing | temp-locals-and-opt | all | 2–4 % |
| 8 | SCCP and inlining feeding type facts (`STRING_COERCE`, `VALUE_NUMERIC_PLUS`) | temp-locals-and-opt | semver, zod | 1–2 % |
| 9 | Constructor `this` shapes, guarded field loads | typed-shapes | semver, TypeScript workloads | 1–5 % |

If the middle of each estimate holds, zod ends at about 1.20x QuickJS-ng's Ir after the first two
packets, yaml and xstate at about 1.05x to 1.10x, and semver at or below it. g-instructions then
still fails on zod. Its remaining gap is mostly collection (below), which none of the three
packets owns.

## Hotspots outside the three packets

These are measured, and none of them is a compiler pass. The coordinator decides where they go.

- **Collection under allocation pressure.** `ta_collect_under_pressure` is 9.8 % of zod, 8.3 %
  of preact and 8.6 % of `orders.js` (eight collections in one zod call). QuickJS-ng frees by
  reference count and shows `js_free_rt` at 2.9 % to 7.0 %. A heap that grows sooner between
  collections (`collect_below`) would cut this at a cost in idle bytes, so g-memory decides it.
  The allocation that typed-shapes and temp-locals remove (iterator results, shape steps) lowers
  it too.
- **RegExp execution.** `String.prototype.match` in semver is 9.6 % (`ta_regexp_builtin_exec`),
  and QuickJS-ng's `lre_exec` is 3.7 %. `ta_regexp_run` is 17.4 % self in marked, which still
  beats QuickJS-ng. Caching a match's result object shape and the flags read per call
  (`ta_regexp_flags`, 0.5 %) is runtime work.
- **The async driver in `orders.js`.** Resuming async generators and promise jobs through
  `ta_driver_resume` is 13.7 %. The frame-entry work of `p7-calling-convention` touches it, but
  the driver's step machine is its own change.

## How this was measured

- Machine: a 4-CPU Xeon orb, Linux 6.1, clang 22 `-O2 -g`, valgrind 3.24.0, Node.js 26.13.1
  for esbuild 0.28.2 only.
- Libraries: npm `preact` 11.3.0 with `preact-render-to-string` 6.8.3, `marked` 18.4.1,
  `valibot` 1.6.0, `yaml` 2.9.1, `semver` 7.8.6, and the corpus vendors `zod` 4.6.7, `diff`
  8.0.4 and `xstate` 6.0.0-beta.8. Each app is bundled with
  `esbuild --bundle --format=esm` and exports `main()`, returning a checksum both engines must
  match. xstate's bundle defines `setTimeout`, `clearTimeout` and `console` when the global lacks
  them, because the bare QuickJS-ng context has none of them. It runs 40 checkout actors through
  their transitions.
- Harness: one realm on an executor with an allocator and a compile cache (zod builds parsers
  with `new Function`), host protocol 2, `clock.now` and `random.next` answered. Callgrind counts
  one call of `main()` after a warm-up call, with `--toggle-collect` on the measured call.
  `orders.js` uses `bench/profiles.c` and toggles on `tinyscript_call` and `quickjs_call`.
- Opcode attribution maps each line of `interpreter.c` inside `ta_run_bc` to its enclosing
  `case TA_BC_…:` label. Slow intrinsic counts come from a counter added to
  `ta_bc_intrinsic_slow` in a separate build, not in the counted runs.
