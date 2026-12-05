/* Lowering of declarations: initializer targets, private environments, cells, script preparation,
 * var hoisting, scopes and declarators. */
#include "compiler-internal.h"

/* One-based: the function that runs the statements of every module's top level, the start or, with
 * a top-level await, the async body the start calls (d-tla-settle); 0 without modules. */
uint32_t ta_module_steps(const ta_program *program)
{
    return program->module_body ? program->module_body : program->start_function;
}

