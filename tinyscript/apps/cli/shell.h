/* The host shell the tool's TypeScript layer runs in (apps/cli/shell.c): apps/cli/cli.ts, built into
 * the tool as a bytecode image, run in a Tinyscript session of its own and answered over the host
 * protocol. apps/AGENTS.md says which of the tool's work is there and how more moves. */
#ifndef TINYSCRIPT_SHELL_H
#define TINYSCRIPT_SHELL_H

#include "tinyscript.h"

/* One run of cli.ts's main(args): its arguments (the action, then its operands), and what answers
 * its cli.table request: write_table writes spec/cli.xml's tables as one CBOR value. */
typedef struct {
    const char *const *arguments;
    uint32_t argument_count;
    void (*write_table)(ta_tinyscript_cbor_writer *writer);
} shell_run_request;

/* Runs it to its end: main's result is the tool's exit status. 1 when it cannot run, ends with no
 * status, or a write to standard output or error failed; each says so on standard error. */
int shell_run(const shell_run_request *request);

#endif
