# The tinyscript command line

<!-- Generated from spec/cli.xml by spec/cli-docs.xsl: edit those, then run mise run cli-docs. -->

Run, build, check and inspect strict JavaScript and erasable TypeScript.

A FILE is a .js, .mjs, .cjs or .ts source, a directory (its index.ts or index.js), or an image: .tsb, bytecode build wrote, or .wasm, a standalone module build --target wasm wrote included. A source is a module; its main export, when it has one, is called with the arguments after FILE, and what it returns is printed as JSON. Name a file that shares a command's name as ./NAME.

```sh
tinyscript [flags] FILE [ARGS...]
tinyscript COMMAND [flags] ...
```

| Command | What it does |
| --- | --- |
| `tinyscript FILE [ARGS...]` | Run a program |
| `tinyscript build FILE...` | Compile a program to an image |
| `tinyscript check FILE...` | Check that programs compile |
| `tinyscript inspect FILE` | Disassemble an image, or the image a source compiles to |
| `tinyscript help [COMMAND]` | Show the help, or a command's |
| `tinyscript completions bash\|zsh\|fish` | Print a shell's tab completion for tinyscript |

## Running a program

```sh
tinyscript [flags] FILE [ARGS...]
```

Run a program. Runs FILE, or the code -e or -p give, or the source on standard input when FILE is - or standard input is not a terminal. Flags come before FILE; the arguments after it are the program's (a -- right after FILE is skipped). WebAssembly files and --target wasm run in Wasmtime; a standalone image uses its linked runtime, and a split module uses the embedded full runtime unless --runtime selects core or a file (with --target wasm). Native bytecode images run independently of Wasmtime.

| Flag | What it does |
| --- | --- |
| `-e, --eval CODE` | run CODE as a TypeScript module, its imports read from the current directory |
| `-p, --print EXPRESSION` | print the value of EXPRESSION, as a main's result is printed |
| `--raw` | print a string result as its text, and with --flat every string |
| `--flat` | print the result as one path = value line per leaf |
| `--script` | compile the entry as a Script, not a module |
| `--global NAME=FILE#EXPORT` | run the entry as a Script (--script) with the global NAME bound to what the module FILE's EXPORT returns, called before the Script runs |
| `--target NAME` | the backend: bytecode (the default, for tinyscript's own runtime) or wasm (WebAssembly for any WebAssembly host, with tinyscript-runtime.wasm) |
| `--runtime RUNTIME` | the WebAssembly runtime to execute beside a module or link into one: full (the default), core (no compile at run time), both built into the tool, or a file (with `--target wasm`) |
| `--max-memory N` | cap a compile's buffers and the program's heap at N bytes, or with a unit: 512k, 64M, 64MiB, 1gb; default: the machine's memory |
| `--locale-data DIR` | answer Intl's requests for a locale other than en with DIR/TAG.json, and for the chinese, dangi and islamic-umalqura calendars' years with DIR/calendars/NAME.cbor |
| `--time-zone-data DIR` | answer Intl's requests for a named time zone with DIR/NAME.json |
| `-V, --version` | print the version |
| `-h, --help` | show this help |

```sh
tinyscript app.ts                            # run app.ts
tinyscript examples/cli hello world          # run a directory with two arguments
tinyscript app.tsb                           # run an image
tinyscript -e 'console.log(6 * 7)'           # run a line of code
tinyscript -p '[1, 2, 3].map((n) => n * n)'  # print a value
```

## tinyscript build

```sh
tinyscript build [flags] FILE...
```

Compile a program to an image. Writes NAME.tsb in the current directory, bytecode for tinyscript's own runtime, NAME being FILE's name without its extension, or a directory's name; --target wasm writes NAME.wasm, one standalone module, the program linked with the runtime --runtime names (--no-link writes the program's module alone). Each FILE is built on its own; with more than one, --out names a directory.

