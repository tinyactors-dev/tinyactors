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
The generator collector checksum was `50035066` in both engines.

| Workload | Tinyscript instructions | QuickJS-ng instructions | Tinyscript change relative to QuickJS-ng |
| --- | ---: | ---: | ---: |
| Numeric loop | 148,500,903 | 155,584,112 | 4.6% fewer |
| Numeric loop with a helper | 148,500,922 | 236,884,502 | 37.3% fewer |
| Branching reconnect policy | 517,651,102 | 576,553,938 | 10.2% fewer |
| Clamp remaining time to a retry interval with Math.min/max | 123,800,931 | 155,639,725 | 20.5% fewer |
| Drive a generator through 10,000 yields and cancel through a yielding finalizer | 10,921,456 | 24,810,932 | 56.0% fewer |

The first scalar implementation retired 178,200,819 instructions on the
numeric loop. Resolving arithmetic operands at image preparation removed
stack traffic from execution. The helper is eligible for inlining, so calls
and frame setup disappear from the second loop. The reconnect workload
originally took 873,701,281 instructions. Its helper now runs in the caller's
frame as a WASM block with a result. The prepared interpreter can move that
result directly to the destination local, while fine-grained execution
retains the original instructions for fuel accounting. The deadline loop uses standard WASM
min/max instructions for known numeric arguments, eliminating two JavaScript calls per iteration.

The collector uses the same source, values and cancellation step in both engines.
The C driver includes the final yield and terminal return in the checksum. For
QuickJS it caches the iterator methods and property atoms and reads each iterator
result through the public C API. For Tinyscript it uses the public scalar
run/resume API. The measurement includes the different costs of those embedding
interfaces. The initial lowering took 11,421,194 instructions on this workload.
A normal resume now carries its value on the WASM stack. Writing a pending
completion to frame locals is needed only when control transfers to cleanup.
Startup, general JavaScript objects and SCXML remain unmeasured.
