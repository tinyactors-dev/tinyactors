/* The embedding suite's shared part: the memory every test runs in, the executor the realms share,
 * the checks land counts, and the helpers more than one group calls. Each group of tests is a file
 * of this directory with an XML file of the same name, which lists its tests in the order they run
 * (generate.xsl makes the group's table from it; suite.xml orders the groups). */
#ifndef TINYSCRIPT_EMBEDDING_SUPPORT_H
#define TINYSCRIPT_EMBEDDING_SUPPORT_H

#include "tinyscript.h"
#include "wire.h"
#include "runtime.h" /* runtime_compiler moves a linked cache past the end of its literal range. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COMPILE_BYTES = 16 * 1024 * 1024, IMAGE_BYTES = 131072, RUN_BYTES = 512 * 1024, MODULE_BYTES = 1024 * 1024 };

typedef struct {
    void *compilation;
    void *image;
    void *module;
    void *frames;
    void *other_frames;
    void *compiler;
} regions;

/* A test of a group: its name in the group's XML and the function that runs it. */
typedef struct {
    const char *name;
    int (*run)(regions memory);
} embedding_test;

/* A group's tests, in the order its XML lists them. */
typedef struct {
    const char *name;
    const embedding_test *tests;
    size_t count;
} embedding_group;

/* An export to call: its name, the realm's slots it takes as arguments, and the fuel of its run
 * (0: the default 100000). */
typedef struct {
    const char *name;
    const uint32_t *slots;
    uint32_t count;
    uint64_t fuel;
} export_call;

/* A host allocator over malloc that counts its blocks and bytes, as tinyactors-core's would. */
typedef struct { size_t blocks, bytes, most, allocations, taken; } heap_count;

/* A counted allocator that refuses once it has given left blocks. */
typedef struct { heap_count count; size_t left; } ration;

/* An export to call with one argument: its name and the realm's slot it takes. */
typedef struct {
    const char *name;
    uint32_t slot;
} slot_call;

/* A new session of a program, opened in workspace on engine (NULL: the suite's), with an export
 * called: its arguments as numbers (arguments), or as values. */
typedef struct {
    ta_tinyscript_bytes name;
    const double *arguments;
    uint32_t argument_count;
    ta_tinyscript_buffer workspace;
    const ta_tinyscript_value *values;
    ta_tinyscript_engine *engine;
} call_start;

ta_tinyscript_engine *executor(void);
ta_tinyscript_status open_call(const ta_tinyscript_program *program, const call_start *start, ta_tinyscript_session **session);
int check(int truth, const char *description);
bool effect_status(ta_tinyscript_status status);
bool take_log(const ta_tinyscript_step *out);
bool read_request(ta_bytes message, ta_wire_request *request);
ta_tinyscript_status reply(ta_tinyscript_session *invocation, ta_wire_reply response);
int check_request(ta_tinyscript_step outcome, const char *method, ta_wire_reply wanted);
const ta_tinyscript_program *prepare_source(regions memory, ta_tinyscript_source input);
const ta_tinyscript_program *prepare_fixture(regions memory, const char *path);
ta_tinyscript_status run_export(ta_tinyscript_session *realm, export_call export, ta_tinyscript_step *out);
void *counted_allocate(void *context, size_t size, size_t align);
void counted_release(void *context, void *pointer, size_t size);
void *rationed_allocate(void *context, size_t size, size_t align);
void rationed_release(void *context, void *pointer, size_t size);
ta_tinyscript_status run_to_end(ta_tinyscript_session *realm, slot_call export, ta_tinyscript_step *out);
ta_tinyscript_status run_whole(ta_tinyscript_session *realm, const char *name, ta_tinyscript_step *out);
size_t image_pattern(ta_buffer image, ta_bytes pattern);

#endif
