/* The target-specific built-ins: compiles every builtins/NAME.ts, in the order of their
 * names, as one source of the built-ins' compile mode, prepares the image as the built-ins' module,
 * and writes it as C, a static const ta_tinyscript_module named ta_builtins_module with the arrays
 * it points to. Native metadata includes register code; the optional WASM output selects the
 * engine backend and embeds that module beside declaration-only metadata, with no bytecode.
 *
 *   compile-builtins DIRECTORY NAMES OUTPUT [WASM]
 *
 * It runs at build time on the machine that builds, linked with the library's objects and
 * builtins-stub.c in place of builtins-bc.c, whose module it writes. The C it writes is the same on
 * every target: values, never a struct's bytes. */
#define _XOPEN_SOURCE 700
#include "runtime.h"

#include <dirent.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { COMPILE_BYTES = 64 * 1024 * 1024, IMAGE_BYTES = 8 * 1024 * 1024, PREPARE_BYTES = 32 * 1024 * 1024, MAX_SOURCES = 256 };

static ta_digest builtins_digest;

static int fail(const char *what, const char *detail)
{
    fprintf(stderr, "compile-builtins: %s%s%s\n", what, detail ? ": " : "", detail ? detail : "");
    return 1;
}

static int by_name(const void *left, const void *right)
{
    return strcmp(*(char *const *)left, *(char *const *)right);
}

/* Every DIRECTORY/NAME.ts, joined in the order of their names, each line kept. */
static char *read_sources(const char *directory, size_t *length)
{
    DIR *dir = opendir(directory);
    if (!dir) return NULL;
    char *names[MAX_SOURCES];
    size_t count = 0;
    for (struct dirent *entry; (entry = readdir(dir)) != NULL;) {
        size_t n = strlen(entry->d_name);
        if (n < 4 || strcmp(entry->d_name + n - 3, ".ts") != 0 || entry->d_name[0] == '.') continue;
        if (count == MAX_SOURCES) break;
        names[count++] = strdup(entry->d_name);
    }
    closedir(dir);
    qsort(names, count, sizeof names[0], by_name);
    size_t capacity = 1 << 16, used = 0;
    char *text = malloc(capacity);
    for (size_t i = 0; text && i < count; ++i) {
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", directory, names[i]);
        FILE *file = fopen(path, "rb");
        if (!file) return free(text), NULL;
        for (size_t got; text && (got = fread(text + used, 1, capacity - used - 1, file)) > 0;) {
            used += got;
            if (capacity - used < 4096) text = realloc(text, capacity *= 2);
        }
        fclose(file);
        if (text) text[used++] = '\n';
        free(names[i]);
    }
    if (text) text[used] = '\0';
    *length = used;
    return text;
}

static FILE *out;

/* What goes before the element at index of a list written row elements a line. */
static const char *separator(size_t index, size_t row)
{
    return index == 0 ? "\n    " : index % row ? ", " : ",\n    ";
}
static char entry_names[1 << 16]; /* builtins-names.txt: one entry point a line. */

static void emit_bytes(const char *name, const uint8_t *bytes, size_t length)
{
    fprintf(out, "static const uint8_t %s[%zu] = {", name, length ? length : 1);
    for (size_t i = 0; i < length; ++i) fprintf(out, "%s%u", separator(i, 24), bytes[i]);
    fprintf(out, "%s};\n", length ? "\n" : "0");
}

/* A double as its bits, so NaNs and negative zeros stay what they are. */
static void emit_doubles(const char *name, const double *values, uint32_t count)
{
    fprintf(out, "static const ta_binary64 %s[%u] = {", name, count ? count : 1);
    for (uint32_t i = 0; i < count; ++i)
        fprintf(out, "%s{.bits = 0x%016" PRIx64 "u}", separator(i, 4), ((ta_binary64){.number = values[i]}).bits);
    fprintf(out, "%s};\n", count ? "\n" : "{0}");
}

static void emit_record(const char *module_name, const char *field, ta_bytes bytes)
{
    char name[128];
    snprintf(name, sizeof name, "%s_%s", module_name, field);
    emit_bytes(name, bytes.data, bytes.length);
}

