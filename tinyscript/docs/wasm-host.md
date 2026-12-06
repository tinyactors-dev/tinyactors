# Running images on an external WebAssembly host

Backend B (`src/emit.c`) can emit a module for a JIT-compiling WebAssembly
engine (V8 in Node.js and browsers, Wasmtime) that links against
`tinyscript-runtime.wasm`, the freestanding C11 runtime compiled for
`wasm32`. The engine runs the program's code; the runtime runs the
intrinsics, owns the heap and holds the prepared image for the metadata
the intrinsics read (shapes, literals, regular expressions, functions).

## The module (`--target wasm-host`)

`tinyscript compile --target wasm-host` (`TA_TINYSCRIPT_TARGET_WASM_HOST`)
emits a module that differs from a `--target wasm` image only in these
parts:

| Part | `--target wasm` | `--target wasm-host` |
|---|---|---|
| memory | defined (literals at address 0), exported when needed | imported: `tinyscript.memory`, the runtime's |
| exception tag | defined, exported as `tinyscript.exception` | imported: `tinyscript.exception`, the runtime's |
| literals | active data segment | custom section `tinyscript.data`: version 1, flags (bit 0: the image exports its memory), the bytes |
| variable-width imports | `tinyscript.<name>` | `tinyscript.<name>/<parameter count>` (frame calls, whose lanes follow the call arity, and shape literals, whose lanes follow the field count) |
| `tinyscript.bc` | omitted | omitted |

Every function, type, table and global index is the same in both forms,
so a function index names the same function to the engine and to the
runtime. A program whose regular expression compiles to a load table
(it reads fixed addresses of its own memory) is refused with
`TA_TINYSCRIPT_UNSUPPORTED`.

`ta_tinyscript_runtime_image` turns such a module back into the image
the runtime prepares: its own memory, data segment and tag in place of
the imports, plain import names. `tinyscript run` does this for any
`--target wasm-host` module, so the native engine runs it as a check of
the conversion.
