# AGENTS.md: tinyscript/apps

`apps/` holds the applications Tinyscript ships on top of its library:
today one, the `tinyscript` command-line tool in `apps/cli/`. This file
adds to `tinyscript/AGENTS.md` and the repository root's, which still
apply.

## apps/ ships; tools/ does not

- **`apps/` is product.** What is here is built into a release (the
  CLI's tarballs and its source tarball, `mise/tasks/release`), run by
  users, and held to the library's bar (below). A change here is a
  change to a shipped program: it has cases in `tests/cases/`, it
  passes the sanitizers, and it is described where users read
  (`docs/cli.md`, written from `spec/cli.xml`).
- **`tools/` is the build's and the developers'.** Generators
  (`generate-parser.c`, `compile-builtins.c`, the `.xq` and `.mjs`
  scripts), lint rules, the wasm runtime's build, the differential
  harness: they run on the machine that builds, never on a user's.
  A throwaway script stays there or nowhere; nothing in `apps/` depends
  on one at run time, and nothing in `tools/` is linked into a shipped
  program but the generated tables it writes.
- An application uses the library only through `include/tinyscript.h`
  and the host protocol (`spec/host-protocol-v2.xml`). The CLI still
  reads a few internal headers of `src/` (`wire.h`, `json.h`, `bigint.h`,
  `number.h`) for its result writer and its host answers; that is a
  debt to pay by moving those parts into TypeScript or into the public
  API, never a pattern to extend.

## The bar for C in apps/

The same as `src/`'s (`tinyscript/AGENTS.md`, "C rules"; the
`writing-c` skill), which `mise run lint` and the build check where
they can:

- **At most three parameters** per function and callback; group the
  rest in a struct passed by pointer. `tools/lint/rules/
  at-most-three-parameters.yml` covers `apps/**`.
- **Constants are enums or `static const`**, never `#define`. The only
  `#define`s are include guards and the POSIX feature-test macro a file
  needs before its first include (`_XOPEN_SOURCE`), each saying why.
- **No fixed buffer that truncates.** A path, a message or a reply is
  built in memory that grows to its length; running out of memory is a
  refusal the user is told about, never a shorter string. `snprintf`
  into a fixed array is for text whose bound the code proves (a
  number's digits), not for anything a user or a file system names.
- **Clean under `-std=c11 -Wall -Wextra -Werror -Wconversion -Wshadow
  -Wpedantic`** (the build's `WARN`, `mise/lib/tinyscript/build.rb`), and under ASan and UBSan with
  no report: build the tool with land's sanitizer flags and run the
  cases with it (`mise run cases --build build/san`, with
  `ASAN_OPTIONS=detect_leaks=0`).
- **Platform-specific code lives in `platform_<os>.c` files**, chosen
  by suffix (`mise/lib/platform_files.rb`): `platform.h` declares what
  differs between operating systems (today the clock and its condition),
  and `platform_linux.c` and `platform_macos.c` implement it. No `#ifdef
  __APPLE__` in the other files; a new difference is a function in
  `platform.h` and one in each platform file.

## Where the CLI's logic goes: TypeScript, over the host protocol

The CLI is a thin C host shell (the process, files, the clock, threads,
the engine) and the application's logic in TypeScript, run in a
Tinyscript session and talking to the shell only through the host
protocol: requests for what the platform knows, notifications for what
it does. Part of the logic is in TypeScript today; the rest of the C
moves there a slice at a time.

### How apps/cli/cli.ts runs

1. **Build.** `tools/compile-app.c`, linked with the library, compiles
   `apps/cli/cli.ts` to register bytecode and writes it as a static
   const byte array, `build/cli-app.inc` (the build's `cli_app`
   rule; the release ships it in `generated/` with `cli.ts` beside it).
   `cli.ts` imports nothing but `tinyscript:host`, so the compile reads
   no file but it.
2. **Run.** `apps/cli/shell.c` opens the image with
   `ta_tinyscript_program_open`, on an engine and a session of its own,
   and calls `main(args)` with the action and its operands as one CBOR
   array of strings. It uses only `include/tinyscript.h`.
3. **Talk.** The layer asks and tells the shell over host protocol v2,
   and the shell answers nothing else:

   | Frame | The shell |
   |---|---|
   | `[0, id, "cli.table", []]` | replies with `spec/cli.xml`'s tables (help, version, commands, completion lines), written by `main.c`'s `write_cli_table` |
   | `[4, "stdout.write", [text]]` | writes the text to standard output |
   | `[4, "stderr.write", [text]]` | writes the text to standard error |

4. **Exit.** `main` returns the exit status, a number; a write that
   failed makes it 1.

`main.c` calls the layer (`typescript_action`) for what the tool says
about itself: `help [COMMAND]`, `--help`, `--version`, `completions
SHELL`, and a first word that names no command or file, which `main.c`
decides with `stat` (the platform's part) and `cli.ts` reports with the
nearest command. Opening the program and its session costs such an
invocation about a millisecond (`--version`: 3.0 ms against 1.8 ms when
C printed it, on a 2026-12 orb); running a program does not open one.

### Moving a command into TypeScript

- Take a slice whose behaviour the cases in `tests/cases/` already pin,
  and keep every case passing unchanged: the move changes where the
  logic runs, not what the user sees. Compare the old and new tool's
  output byte for byte over the slice's inputs before landing.
- Give the layer what it needs as data or as a capability, never as C
  logic behind a request: a table the shell writes (`cli.table`), or a
  platform operation (a file read, a stat, the clock) as a request with
  a name of its own (`file.read`, `file.stat`), its reply in the host
  protocol's value table. Add the method to the table above and to
  `shell.c`'s `answer`, and nothing else to the shell.
- Then delete the C the slice replaces, in the same change.
- Next in line, roughly by how little platform they need: the
  command-line parser and its "did you mean" for flags (`parse_flag`,
  `check_arguments`; it takes C's edit distance with it), the result
  printer (`write_result`, d-cli-results, which also retires `main.c`'s
  use of `src/` headers), then `build`, `check` and `inspect` over
  `file.read`, `file.write` and a compile request.

## The CLI's files

| File | What it is |
|---|---|
| `cli/main.c` | the shell's command line (`spec/cli.xml`'s tables, `build/cli.inc`), compiling, running a program and answering its host requests, printing results |
| `cli/shell.c`, `shell.h` | runs `cli.ts`'s image and answers it over the host protocol |
| `cli/cli.ts` | the TypeScript layer: help, version, completions, the nearest command |
| `cli/agents.c`, `agents.h` | SharedArrayBuffer's blocks, Atomics' waiters and test262's agents, on threads |
| `cli/platform.h`, `platform_<os>.c` | what differs between operating systems |
| `cli/runtimes.h`, `runtimes-embedded.c`, `runtimes-none.c` | the two wasm runtimes `build --target wasm` links with, built in or not |

Tests of the CLI are cases in `tests/cases/` (`cli.xml` for the tool's
own behaviour); `tinyscript/AGENTS.md`, "Command-line tests", says how.