/* The operand bytes each function's register code takes, read from the image's tinyscript.bc. */
static uint32_t bc_arg_counts[1 << 16];

static int read_arg_counts(const ta_tinyscript_program *module)
{
    ta_input input = {module->bc_records, 0, false};
    uint32_t entries = ta_unsigned(&input);
    for (uint32_t entry = 0; entry < entries && !input.failed; ++entry) {
        uint32_t fields[9]; /* The header ta_load_bc_section reads. */
        for (int k = 0; k < 9; ++k) fields[k] = ta_unsigned(&input);
        uint32_t def_index = fields[0], const_count = fields[2], op_count = fields[3], arg_count = fields[4];
        uint32_t handler_count = fields[5], pool_count = fields[6];
        if (def_index >= sizeof bc_arg_counts / sizeof bc_arg_counts[0]) return 0;
        bc_arg_counts[def_index] = arg_count;
        input.position += ((size_t)const_count + pool_count) * 8u + (size_t)op_count * 8u + arg_count;
        for (uint32_t k = 0; k < handler_count; ++k) {
            (void)ta_unsigned(&input), (void)ta_unsigned(&input), (void)ta_unsigned(&input);
            input.position += 2;
        }
    }
    return !input.failed;
}

static uint32_t type_index(const ta_tinyscript_program *module, const ta_type *type)
{
    return (uint32_t)(type - module->types);
}

