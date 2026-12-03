# Callgrind comparison

Run `make -C tinyscript callgrind` with Valgrind on PATH. The harness compiles
the checked-in JavaScript workloads, prepares each engine, and collects Callgrind
`Ir` only within the selected engine’s invocation wrapper. It checks that both
engines print the same answer before reporting counts. Compilation and image
preparation are outside the measured region.

Measured on 4 December 2026 on an AMD EPYC 9V74 running x86-64 Linux, with
GCC 14.2.0 at `-O2` and Callgrind 3.24.0. QuickJS-ng 0.17.0 comes from the
repository’s vendored source tree. Both engines returned `8999955000050000` for the
two numeric loops and `2450000` for the reconnect policy.

| Workload | Tinyscript instructions | QuickJS-ng instructions | Tinyscript change relative to QuickJS-ng |
| --- | ---: | ---: | ---: |
| Numeric loop | 143,100,995 | 155,584,103 | 8.0% fewer |
| Numeric loop with a helper | 143,101,014 | 236,884,493 | 39.6% fewer |
| Branching reconnect policy | 667,601,288 | 576,553,929 | 15.8% more |

The first scalar implementation retired 178,200,819 instructions on the
numeric loop. Resolving arithmetic operands at image preparation removed
stack traffic from execution. The helper is eligible for inlining, so calls
and frame setup disappear from the second loop. Resolving branch destinations
at preparation and applying prepared conditions directly brought the
reconnect workload from 873,701,281 to 659,501,247 instructions. The branchy
helper still requires its own call frame. These fixtures measure scalar
execution and leave start-up, managed objects, and SCXML unmeasured.
