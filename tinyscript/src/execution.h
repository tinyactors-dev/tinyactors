/* Backend selection for the executor and native callback drivers. Compiled guest runtimes accept
 * engine images only; their built-ins and dynamically compiled code use that backend too. Keep
 * the shared run loop, intrinsics and continuations, without retaining register dispatch through
 * branches that those images cannot take. Native libraries and the suites interpreter keep both
 * register entry points. A constant keeps the dependency visible to the C compiler without a
 * replacement executor or a failing stub. */
#ifndef TA_EXECUTION_H
#define TA_EXECUTION_H

#if defined(TA_COMPILED_GUEST)
enum { TA_EXECUTE_REGISTER_CODE = 0 };
#else
enum { TA_EXECUTE_REGISTER_CODE = 1 };
#endif

#endif
