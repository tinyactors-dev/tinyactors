# Before the rework

The numbers the rework's end state is compared with. Taken on 15 December 2026 at commit
`2eba5b5c7`, on Intel(R) Xeon(R) Processor @ 2.30GHz (4 CPUs, x86-64 Linux), clang 22 at `-O2`,
valgrind-3.22.0. Run both again on the same machine before comparing: a number from
another day or machine is not a comparison.

## Instructions per workload (`mise run callgrind`)

```
scalar: Tinyscript 20102622, QuickJS-ng 118181890 instructions (5.88x QuickJS-ng/Tinyscript)
checksum: Tinyscript 1592931, QuickJS-ng 8627474 instructions (5.42x QuickJS-ng/Tinyscript)
calls: Tinyscript 20102622, QuickJS-ng 207582580 instructions (10.33x QuickJS-ng/Tinyscript)
reconnect: Tinyscript 82302674, QuickJS-ng 418805876 instructions (5.09x QuickJS-ng/Tinyscript)
deadline: Tinyscript 31833083, QuickJS-ng 118137783 instructions (3.71x QuickJS-ng/Tinyscript)
collector: Tinyscript 7013163, QuickJS-ng 22179842 instructions (3.16x QuickJS-ng/Tinyscript)
fragments: Tinyscript 875889, QuickJS-ng 3012021 instructions (3.44x QuickJS-ng/Tinyscript)
deduplicate: Tinyscript 20022504, QuickJS-ng 89103359 instructions (4.45x QuickJS-ng/Tinyscript)
offsets: Tinyscript 6152815, QuickJS-ng 38645086 instructions (6.28x QuickJS-ng/Tinyscript)
recent: Tinyscript 3666216, QuickJS-ng 12090927 instructions (3.30x QuickJS-ng/Tinyscript)
backlog: Tinyscript 4870564, QuickJS-ng 10273932 instructions (2.11x QuickJS-ng/Tinyscript)
policy: Tinyscript 4454670, QuickJS-ng 9735041 instructions (2.19x QuickJS-ng/Tinyscript)
callbacks: Tinyscript 6057663, QuickJS-ng 11833106 instructions (1.95x QuickJS-ng/Tinyscript)
closures: Tinyscript 7960675, QuickJS-ng 12852803 instructions (1.61x QuickJS-ng/Tinyscript)
reduction: Tinyscript 2405382, QuickJS-ng 3845467 instructions (1.60x QuickJS-ng/Tinyscript)
requests: Tinyscript 10775465, QuickJS-ng 36787088 instructions (3.41x QuickJS-ng/Tinyscript)
telemetry: Tinyscript 747313, QuickJS-ng 1950165 instructions (2.61x QuickJS-ng/Tinyscript)
dispatch: Tinyscript 32733272, QuickJS-ng 136633264 instructions (4.17x QuickJS-ng/Tinyscript)
```

## Bytes per SCXML session (`mise run memory`)

```
engine,chart,count,region,resident_idle,resident_event,malloc_idle,malloc_event,engine_idle,engine_event,create,init_data,bind_event,evaluate,functions,declarations,workspace_reserved,collected,resident_collected,sessions,ended
quickjs,bench/memory/charts/counter.scxml,10000,517,713,1081,718,1084,527,892,527,0,365,0,0,0,0,892,1081,10001,0
tinyscript,bench/memory/charts/counter.scxml,10000,517,571,571,570,570,430,430,430,0,0,0,0,0,1384,70,572,10001,0
quickjs,bench/memory/charts/policy.scxml,10000,517,1115,1656,1119,1670,927,1437,559,367,389,0,0,0,0,1437,1656,10001,0
tinyscript,bench/memory/charts/policy.scxml,10000,517,855,908,810,887,672,672,444,28,0,0,0,0,1400,248,908,10001,0
quickjs,bench/memory/charts/user.scxml,10000,517,898,1265,905,1272,714,1079,714,0,366,0,0,0,0,1079,1265,10001,0
tinyscript,bench/memory/charts/user.scxml,10000,517,682,708,650,698,508,532,424,0,0,0,0,0,1384,172,717,10001,0
quickjs,bench/memory/charts/job.scxml,10000,517,2536,2536,2503,2503,2270,2269,1517,0,-0,0,0,0,0,2269,2536,10001,0
tinyscript,bench/memory/charts/job.scxml,10000,517,1420,1420,1395,1395,1167,1167,614,0,0,70,0,0,1576,627,1454,10001,0
quickjs,bench/memory/charts/counter.scxml,100000,513,724,1091,715,1081,527,892,527,0,365,0,0,0,0,892,1091,100001,0
tinyscript,bench/memory/charts/counter.scxml,100000,513,577,577,565,565,432,432,432,0,0,0,0,0,1384,72,577,100001,0
quickjs,bench/memory/charts/policy.scxml,100000,513,1120,1657,1110,1654,921,1432,560,362,389,0,0,0,0,1432,1657,100001,0
tinyscript,bench/memory/charts/policy.scxml,100000,513,843,886,805,874,672,672,446,26,0,0,0,0,1400,248,886,100001,0
quickjs,bench/memory/charts/user.scxml,100000,513,911,1278,902,1268,714,1079,714,0,365,0,0,0,0,1079,1278,100001,0
tinyscript,bench/memory/charts/user.scxml,100000,513,682,707,645,693,510,534,426,0,0,0,0,0,1384,174,715,100001,0
quickjs,bench/memory/charts/job.scxml,100000,513,2513,2513,2500,2500,2270,2270,1517,0,-0,0,0,0,0,2270,2513,100001,0
tinyscript,bench/memory/charts/job.scxml,100000,513,1411,1411,1392,1392,1168,1168,616,0,0,68,0,0,1576,628,1443,100001,0
```

## Size of the source

```
123038 lines in src/*.c and src/*.h
4531 lines in builtins/*.ts
```
