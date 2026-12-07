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

/* An export to call with one argument: its name and the realm's slot it takes. */
typedef struct {
    const char *name;
    uint32_t slot;
} slot_call;

/* The host protocol version every realm and invocation asks for: the suite runs under version 2,
 * then again under version 1 while version 1 ships (main). */
extern uint32_t host_protocol;

ta_tinyscript_executor *executor(void);
int check(int truth, const char *description);
bool effect_status(ta_tinyscript_status status);
bool take_log(ta_tinyscript_invocation *realm, const ta_tinyscript_outcome *out);
bool read_request(ta_bytes message, ta_wire_request *request);
ta_tinyscript_status reply(ta_tinyscript_invocation *invocation, ta_wire_reply response);
int check_request(ta_tinyscript_outcome outcome, const char *method, ta_wire_reply wanted);
const ta_tinyscript_module *prepare_source(regions memory, ta_tinyscript_source input);
const ta_tinyscript_module *prepare_fixture(regions memory, const char *path);
ta_tinyscript_status run_export(ta_tinyscript_invocation *realm, export_call export, ta_tinyscript_outcome *out);
void *counted_allocate(void *context, size_t size, size_t align);
void counted_release(void *context, void *pointer, size_t size);
ta_tinyscript_status run_to_end(ta_tinyscript_invocation *realm, slot_call export, ta_tinyscript_outcome *out);
ta_tinyscript_status run_whole(ta_tinyscript_invocation *realm, const char *name, ta_tinyscript_outcome *out);
size_t image_pattern(ta_buffer image, ta_bytes pattern);

#endif