| Flag | What it does |
| --- | --- |
| `-o, --out PATH` | write the image to PATH, to standard output when PATH is -, or into PATH when it is a directory or ends in / |
| `-g, --debug` | name the image's functions and keep their source text |
| `--target NAME` | the backend: bytecode (the default, for tinyscript's own runtime) or wasm (WebAssembly for any WebAssembly host, with tinyscript-runtime.wasm) |
| `--runtime RUNTIME` | the WebAssembly runtime to execute beside a module or link into one: full (the default), core (no compile at run time), both built into the tool, or a file (with `--target wasm`) |
| `--no-link` | write the module alone, unlinked, for a host that instantiates the runtime beside it (with `--target wasm`) |
| `--script` | compile the entry as a Script, not a module |
| `--global NAME=FILE#EXPORT` | run the entry as a Script (--script) with the global NAME bound to what the module FILE's EXPORT returns, called before the Script runs |
| `--max-memory N` | cap a compile's buffers and the program's heap at N bytes, or with a unit: 512k, 64M, 64MiB, 1gb; default: the machine's memory |
| `-h, --help` | show this help |

```sh
tinyscript build app.ts                               # write app.tsb
tinyscript build -g -o dist/ examples/cli             # write dist/cli.tsb, its functions named
tinyscript build -o dist/ checkout.ts refunds.ts      # write dist/checkout.tsb and dist/refunds.tsb
tinyscript build --target wasm app.ts                 # write app.wasm, standalone, for any WebAssembly host
tinyscript build --target wasm --runtime core app.ts  # the same, with the smaller runtime that compiles nothing at run time
```

## tinyscript check

```sh
tinyscript check [flags] FILE...
```

Check that programs compile. Compiles each FILE and its imports, reports each early error or construct outside the supported profile, and writes nothing. It prints nothing when every FILE compiles.

| Flag | What it does |
| --- | --- |
| `--script` | compile the entry as a Script, not a module |
| `--target NAME` | the backend: bytecode (the default, for tinyscript's own runtime) or wasm (WebAssembly for any WebAssembly host, with tinyscript-runtime.wasm) |
| `--max-memory N` | cap a compile's buffers and the program's heap at N bytes, or with a unit: 512k, 64M, 64MiB, 1gb; default: the machine's memory |
| `-h, --help` | show this help |

```sh
tinyscript check app.ts         # check app.ts and what it imports
tinyscript check --script *.js  # check Scripts
```

## tinyscript inspect

```sh
tinyscript inspect [flags] FILE
```

Disassemble an image, or the image a source compiles to. Prints an image's functions and code. A source is compiled first, its functions named as -g names them.

| Flag | What it does |
| --- | --- |
| `--script` | compile the entry as a Script, not a module |
| `--target NAME` | the backend: bytecode (the default, for tinyscript's own runtime) or wasm (WebAssembly for any WebAssembly host, with tinyscript-runtime.wasm) |
| `--max-memory N` | cap a compile's buffers and the program's heap at N bytes, or with a unit: 512k, 64M, 64MiB, 1gb; default: the machine's memory |
| `-h, --help` | show this help |

```sh
tinyscript inspect app.ts                # compile app.ts and disassemble it
tinyscript inspect --target wasm app.ts  # the same, compiled to WebAssembly
tinyscript inspect app.tsb               # disassemble an image
```

## tinyscript help

```sh
tinyscript help [flags] [COMMAND]
```

Show the help, or a command's.

| Flag | What it does |
| --- | --- |
| `-h, --help` | show this help |

```sh
tinyscript help build  # show build's flags
```

## tinyscript completions

```sh
tinyscript completions [flags] bash|zsh|fish
```

Print a shell's tab completion for tinyscript. Prints the script that completes tinyscript's commands, flags and their values in the shell named. Load it from the shell's startup file.

| Flag | What it does |
| --- | --- |
| `-h, --help` | show this help |

```sh
source <(tinyscript completions bash)                                     # complete in bash, from ~/.bashrc
tinyscript completions zsh > ~/.zfunc/_tinyscript                         # install for zsh, with ~/.zfunc on fpath
tinyscript completions fish > ~/.config/fish/completions/tinyscript.fish  # install for fish
```

## Kept for older callers

These still work and are left out of the help. spec/cli-callers.xml lists who still calls them.

| Command or flag | Replaced by, or what it does |
| --- | --- |
| `tinyscript compile` | `tinyscript build` |
| `tinyscript disassemble` | `tinyscript inspect` |
| `--link RUNTIME` | the runtime to link into one module, as --runtime PATH (build, compile) |
| `--entrypoint FILE` | the entry file of a directory, in place of its index.ts or index.js (build, compile) |
| `--import-candidates DIR` | also compile DIR's .js, .mjs and .ts files as modules a computed import() can name (run, build, check) |
| `--host-replies DIR` | answer a tinyscript:host request(METHOD, [NAME]) with DIR/METHOD/NAME.json, null when it is missing (run) |
| `--cannot-block` | run as an agent that cannot suspend: Atomics.wait throws a TypeError (test262's CanBlockIsFalse) (run) |
