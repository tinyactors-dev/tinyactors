/*
 * Compiler bridge for the full @tinyactors/tinyscript module (tinyscript.wasm).
 * Linked beside src/js.c; omitted in tinyscript-runtime.wasm, which links
 * src/no-compile.c instead.
 */
#include "js.h"

enum {
    INITIAL_COMPILE_WORKSPACE = 4u * 1024u * 1024u,
    MAX_COMPILE_WORKSPACE = 64u * 1024u * 1024u,
    INITIAL_IMAGE_BYTES = 256u * 1024u,
    MAX_IMAGE_BYTES = 16u * 1024u * 1024u
};

typedef struct {
    ta_tinyscript_source *entries;
    uint32_t count;
    uint32_t capacity;
} source_list;

typedef struct {
    ta_tinyscript_script *entries;
    uint32_t count;
    uint32_t capacity;
} script_list;

static source_list staged_sources;
static source_list staged_files;
static script_list staged_scripts;

static uint8_t *duplicate_slice(const uint8_t *source, size_t length)
{
    size_t allocation = length > 0u ? length : 1u;
    uint8_t *copy = ts_js_alloc(allocation, 8u);
    if (copy == NULL) return NULL;
    ts_js_copy(copy, source, length);
    return copy;
}

static void free_slice(const uint8_t *pointer, size_t length)
{
    if (pointer == NULL) return;
    size_t allocation = length > 0u ? length : 1u;
    ts_js_free((void *)(uintptr_t)pointer, allocation);
}

static void free_source_list(source_list *list)
{
    for (uint32_t index = 0u; index < list->count; ++index) {
        free_slice(list->entries[index].name.data, list->entries[index].name.length);
        free_slice(list->entries[index].text.data, list->entries[index].text.length);
    }
    if (list->entries != NULL) {
        ts_js_free(list->entries, list->capacity * sizeof(ta_tinyscript_source));
    }
    *list = (source_list){0};
}

static void free_script_list(script_list *list)
{
    for (uint32_t index = 0u; index < list->count; ++index) {
        free_slice(list->entries[index].export_name.data, list->entries[index].export_name.length);
        free_slice(list->entries[index].declare_name.data, list->entries[index].declare_name.length);
    }
    if (list->entries != NULL) {
        ts_js_free(list->entries, list->capacity * sizeof(ta_tinyscript_script));
    }
    *list = (script_list){0};
}

static int grow_sources(source_list *list)
{
    if (list->count < list->capacity) return 1;
    uint32_t next_capacity = list->capacity == 0u ? 8u : list->capacity * 2u;
    ta_tinyscript_source *grown = ts_js_alloc(next_capacity * sizeof(ta_tinyscript_source), 8u);
    if (grown == NULL) return 0;
    for (uint32_t index = 0u; index < list->count; ++index) grown[index] = list->entries[index];
    if (list->entries != NULL) ts_js_free(list->entries, list->capacity * sizeof(ta_tinyscript_source));
    list->entries = grown;
    list->capacity = next_capacity;
    return 1;
}

static int grow_scripts(script_list *list)
{
    if (list->count < list->capacity) return 1;
    uint32_t next_capacity = list->capacity == 0u ? 4u : list->capacity * 2u;
    ta_tinyscript_script *grown = ts_js_alloc(next_capacity * sizeof(ta_tinyscript_script), 8u);
    if (grown == NULL) return 0;
    for (uint32_t index = 0u; index < list->count; ++index) grown[index] = list->entries[index];
    if (list->entries != NULL) ts_js_free(list->entries, list->capacity * sizeof(ta_tinyscript_script));
    list->entries = grown;
    list->capacity = next_capacity;
    return 1;
}

static int text_contains(const char *haystack, const char *needle)
{
    if (haystack == NULL || needle == NULL) return 0;
    for (size_t outer = 0u; haystack[outer] != '\0'; ++outer) {
        size_t inner = 0u;
        while (needle[inner] != '\0' && haystack[outer + inner] == needle[inner]) inner++;
        if (needle[inner] == '\0') return 1;
    }
    return 0;
}

uint32_t ts_js_has_compiler(void) { return 1u; }

TS_JS void ts_js_compile_reset(void)
{
    free_source_list(&staged_sources);
    free_source_list(&staged_files);
    free_script_list(&staged_scripts);
}

