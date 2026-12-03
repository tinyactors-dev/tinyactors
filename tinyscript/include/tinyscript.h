#ifndef TA_TINYSCRIPT_H
#define TA_TINYSCRIPT_H

#include <stddef.h>
#include <stdint.h>

typedef struct { const uint8_t *data; size_t length; } ta_tinyscript_bytes;
typedef struct { uint8_t *data; size_t capacity; size_t length; } ta_tinyscript_buffer;

typedef enum {
    TA_TINYSCRIPT_OK,
    TA_TINYSCRIPT_INVALID,
    TA_TINYSCRIPT_UNSUPPORTED,
    TA_TINYSCRIPT_LIMIT,
    TA_TINYSCRIPT_TRAP,
    TA_TINYSCRIPT_YIELD,
    TA_TINYSCRIPT_EFFECT,
    TA_TINYSCRIPT_DONE,
    TA_TINYSCRIPT_SUSPENDED,
    TA_TINYSCRIPT_THROWN,
} ta_tinyscript_status;

typedef struct {
    const char *message;
    uint32_t source;
    uint32_t offset;
} ta_tinyscript_diagnostic;

typedef struct { ta_tinyscript_bytes name; ta_tinyscript_bytes text; } ta_tinyscript_source;

/* Name is a canonical relative path, borrowed for this call. On success,
 * the returned source bytes must stay valid until compilation returns. */
typedef ta_tinyscript_status (*ta_tinyscript_resolve_source)(void *context,
    ta_tinyscript_bytes name, ta_tinyscript_bytes *source);

typedef struct {
    const ta_tinyscript_source *sources;
    uint32_t source_count;
    uint32_t entry_source;
    uint32_t debug;
    ta_tinyscript_buffer workspace; /* Scratch. Contents discarded on return. */
    ta_tinyscript_resolve_source resolve; /* Optional. Called for missing named imports. */
    void *resolve_context;
} ta_tinyscript_compile_request;

typedef struct {
    ta_tinyscript_buffer image;
    ta_tinyscript_diagnostic diagnostic;
} ta_tinyscript_compile_result;

typedef struct ta_tinyscript_module ta_tinyscript_module;
typedef struct ta_tinyscript_invocation ta_tinyscript_invocation;

typedef struct {
    ta_tinyscript_bytes image;     /* Borrowed by the prepared module. */
    ta_tinyscript_buffer workspace; /* Retained by the prepared module. */
} ta_tinyscript_prepare_request;

typedef struct {
    ta_tinyscript_module *module;
    ta_tinyscript_diagnostic diagnostic;
} ta_tinyscript_prepare_result;

typedef struct {
    ta_tinyscript_bytes name;
    const double *arguments;
    uint32_t argument_count;
    ta_tinyscript_buffer workspace; /* Exclusive to this invocation. */
    ta_tinyscript_bytes input; /* UTF-8 bytes for args[0], borrowed until completion. */
} ta_tinyscript_invoke_request;

typedef enum {
    TA_TINYSCRIPT_LOG_NUMBER,
    TA_TINYSCRIPT_LOG_TEXT,
    TA_TINYSCRIPT_LOG_ARGUMENTS,
    TA_TINYSCRIPT_CLOCK_NOW,
    TA_TINYSCRIPT_RANDOM_NEXT,
    TA_TINYSCRIPT_YIELD_NUMBER,
} ta_tinyscript_effect_kind;

typedef struct {
    uint32_t effect_kind;
    uint32_t has_result;
    double number;
    ta_tinyscript_bytes text;
    uint64_t instructions;
    uint64_t request;
} ta_tinyscript_outcome;

typedef struct ta_tinyscript_compiler ta_tinyscript_compiler;

/* The compiler retains its workspace. Use separate scratch for compile_with,
 * and serialize calls to a compiler. Already emitted images are independent. */
ta_tinyscript_status ta_tinyscript_compiler_init(ta_tinyscript_buffer workspace,
                                                ta_tinyscript_compiler **compiler);
ta_tinyscript_status ta_tinyscript_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result);
ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result);
ta_tinyscript_status ta_tinyscript_prepare(const ta_tinyscript_prepare_request *request,
                                          ta_tinyscript_prepare_result *result);
ta_tinyscript_status ta_tinyscript_invoke(const ta_tinyscript_module *module,
                                         const ta_tinyscript_invoke_request *request,
                                         ta_tinyscript_invocation **invocation);
ta_tinyscript_status ta_tinyscript_run(ta_tinyscript_invocation *invocation, uint64_t fuel,
                                      ta_tinyscript_outcome *outcome);
ta_tinyscript_status ta_tinyscript_ack(ta_tinyscript_invocation *invocation);
typedef enum {
    TA_TINYSCRIPT_NEXT,
    TA_TINYSCRIPT_RETURN,
    TA_TINYSCRIPT_THROW,
} ta_tinyscript_resume_kind;

typedef struct {
    uint32_t kind;
    uint64_t request;
    double number;
} ta_tinyscript_resume_request;

ta_tinyscript_status ta_tinyscript_resume(ta_tinyscript_invocation *invocation,
                                         const ta_tinyscript_resume_request *request);
ta_tinyscript_status ta_tinyscript_reply(ta_tinyscript_invocation *invocation, uint64_t request,
                                        double number);
ta_tinyscript_status ta_tinyscript_disassemble(const ta_tinyscript_module *module,
                                              ta_tinyscript_buffer *output);

#endif
