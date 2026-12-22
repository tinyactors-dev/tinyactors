/* Private WebAssembly encoding recipes. Nothing here is part of the machine representation. */
#ifndef TA_TINYSCRIPT_IR_WASM_H
#define TA_TINYSCRIPT_IR_WASM_H

#include "compiler-internal.h"

enum {
    TA_IR_STEP_OPCODE, TA_IR_STEP_BLOCK_TYPE, TA_IR_STEP_UNSIGNED, TA_IR_STEP_SIGNED,
    TA_IR_STEP_SIGNED64, TA_IR_STEP_DOUBLE, TA_IR_STEP_DEPTH, TA_IR_STEP_BYTE,
    TA_IR_STEP_CALL_INTRINSIC, TA_IR_STEP_CALL_DEFINITION, TA_IR_STEP_MARK,
    TA_IR_STEP_OPEN, TA_IR_STEP_CLOSE, TA_IR_STEP_CHILD, TA_IR_STEP_CHILDREN,
};

typedef struct {
    uint8_t action, argument;
    bool from_node;
} ta_ir_step;

#define TA_IR_WASM_TABLES
#define TA_IR_BACKEND_CODES
#include "ir.h"

#endif
