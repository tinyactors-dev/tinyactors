# The native bytecode image

The default target and `--target bytecode` write `.tsb`, the native image for
the register interpreter. It is not a WebAssembly module. It contains no
WebAssembly function bodies, local declarations, initializer expressions or
element segments. `--target wasm` continues to write a WebAssembly module.

The native emitter and loader use the following version 1 layout. Integers
called counts, indices, references, offsets or lengths use unsigned LEB128.
Bytes and 64-bit constants are written explicitly; no C structure, pointer,
padding or host byte order is persisted. A byte string is its length followed
by its bytes. Names are UTF-8 byte strings. Value-lane bytes use the runtime's
existing `TA_BOOLEAN`, `TA_I64`, `TA_F32`, `TA_NUMBER` and `TA_VOID` constants.

1. The eight-byte header is `54 53 42 00 01 00 00 00` (`TSB`, zero, version 1).
2. The import count, definition count and generic call-frame parameter count.
3. Each import: intrinsic identifier, signature. A signature is a parameter
   count, result-lane byte and that many parameter-lane bytes. Literal-width
   intrinsic identifiers identify their width as well as their operation.
4. Each definition: signature, additional-local count and local-lane bytes,
   and its export name (empty for an unexported definition).
5. The global count and each global: lane, mutable byte, initial 64-bit value
   bits in little-endian order. Integer initializers carry integer bits; the
   loader converts an integer global to its numeric runtime carrier.
6. The function-table slot count and each slot's function reference. Zero is
   null; other references are one-based in imports-then-definitions order.
7. The start function reference, exception-tag byte, memory-export byte,
   initial page count, and literal-data byte string. A start reference is
   zero or a defined function with no parameters or result. A present
   exception tag has one tagged-value payload.
8. The dispatch policy: guest-bypass byte, plain-native-bypass byte, hook
   count and each hooked native identifier. The protocol builder supplies
   this description when it builds the dispatcher. A native hook must go
   through the dispatcher even when ordinary guest and native calls can
   bypass it. Guest bypass needs a function table. A table-less bytecode
   dispatcher may still bypass the dispatcher for a plain native; a table-less
   wasm or linked dispatcher permits neither bypass.
9. Length-prefixed metadata records until the end of the image. Each record
   contains its name, version byte and payload. These payloads are shared
   with the other target, but there is no WebAssembly custom-section framing.
   They describe export value types, driver references, callables, coercion
   adapters, layouts, regular expressions, namespaces, source text, session
   variables and intrinsic families. `tinyscript.bc` carries every definition's
   register instructions, constants, operand lists, exception ranges and
   frame description. `tinyscript.bc-positions` carries register source sites.

Preparation validates declarations, intrinsic signatures, exports, global
lanes, table and entry references, metadata, dispatch-policy bounds and
signatures, and every bytecode operand and destination. Every definition must
have register code. Missing bytecode is invalid, not a request to decode or
interpret a second representation. The prepared dispatch descriptor is built
from the policy, never discovered by recognizing an instruction sequence.

### Private multi-result calls

A private multi-result definition keeps the ordinary TSB v1 signature: its
result lane is `TA_VOID` and its signature does not carry the result count or
types. Two bytecode opcodes, 95 `return_multi` and 96 `call_guest_multi`, carry
the private convention:

- `return_multi` reads `N` consecutive registers: `dst` is the first register
  and `a` is `N` (2 through `TA_LITERAL_FIELDS`); `b`, `c` and `aux` are zero.
  Every `return_multi` in a function agrees on `N`, and the function has no
  ordinary `return`. Its type result is `TA_VOID`.
- `call_guest_multi` has `dst` = `N`, `a` (low byte) and `b` (high byte) = the
  offset of its operand list, `c` = the argument count (the full byte, not the
  seven-bit count of `call_guest`), and `aux` = the callee's function index,
  patched by linking like `call_guest`. The operand list holds `N` destination
  registers followed by the argument registers. Destinations are writable,
  rooted window registers before the constant area; arguments may also read
  constants.

The loader derives each definition's private arity once from its `return_multi`
instructions, then validates every `call_guest_multi` against that callee:
defined and not imported, unexported, untabled, not the start function,
dispatch or a driver, not a coercion target or callable, with result `TA_VOID`,
the same arity `N`, and `c` equal to its parameter count. Register bounds are
checked against the frame width, the constant window and the writable window.
Ordinary `call_guest` to a private entry, mixed ordinary and multi returns,
and reachable implicit fallthrough are refused. A private entry is never
tail-call optimized. On normal return the interpreter copies the callee's `N`
result registers directly to the caller's destination registers before popping
the callee's frame; a throw skips the writes.

The header, declaration and signature layout is unchanged, so images without
private multi-result definitions are byte-for-byte unaffected. An older
interpreter rejects these opcodes as unknown instructions (`opcode >=
TA_BC_OPCODE_COUNT`); a new interpreter accepts older images.

The bytecode loader retains its preparation-time fast paths: immutable-global
folding, register and constant-pool sizing, trimmed generic argument lanes,
transactional fast-call classification and direct-dispatch signature checks.
The same image also serves built-ins, ahead-of-time applications and code
compiled at run time.
