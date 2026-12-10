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
  -Wpedantic`** (the Makefile's `WARN`), and under ASan and UBSan with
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

The CLI's direction is a thin C host shell (process, files, clock,
threads, the engine) and the application's logic in TypeScript, run in a
Tinyscript session and talking to the shell only through the host
protocol: requests for what the platform knows, notifications for what
it does. The C that is here today (argument parsing, compiling, running,
printing results) moves into TypeScript a slice at a time.

## The CLI's files

| File | What it is |
|---|---|
| `cli/main.c` | the shell: the command line (`spec/cli.xml`'s tables, `build/cli.inc`), compiling, running a program and answering its host requests, printing results |
| `cli/agents.c`, `agents.h` | SharedArrayBuffer's blocks, Atomics' waiters and test262's agents, on threads |
| `cli/platform.h`, `platform_<os>.c` | what differs between operating systems |
| `cli/runtimes.h`, `runtimes-embedded.c`, `runtimes-none.c` | the two wasm runtimes `build --target wasm` links with, built in or not |

Tests of the CLI are cases in `tests/cases/` (`cli.xml` for the tool's
own behaviour); `tinyscript/AGENTS.md`, "Command-line tests", says how.