static int emit_module(const ta_tinyscript_program *module)
{
    if ((!module->engine_image && module->global_count) || module->regexp_count || module->namespace_count || module->layout_count ||
        module->start_function || module->segment_count > 1 ||
        (module->segment_count && module->data.data != module->segments[0].bytes.data))
        return fail("a built-in's source declares what the built-ins' module cannot hold", "globals, regular expressions, "
            "namespaces, layouts, a start function or memory past its literals");
    if (!module->engine_image && !read_arg_counts(module)) return fail("the image's register code is malformed", NULL);
    fprintf(out, "/* Generated by tools/compile-builtins.c from builtins/NAME.ts: do not edit. */\n\n");
    emit_bytes("ta_builtins_digest_bytes", builtins_digest.bytes, sizeof builtins_digest.bytes);
    fprintf(out, "const uint8_t *const ta_builtins_digest = ta_builtins_digest_bytes;\n\n");
    /* Each entry point's function, in the order of enum ta_builtin_bc_id (builtins-bc.h). */
    fprintf(out, "const uint32_t ta_builtins_entries[TA_BUILTIN_BC_COUNT] = {");
    for (const char *name = entry_names; *name;) {
        size_t length = strcspn(name, "\n");
        if (!length) { /* The serializer's last line break. */
            ++name;
            continue;
        }
        const ta_prepared_function *fn = ta_find_export(module, (ta_bytes){(const uint8_t *)name, length});
        if (!fn) return fail("a built-in's export is not in the compiled module", name);
        fprintf(out, "%s%u", name == entry_names ? "" : ", ", (uint32_t)(fn - module->functions));
        name += length + (name[length] == '\n');
    }
    fprintf(out, "};\n\n");
    for (uint32_t i = 0; i < module->type_count; ++i) {
        char name[64];
        snprintf(name, sizeof name, "ta_bb_type%u", i);
        emit_bytes(name, module->types[i].arguments, module->types[i].count);
    }
    fprintf(out, "static const ta_type ta_bb_types[%u] = {\n", module->type_count ? module->type_count : 1);
    for (uint32_t i = 0; i < module->type_count; ++i)
        fprintf(out, "    {ta_bb_type%u, %u, %u},\n", i, module->types[i].count, module->types[i].result);
    fprintf(out, "};\n");
    for (uint32_t i = 0; i < module->function_count; ++i) {
        const ta_prepared_function *fn = &module->functions[i];
        char name[64];
        bool defined = i >= module->import_count;
        if (defined && !module->engine_image && (!fn->bc || fn->handler_count))
            return fail("a built-in's function has no register code", (const char *)fn->name.data);
        if (fn->name.length) snprintf(name, sizeof name, "ta_bb_name%u", i), emit_bytes(name, fn->name.data, fn->name.length);
        if (fn->source_signature)
            snprintf(name, sizeof name, "ta_bb_signature%u", i), emit_bytes(name, fn->source_signature, 1u + fn->type->count);
        if (fn->local_types) snprintf(name, sizeof name, "ta_bb_locals%u", i), emit_bytes(name, fn->local_types, fn->local_count);
        if (!fn->bc) continue;
        fprintf(out, "static const ta_bc_op ta_bb_bc%u[%u] = {\n", i, fn->bc_count);
        for (uint32_t k = 0; k < fn->bc_count; ++k) {
            const ta_bc_op *op = &fn->bc[k];
            if (op->opcode == TA_BC_GLOBAL_GET) return fail("a built-in reads a global", NULL);
            fprintf(out, "    {%u, %u, %u, %u, %u, %u, %u},\n", op->opcode, op->cost, op->dst, op->a, op->b, op->c, op->aux);
        }
        fprintf(out, "};\n");
        uint32_t arg_count = bc_arg_counts[i - module->import_count];
        if (arg_count) snprintf(name, sizeof name, "ta_bb_args%u", i), emit_bytes(name, fn->bc_args, arg_count);
        if (fn->bc_handler_count) {
            fprintf(out, "static const ta_bc_handler ta_bb_handlers%u[%u] = {\n", i, fn->bc_handler_count);
            for (uint32_t k = 0; k < fn->bc_handler_count; ++k) {
                const ta_bc_handler *h = &fn->bc_handlers[k];
                fprintf(out, "    {%u, %u, %u, %u, %u},\n", h->start, h->end, h->target, h->destination, h->tag);
            }
            fprintf(out, "};\n");
        }
        if (fn->constant_count) snprintf(name, sizeof name, "ta_bb_constants%u", i), emit_doubles(name, fn->constants, fn->constant_count);
        if (fn->pool_count) snprintf(name, sizeof name, "ta_bb_pool%u", i), emit_doubles(name, fn->pool, fn->pool_count);
    }
    fprintf(out, "static const ta_prepared_function ta_bb_functions[%u] = {\n", module->function_count);
    for (uint32_t i = 0; i < module->function_count; ++i) {
        const ta_prepared_function *fn = &module->functions[i];
        fprintf(out, "    {.type = &ta_bb_types[%u], .coercion = %u, .name_offset = %u, .callable_kind = %u, .source_arity = %u, "
            ".argument_reach = %u, .coercion_depth = %u, .coercion_mask = %u, .local_count = %u, .root_count = %u, "
            ".suspended_width = %u, .const_base = %u, .dropped_lanes = %u, .lanes = %u, .frame_width = %u, .fast_entry = %s, .dispatch_match = %s, .continuation = %u, .parameter_base = %u",
            type_index(module, fn->type), fn->coercion, fn->name_offset, fn->callable_kind, fn->source_arity, fn->argument_reach,
            fn->coercion_depth, fn->coercion_mask, fn->local_count, fn->root_count, fn->suspended_width, fn->const_base,
            fn->dropped_lanes, fn->lanes, fn->frame_width, fn->fast_entry ? "true" : "false", fn->dispatch_match ? "true" : "false", fn->continuation, fn->parameter_base);
        if (fn->name.length) fprintf(out, ",\n        .name = {ta_bb_name%u, %zu}", i, fn->name.length);
        if (fn->source_signature) fprintf(out, ", .source_signature = ta_bb_signature%u", i);
        if (fn->local_types) fprintf(out, ", .local_types = ta_bb_locals%u", i);
        if (fn->bc) {
            fprintf(out, ",\n        .bc = ta_bb_bc%u, .bc_count = %u", i, fn->bc_count);
            if (bc_arg_counts[i - module->import_count]) fprintf(out, ", .bc_args = ta_bb_args%u", i);
            if (fn->bc_handler_count) fprintf(out, ", .bc_handlers = ta_bb_handlers%u, .bc_handler_count = %u", i, fn->bc_handler_count);
            if (fn->constant_count) fprintf(out, ", .constants = &ta_bb_constants%u[0].number, .constant_count = %u", i, fn->constant_count);
            if (fn->pool_count) fprintf(out, ", .pool = &ta_bb_pool%u[0].number, .pool_count = %u", i, fn->pool_count);
        }
        fprintf(out, "},\n");
    }
    fprintf(out, "};\n");
    for (uint32_t t = 0; t < module->table_count; ++t) {
        fprintf(out, "static const uint32_t ta_bb_table%u[%u] = {", t, module->tables[t].length ? module->tables[t].length : 1);
        for (uint32_t k = 0; k < module->tables[t].length; ++k) fprintf(out, "%s%u", separator(k, 16), module->tables[t].slots[k]);
        fprintf(out, "%s};\n", module->tables[t].length ? "\n" : "0");
    }
    fprintf(out, "static const ta_funcref_table ta_bb_tables[%u] = {", module->table_count ? module->table_count : 1);
    for (uint32_t t = 0; t < module->table_count; ++t) fprintf(out, "{ta_bb_table%u, %u}, ", t, module->tables[t].length);
    fprintf(out, "%s};\n", module->table_count ? "" : "{0}");
    fprintf(out, "static const ta_type *const ta_bb_tags[%u] = {", module->tag_count ? module->tag_count : 1);
    for (uint32_t t = 0; t < module->tag_count; ++t) fprintf(out, "&ta_bb_types[%u], ", type_index(module, module->tags[t]));
    fprintf(out, "%s};\n", module->tag_count ? "" : "NULL");
    if (module->engine_image) {
        fprintf(out, "static const ta_global ta_bb_globals[%u] = {\n", module->global_count ? module->global_count : 1);
        for (uint32_t i = 0; i < module->global_count; ++i) {
            const ta_global *global = &module->globals[i];
            fprintf(out, "    {{.bits = 0x%016" PRIx64 "u}, %u, %u},\n", global->initial.bits, global->slot, global->type);
        }
        fprintf(out, "%s};\n", module->global_count ? "" : "{0}");
    }
    emit_record("ta_bb", "data", module->data);
    fprintf(out, "const ta_tinyscript_module ta_builtins_module = {\n"
        "    .tables = ta_bb_tables, .table_count = %u, .types = ta_bb_types, .type_count = %u,\n"
        "    .functions = ta_bb_functions, .function_count = %u, .slot_functions = ta_bb_functions,\n"
        "    .data = {ta_bb_data, %zu}, .tags = ta_bb_tags, .tag_count = %u, .exception_tag = %u,\n"
        "    .import_count = %u, .callable_version = %u,\n"
        "    .length_offset = -1, .dispatch = %u, .definition_driver = %u, .own_value_driver = %u, .iterable_driver = %u,\n"
        "    .plain_native_dispatch = %s, .explicit_abi = %s, .scalar_abi = %s,\n"
        "    .unbuilt_families = %u, .families_known = %s,\n",
        module->table_count, module->type_count, module->function_count, module->data.length, module->tag_count,
        module->exception_tag, module->import_count, module->callable_version, module->dispatch,
        module->definition_driver, module->own_value_driver, module->iterable_driver,
        module->plain_native_dispatch ? "true" : "false", module->explicit_abi ? "true" : "false",
        module->scalar_abi ? "true" : "false", module->unbuilt_families, module->families_known ? "true" : "false");
    if (module->engine_image)
        fprintf(out, "    .engine_image = true, .globals = ta_bb_globals, .global_count = %u, .mutable_globals = %u,\n",
            module->global_count, module->mutable_globals);
    fprintf(out, "    .imports = {");
    for (uint32_t k = 0; k < module->import_count; ++k) fprintf(out, "%s%u", separator(k, 16), module->imports[k]);
    fprintf(out, "%s},\n};\n", module->import_count ? "\n    " : "0");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4 && argc != 5) return fail("usage: compile-builtins DIRECTORY NAMES OUTPUT [WASM]", NULL);
    bool wasm = argc == 5;
    FILE *names = fopen(argv[2], "rb");
    size_t read = names ? fread(entry_names, 1, sizeof entry_names - 1, names) : 0;
    if (!names || ferror(names) || read == sizeof entry_names - 1) return fail("cannot read the entry points", argv[2]);
    fclose(names);
    size_t length = 0;
    char *text = read_sources(argv[1], &length);
    if (!text) return fail("cannot read the sources", argv[1]);
    uint8_t *workspace = malloc(COMPILE_BYTES), *image = malloc(IMAGE_BYTES), *prepared = malloc(PREPARE_BYTES);
    if (!workspace || !image || !prepared) return fail("out of memory", NULL);
    const ta_tinyscript_source unit = {{(const uint8_t *)"builtins.ts", 11}, {(const uint8_t *)text, length}};
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    ta_tinyscript_status status = ta_compile_linked(&(ta_compile_call){
        .request = &(ta_tinyscript_compile_request){.sources = &unit, .source_count = 1,
            .target = wasm ? TA_TINYSCRIPT_TARGET_WASM : TA_TINYSCRIPT_TARGET_BYTECODE,
            .workspace = {workspace, COMPILE_BYTES, 0}},
        /* As wide as a Proxy trap's frame (four arguments), which a built-in's property access may start. */
        .result = &compiled, .literal_base = TA_BUILTINS_LITERAL_BASE, .arity = 4, .linked = true, .builtins = true});
    if (status != TA_TINYSCRIPT_OK) {
        /* The line of the joined sources the diagnostic is on, which names its file's function. */
        size_t offset = compiled.diagnostic.offset < length ? compiled.diagnostic.offset : length, start = offset;
        while (start && text[start - 1] != '\n') --start;
        int width = (int)strcspn(text + start, "\n");
        fprintf(stderr, "compile-builtins: %s, at: %.*s\n",
            compiled.diagnostic.message ? compiled.diagnostic.message : "does not compile", width, text + start);
        return 1;
    }
    ta_prepare_call call = {.request = &(ta_tinyscript_prepare_request){.image = {image, compiled.image.length},
        .workspace = {prepared, PREPARE_BYTES, 0}}, .result = &(ta_tinyscript_prepare_result){0}, .linked = true, .builtins = true};
    if (ta_prepare_module(&call) != TA_TINYSCRIPT_OK)
        return fail("the built-ins' image does not prepare", call.result->diagnostic.message);
    ta_tinyscript_program *module = call.result->module;
    ta_link_imports(module);
    if (wasm) {
        FILE *binary = fopen(argv[4], "wb");
        if (!binary) return fail("cannot write", argv[4]);
        bool written = fwrite(image, 1, compiled.image.length, binary) == compiled.image.length;
        if (fclose(binary) != 0 || !written) return fail("cannot write", argv[4]);
    }
    /* The built-ins' fingerprint, part of a session offload's runtime ABI hash: the compiled image the
     * module below is prepared from. */
    ta_sha256 hash;
    ta_sha256_begin(&hash);
    ta_sha256_add(&hash, (ta_bytes){image, compiled.image.length});
    ta_sha256_end(&hash, &builtins_digest);
    char temporary[4096];
    snprintf(temporary, sizeof temporary, "%s.tmp", argv[3]);
    out = fopen(temporary, "w");
    if (!out) return fail("cannot write", temporary);
    int failed = emit_module(module);
    if (!failed && wasm) {
        emit_bytes("ta_builtins_wasm_bytes", image, compiled.image.length);
        fprintf(out, "const ta_bytes ta_builtins_wasm = {ta_builtins_wasm_bytes, %zu};\n", compiled.image.length);
    }
    if (fclose(out) != 0 || failed) return remove(temporary), failed ? failed : fail("cannot write", temporary);
    if (rename(temporary, argv[3]) != 0) return fail("cannot write", argv[3]);
    return 0;
}
