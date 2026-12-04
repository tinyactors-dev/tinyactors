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
| Numeric loop | 150,900,935 | 155,584,112 | 3.0% fewer |
| Numeric loop with a helper | 150,900,954 | 236,884,502 | 36.3% fewer |
| Branching reconnect policy | 529,651,134 | 576,553,938 | 8.1% fewer |
| Clamp remaining time to a retry interval with Math.min/max | 135,800,963 | 155,639,742 | 12.7% fewer |
| Drive a generator through 10,000 yields and cancel through a yielding finalizer | 11,811,577 | 24,810,932 | 52.4% fewer |
| Append report fragments and branch from a saved header | 2,783,594 | 3,445,453 | 19.2% fewer |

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

The fragments workload appends 2,048 status lines. It retains the header
after line 32 and later appends to that saved value. Both engines return
a length checksum of 12,675. Tinyscript can extend the last prefix in a
backing buffer. A branch from an older prefix gets separate storage.
Startup, general JavaScript objects and SCXML remain unmeasured.
