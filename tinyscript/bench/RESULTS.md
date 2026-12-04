# Callgrind comparison

Run `make -C tinyscript callgrind` with Valgrind on PATH. The harness compiles
the checked-in JavaScript workloads, prepares each engine, and collects Callgrind
`Ir` only within the selected engine’s invocation wrapper. It checks that both
engines print the same answer before reporting counts. Compilation and image
preparation are outside the measured region.

Measured on 4 December 2026 on an AMD EPYC 9V74 running x86-64 Linux, with
GCC 14.2.0 at `-O2` and Callgrind 3.24.0. QuickJS-ng 0.17.0 comes from the
repository’s vendored source tree. Both engines returned `8999955000050000` for the
two numeric loops, `2450000` for the reconnect policy and `29500500` for the deadline clamp.

| Workload | Tinyscript instructions | QuickJS-ng instructions | Tinyscript change relative to QuickJS-ng |
| --- | ---: | ---: | ---: |
| Numeric loop | 148,200,892 | 155,584,103 | 4.7% fewer |
| Numeric loop with a helper | 148,200,911 | 236,884,493 | 37.4% fewer |
| Branching reconnect policy | 516,151,091 | 576,553,929 | 10.5% fewer |
| Clamp remaining time to a retry interval with Math.min/max | 122,300,920 | 155,639,716 | 21.4% fewer |

The first scalar implementation retired 178,200,819 instructions on the
numeric loop. Resolving arithmetic operands at image preparation removed
stack traffic from execution. The helper is eligible for inlining, so calls
and frame setup disappear from the second loop. The reconnect workload
originally took 873,701,281 instructions. Its helper now runs in the caller's
frame as a WASM block with a result. The prepared interpreter can move that
result directly to the destination local, while fine-grained execution
retains the original instructions for fuel accounting. The deadline loop uses standard WASM
min/max instructions for known numeric arguments, eliminating two JavaScript calls per iteration. These fixtures
measure scalar execution and leave start-up, managed objects, and SCXML
unmeasured.