TS_JS uint32_t ts_js_compile_add_file(uint32_t name_length, uint32_t text_length, uint32_t is_source)
{
    size_t total = (size_t)name_length + text_length;
    uint8_t *scratch = ts_js_scratch_data();
    if (name_length == 0u || scratch == NULL || total > ts_js_scratch_capacity()) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    source_list *target = is_source != 0u ? &staged_sources : &staged_files;
    if (!grow_sources(target)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    uint8_t *name_copy = duplicate_slice(scratch, name_length);
    if (name_copy == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    uint8_t *text_copy = duplicate_slice(scratch + name_length, text_length);
    if (text_copy == NULL) {
        free_slice(name_copy, name_length);
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    target->entries[target->count++] = (ta_tinyscript_source){
        .name = {name_copy, name_length},
        .text = {text_copy, text_length},
    };
    return (uint32_t)TA_TINYSCRIPT_OK;
}

TS_JS uint32_t ts_js_compile_script_entry(uint32_t source_index, uint32_t export_length, uint32_t declare_length)
{
    size_t total = (size_t)export_length + declare_length;
    uint8_t *scratch = ts_js_scratch_data();
    if (export_length == 0u || scratch == NULL || total > ts_js_scratch_capacity()) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    if (!grow_scripts(&staged_scripts)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    uint8_t *export_copy = duplicate_slice(scratch, export_length);
    if (export_copy == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    uint8_t *declare_copy = NULL;
    if (declare_length > 0u) {
        declare_copy = duplicate_slice(scratch + export_length, declare_length);
        if (declare_copy == NULL) {
            free_slice(export_copy, export_length);
            return (uint32_t)TA_TINYSCRIPT_LIMIT;
        }
    }
    staged_scripts.entries[staged_scripts.count++] = (ta_tinyscript_script){
        .source = source_index,
        .export_name = {export_copy, export_length},
        .declare_name = {declare_copy, declare_length},
    };
    return (uint32_t)TA_TINYSCRIPT_OK;
}

TS_JS uint32_t ts_js_compile_run(uint32_t entry_source, uint32_t target, uint32_t debug)
{
    if (staged_sources.count == 0u || entry_source >= staged_sources.count) {
        ta_tinyscript_diagnostic diagnostic = {"no source staged for compilation", 0u, 0u, {NULL, 0u}};
        ts_js_set_diagnostic(TA_TINYSCRIPT_INVALID, &diagnostic);
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    size_t workspace_size = INITIAL_COMPILE_WORKSPACE;
    size_t image_size = INITIAL_IMAGE_BYTES;
    uint8_t *workspace = NULL;
    uint8_t *image = NULL;
    ta_tinyscript_compile_result result = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;

    for (;;) {
        workspace = ts_js_alloc(workspace_size, 8u);
        image = ts_js_alloc(image_size, 8u);
        if (workspace == NULL || image == NULL) {
            ts_js_free(workspace, workspace_size);
            ts_js_free(image, image_size);
            ta_tinyscript_diagnostic diagnostic = {"out of WebAssembly memory", 0u, 0u, {NULL, 0u}};
            ts_js_set_diagnostic(TA_TINYSCRIPT_LIMIT, &diagnostic);
            return (uint32_t)TA_TINYSCRIPT_LIMIT;
        }
        ta_tinyscript_compile_request request = {
            .sources = staged_sources.entries,
            .source_count = staged_sources.count,
            .entry_source = entry_source,
            .debug = debug != 0u ? 1u : 0u,
            .workspace = {workspace, workspace_size, 0u},
            .files = staged_files.count > 0u ? staged_files.entries : NULL,
            .file_count = staged_files.count,
            .scripts = staged_scripts.count > 0u ? staged_scripts.entries : NULL,
            .script_count = staged_scripts.count,
            .target = target,
        };
        result = (ta_tinyscript_compile_result){.image = {image, image_size, 0u}};
        status = ta_tinyscript_compile(&request, &result);
        if (status != TA_TINYSCRIPT_LIMIT) break;
        const char *message = result.diagnostic.message;
        int need_image = text_contains(message, "output buffer");
        int need_workspace = text_contains(message, "workspace");
        if (!need_image && !need_workspace) break;
        if (need_image && image_size < MAX_IMAGE_BYTES) {
            ts_js_free(workspace, workspace_size);
            ts_js_free(image, image_size);
            image_size *= 2u;
            continue;
        }
        if (need_workspace && workspace_size < MAX_COMPILE_WORKSPACE) {
            ts_js_free(workspace, workspace_size);
            ts_js_free(image, image_size);
            workspace_size *= 2u;
            continue;
        }
        break;
    }

    if (status == TA_TINYSCRIPT_OK) {
        ts_bytes_buffer *output = ts_js_output_buffer();
        output->length = 0u;
        if (result.image.length > 0u && ts_js_reserve(output, result.image.length)) {
            ts_js_copy(output->data, image, result.image.length);
            output->length = result.image.length;
        } else if (result.image.length > 0u) {
            ta_tinyscript_diagnostic diagnostic = {"out of WebAssembly memory", 0u, 0u, {NULL, 0u}};
            ts_js_set_diagnostic(TA_TINYSCRIPT_LIMIT, &diagnostic);
            status = TA_TINYSCRIPT_LIMIT;
        }
    } else {
        /* Copy diagnostic strings before freeing workspace (diagnostic.name is
         * borrowed from workspace). */
        ts_js_set_diagnostic(status, &result.diagnostic);
    }

    ts_js_free(workspace, workspace_size);
    ts_js_free(image, image_size);
    return (uint32_t)status;
}
