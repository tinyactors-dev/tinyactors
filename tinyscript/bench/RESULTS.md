# Callgrind comparison

Run `make -C tinyscript callgrind` with Valgrind on PATH. The harness compiles
the checked-in JavaScript workloads, warms each engine, and collects Callgrind
`Ir` only within the selected engine’s invocation wrapper. It checks that both
engines print the same answer before reporting counts. Compilation and image
preparation are outside the measured region.

Measured on x86-64 Linux, with GCC 14.2.0 at `-O2` and Callgrind 3.24.0.
QuickJS-ng comes from the repository’s vendored source tree. Both workloads
returned `8999955000050000` on both engines.

| Workload | Tinyscript instructions | QuickJS-ng instructions | Reduction |
| --- | ---: | ---: | ---: |
| Numeric loop | 152,700,996 | 155,584,103 | 1.9% |
| Numeric loop with a helper | 152,701,015 | 236,884,493 | 35.5% |

The first scalar implementation retired 178,200,819 instructions on the
numeric loop. Resolving arithmetic operands at image preparation removed
stack traffic from execution. The helper is eligible for inlining, so calls
and frame setup disappear from the second loop. These two fixtures measure
scalar execution. They do not measure start-up, managed objects, or SCXML.
