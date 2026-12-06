/* Image preparation: register blocks over numeric regions, constant-return tables, ABI and
 * callable records, literal layouts. */
#include "runtime.h"
typedef enum { TA_CONSTANT, TA_LOCAL, TA_TEMPORARY } ta_operand_kind;

typedef struct {
    ta_operand_reference operands[TA_REGION_INSTRUCTIONS];
    ta_numeric_operation operations[TA_REGION_OPERATIONS];
    uint32_t operand_count;
    uint8_t operation_count;
    bool guarded;
    bool writes;
    bool cell_writes;
    bool has_dispatch;
} ta_region_builder;

static bool ta_region_operand(ta_region_builder *builder, const ta_instruction *operation)
{
    if (builder->writes || builder->cell_writes) return false; /* A mutation must finish the expression. */
    uint8_t opcode = operation->register_opcode ? operation->register_opcode : operation->opcode;
    if (opcode == TA_OP_LOCAL_GET) {
        builder->operands[builder->operand_count++] = (ta_operand_reference){
            .index = operation->argument, .kind = TA_LOCAL,
        };
        return true;
    }
    if (opcode == TA_OP_F64_CONST || opcode == TA_OP_I32_CONST || opcode == TA_OP_I64_CONST) {
        builder->operands[builder->operand_count++] = (ta_operand_reference){
            .constant = operation->number, .kind = TA_CONSTANT,
        };
        return true;
    }
    /* i32 lanes are already represented as exact signed doubles. */
    if (opcode == TA_OP_I64_REINTERPRET_F64 || opcode == TA_OP_F64_REINTERPRET_I64 ||
        opcode == TA_OP_F64_CONVERT_I32_S) return builder->operand_count > 0;
    /* value_arithmetic's operator is a constant above its two values: SUB, MUL and DIV take
     * a register operation of their own, which computes on two numbers and leaves the rest
     * to the import. */
    /* value_relational's operator is a constant above its two values likewise: each of < > <= >=
     * compares two numbers in a register and leaves the rest to the import. */
    if (opcode == TA_REG_VALUE_RELATIONAL) {
        if (builder->operand_count < 3 || builder->operation_count == TA_REGION_OPERATIONS ||
            builder->operands[builder->operand_count - 1].kind != TA_CONSTANT) return false;
        double constant = builder->operands[builder->operand_count - 1].constant;
        int symbol = constant >= 0 && constant <= 255 ? (int)constant : -1;
        opcode = symbol == TA_OP_F64_LT ? TA_REG_VALUE_LT : symbol == TA_OP_F64_GT ? TA_REG_VALUE_GT :
            symbol == TA_OP_F64_LE ? TA_REG_VALUE_LE : symbol == TA_OP_F64_GE ? TA_REG_VALUE_GE : 0;
        if (!opcode) return false;
        --builder->operand_count;
    }
    if (opcode == TA_REG_VALUE_ARITHMETIC) {
        if (builder->operand_count < 3 || builder->operation_count == TA_REGION_OPERATIONS ||
            builder->operands[builder->operand_count - 1].kind != TA_CONSTANT) return false;
        double constant = builder->operands[builder->operand_count - 1].constant;
        int symbol = constant >= 0 && constant <= 255 ? (int)constant : -1;
        opcode = symbol == TA_OP_F64_SUB ? TA_REG_VALUE_SUBTRACT : symbol == TA_OP_F64_MUL ? TA_REG_VALUE_MULTIPLY :
            symbol == TA_OP_F64_DIV ? TA_REG_VALUE_DIVIDE : 0;
        if (!opcode) return false;
        --builder->operand_count;
    }
    if (opcode == TA_REG_CELL_WRITE) {
        if (builder->operation_count == TA_REGION_OPERATIONS || builder->operand_count != 2) return false;
        ta_operand_reference right = builder->operands[--builder->operand_count];
        ta_operand_reference left = builder->operands[--builder->operand_count];
        builder->cell_writes = builder->guarded = true;
        builder->operations[builder->operation_count++] = (ta_numeric_operation){left, right, opcode, {0}};
        return true;
    }
    if (opcode == TA_REG_DISPATCH_1) {
        uint32_t width = operation->block_end;
        if (builder->operation_count == TA_REGION_OPERATIONS || builder->operand_count < width ||
            builder->operands[builder->operand_count - 1].kind != TA_CONSTANT ||
            builder->operands[builder->operand_count - 1].constant != 1.0) return false;
        for (uint32_t pad = 0; pad + 4 < width; ++pad)
            if (builder->operands[builder->operand_count - 2 - pad].kind != TA_CONSTANT) return false;
        builder->operand_count -= width - 3;
        ta_operand_reference argument = builder->operands[--builder->operand_count];
        ta_operand_reference callee = builder->operands[--builder->operand_count];
        ta_operand_reference receiver = builder->operands[--builder->operand_count];
        builder->guarded = builder->has_dispatch = true;
        uint32_t index = builder->operation_count++;
        builder->operations[index] = (ta_numeric_operation){receiver, callee, opcode, argument};
        builder->operands[builder->operand_count++] = (ta_operand_reference){.index = index, .kind = TA_TEMPORARY};
        return true;
    }
    bool integral = opcode >= TA_OP_F64_CEIL && opcode <= TA_OP_F64_NEAREST;
    bool unary = integral || opcode == TA_REG_INTRINSIC_BINDING || opcode == TA_REG_LOOKUP_RETURN || opcode == TA_REG_TO_INT32 || opcode == TA_OP_I32_CLZ || opcode == TA_OP_I32_EQZ || opcode == TA_OP_F64_NEG || opcode == TA_REG_BOX_NUMBER || opcode == TA_REG_TO_NUMBER || opcode == TA_REG_ITER_STEP || opcode == TA_REG_CELL_READ;
    bool relational = opcode >= TA_REG_VALUE_LT && opcode <= TA_REG_VALUE_GE;
    bool binary = relational || opcode == TA_REG_VALUE_ADD || opcode == TA_REG_VALUE_SUBTRACT || opcode == TA_REG_VALUE_MULTIPLY || opcode == TA_REG_VALUE_DIVIDE || opcode == TA_REG_CALL_UNARY || opcode == TA_OP_I32_MUL || opcode == TA_OP_I32_EQ || opcode == TA_OP_I64_EQ || (opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE) ||
        (opcode >= TA_OP_F64_ADD && opcode <= TA_OP_F64_MAX) ||
        opcode == TA_REG_REMAINDER || opcode == TA_REG_CASE_INDEX || opcode == TA_REG_ARRAY_READ || opcode == TA_REG_DEFAULT || opcode == TA_REG_MAP_GET || opcode == TA_REG_MAP_HAS || opcode == TA_REG_FIELD_READ || opcode == TA_REG_VALUE_FIELD_READ || opcode == TA_REG_CLOSURE_CELL;
    bool write = opcode == TA_REG_ARRAY_WRITE;
    bool ternary = write || opcode == TA_REG_SHAPE_READ;
    if ((!unary && !binary && !ternary) || builder->operation_count == TA_REGION_OPERATIONS ||
        builder->operand_count < (ternary ? 3u : unary ? 1u : 2u)) return false;
    ta_operand_reference third = {0};
    if (ternary) {
        third = builder->operands[--builder->operand_count];
        builder->guarded = true;
        if (write) builder->writes = true;
    }
    if (opcode == TA_REG_ITER_STEP) builder->writes = builder->guarded = true;
    if (relational || opcode == TA_REG_INTRINSIC_BINDING || opcode == TA_REG_CALL_UNARY || opcode == TA_REG_VALUE_ADD ||
        opcode == TA_REG_VALUE_SUBTRACT || opcode == TA_REG_VALUE_MULTIPLY || opcode == TA_REG_VALUE_DIVIDE ||
        opcode == TA_REG_ARRAY_READ || opcode == TA_REG_TO_NUMBER || opcode == TA_REG_MAP_GET || opcode == TA_REG_MAP_HAS || opcode == TA_REG_FIELD_READ || opcode == TA_REG_VALUE_FIELD_READ || opcode == TA_REG_CLOSURE_CELL || opcode == TA_REG_CELL_READ) builder->guarded = true;
    ta_operand_reference right = builder->operands[--builder->operand_count];
    ta_operand_reference left = unary ? right : builder->operands[--builder->operand_count];
    if (opcode == TA_REG_LOOKUP_RETURN) {
        right = (ta_operand_reference){.kind = TA_CONSTANT, .constant = operation->argument};
        builder->guarded = true; /* Preserve the ordinary call-frame limit. */
    }
    /* Number(list[i]) can check the loaded lane in the same operation.
     * On a different type the original WASM performs full JS conversion. */
    if (opcode == TA_REG_TO_NUMBER && left.kind == TA_TEMPORARY &&
        builder->operations[left.index].opcode == TA_REG_ARRAY_READ) {
        builder->operations[left.index].opcode = TA_REG_ARRAY_NUMBER;
        builder->operands[builder->operand_count++] = left;
        return true;
    }
    uint32_t index = builder->operation_count++;
    builder->operations[index] = (ta_numeric_operation){left, right, opcode, third};
    builder->operands[builder->operand_count++] = (ta_operand_reference){.index = index, .kind = TA_TEMPORARY};
    return true;
}

typedef struct { uint32_t taken, skipped; } ta_choice_cost;

static bool ta_choice_input(const ta_instruction *op, ta_operand_reference *operand)
{
    if (op->opcode == TA_OP_LOCAL_GET) {
        *operand = (ta_operand_reference){.kind = TA_LOCAL, .index = op->argument};
    } else if (op->opcode == TA_OP_I32_CONST || op->opcode == TA_OP_F64_CONST || op->opcode == TA_OP_I64_CONST) {
        *operand = (ta_operand_reference){.kind = TA_CONSTANT, .constant = op->number};
    } else return false;
    return true;
}

/* Pure arms that differ in a single input can share the entire expression.
 * Select the input in a register and charge the length of the executed arm. */
static ta_choice_cost ta_region_choice(ta_region_builder *builder, const ta_prepared_function *fn, uint32_t pc)
{
    const ta_instruction *ops = fn->instructions;
    if (ops[pc].opcode != TA_OP_IF || ops[pc].number == (double)TA_VOID || builder->writes || !builder->operand_count)
        return (ta_choice_cost){0};
    uint32_t other = ops[pc].target;
    if (other < pc + 3 || other >= fn->count || ops[other - 1].opcode != TA_OP_ELSE) return (ta_choice_cost){0};
    uint32_t length = other - pc - 2, end = ops[other - 1].target;
    if (end > fn->count || end <= other || end - other != length + 1 || length > TA_REGION_OPERATIONS ||
        ops[end - 1].opcode != TA_OP_END || length >= TA_REGION_INSTRUCTIONS - builder->operand_count)
        return (ta_choice_cost){0};
    ta_region_builder merged = *builder;
    ta_operand_reference condition = merged.operands[--merged.operand_count];
    bool choice = false;
    for (uint32_t i = 0; i < length; ++i) {
        const ta_instruction *left = &ops[pc + 1 + i], *right = &ops[other + i];
        ta_operand_reference a, b;
        if (ta_choice_input(left, &a) && ta_choice_input(right, &b)) {
            if (left->opcode != right->opcode || left->bits != right->bits || left->argument != right->argument) {
                if (choice || merged.operation_count == TA_REGION_OPERATIONS) return (ta_choice_cost){0};
                uint32_t index = merged.operation_count++;
                merged.operations[index] = (ta_numeric_operation){.left = condition, .opcode = TA_REG_SELECT,
                    .right = a, .third = b};
                merged.operands[merged.operand_count++] = (ta_operand_reference){.index = index, .kind = TA_TEMPORARY};
                choice = true;
                continue;
            }
        } else if (left->opcode != right->opcode || left->opcode < TA_OP_F64_ADD || left->opcode > TA_OP_F64_MAX)
            return (ta_choice_cost){0};
        if (!ta_region_operand(&merged, left)) return (ta_choice_cost){0};
    }
    if (merged.operand_count != builder->operand_count) return (ta_choice_cost){0};
    *builder = merged;
    return (ta_choice_cost){.taken = end - pc, .skipped = length + 1};
}

/* A numeric block's registers are bytes: its function's locals, its temporaries and its constants
 * in all. A function with more locals than that runs without blocks. */
enum { TA_REGISTERS = 256 };

typedef struct {
    double values[TA_REGISTERS];
    uint32_t first;
    uint32_t count;
} ta_register_constants;

static bool ta_register_for(ta_register_constants *pool, ta_operand_reference operand, uint8_t *reg)
{
    if (operand.kind == TA_LOCAL) {
        *reg = (uint8_t)operand.index;
    } else if (operand.kind == TA_TEMPORARY) {
        *reg = (uint8_t)(pool->first - TA_REGION_OPERATIONS + operand.index);
    } else {
        /* Bytewise identity keeps negative zero distinct. */
        uint64_t bits = (ta_binary64){.number = operand.constant}.bits;
        uint32_t i = 0;
        while (i < pool->count && (ta_binary64){.number = pool->values[i]}.bits != bits) ++i;
        if (i == pool->count) {
            if (pool->first + i >= TA_REGISTERS) return false;
            pool->values[pool->count++] = operand.constant;
        }
        *reg = (uint8_t)(pool->first + i);
    }
    return true;
}

typedef struct {
    ta_register_op ops[TA_BLOCK_OPERATIONS];
    uint8_t thirds[TA_BLOCK_OPERATIONS];
    ta_block_resume resumes[TA_BLOCK_OPERATIONS];
    uint32_t resume_count;
    bool has_thirds;
    uint32_t count;
    uint32_t linear_end;
    uint32_t next;
    uint32_t taken;
    uint32_t cost;
    uint8_t condition;
    bool branch_on_zero;
    bool extended;
    bool writes;
    bool cell_writes;
    bool has_dispatch;
} ta_block_builder;

/* A block being built and the constants its registers take. */
typedef struct { ta_register_constants *pool; ta_block_builder *block; } ta_block_build;

static bool ta_register_expression(ta_block_build build, const ta_region_builder *expression, uint8_t *result)
{
    ta_register_constants *pool = build.pool;
    ta_block_builder *block = build.block;
    for (uint32_t i = 0; i < expression->operation_count; ++i) {
        const ta_numeric_operation *op = &expression->operations[i];
        ta_register_op prepared = {.opcode = op->opcode, .destination = (uint8_t)(pool->first - TA_REGION_OPERATIONS + i)};
        if (!ta_register_for(pool, op->left, &prepared.left) ||
            !ta_register_for(pool, op->right, &prepared.right)) return false;
        if (op->opcode >= TA_REG_REMAINDER || op->opcode == TA_OP_I64_EQ || op->opcode == TA_OP_I32_MUL ||
            op->opcode == TA_OP_I32_CLZ) block->extended = true;
        /* Each operation keeps its own third operand: a block may hold several writes or shape reads. */
        if (op->opcode == TA_REG_SELECT || op->opcode == TA_REG_ARRAY_WRITE ||
            op->opcode == TA_REG_SHAPE_READ || op->opcode == TA_REG_DISPATCH_1) {
            block->has_thirds = true;
            if (!ta_register_for(pool, op->third, &block->thirds[block->count])) return false;
        }
        block->ops[block->count++] = prepared;
    }
    return expression->operand_count == 0 || ta_register_for(pool, expression->operands[0], result);
}

/* Register expressions consume only their own inputs. Values held beneath
 * them, for example a resolved callee, stay rooted on the WASM stack. */
static bool ta_prepare_block(const ta_prepared_function *fn, uint32_t start, ta_block_build build)
{
    ta_block_builder *block = build.block;
    uint32_t pc = start, expressions = 0;
    /* The instructions the block covers in order: up to its first jump, which it follows. */
    uint32_t linear_end = UINT32_MAX;
    while (pc + 1 < fn->count && block->cost < TA_BLOCK_INSTRUCTIONS &&
           block->count + TA_REGION_OPERATIONS + 1 <= TA_BLOCK_OPERATIONS) {
        const ta_instruction *current = &fn->instructions[pc];
        /* Entering a try region runs nothing: its handlers are found by range when a throw unwinds. */
        if (current->opcode == TA_OP_BLOCK || current->opcode == TA_OP_LOOP || current->opcode == TA_OP_END ||
            current->opcode == TA_OP_TRY_TABLE) {
            ++pc;
            ++block->cost;
            continue;
        }
        if (current->opcode == TA_OP_BR && !current->trims_stack && !current->carries_value) {
            /* A jump leaves the stack as it is: the block goes on at its target, so a loop's
             * back edge and its condition run as one block. */
            if (linear_end == UINT32_MAX) linear_end = pc + 1;
            pc = current->target;
            ++block->cost;
            continue;
        }
        ta_region_builder expression = {0};
        uint32_t end = pc;
        uint32_t skipped = 0, called = 0;
        while (end < fn->count && end - pc < TA_REGION_INSTRUCTIONS) {
            if (fn->instructions[end].packs_word && !expression.writes &&
                expression.operation_count < TA_REGION_OPERATIONS && end + 4 <= fn->count) {
                const ta_instruction *pack = &fn->instructions[end];
                ta_operand_reference source = pack->opcode == TA_OP_LOCAL_GET ?
                    (ta_operand_reference){.index = pack->argument, .kind = TA_LOCAL} :
                    (ta_operand_reference){.constant = pack->number, .kind = TA_CONSTANT};
                ta_operand_reference tag = {.constant = pack[2].number, .kind = TA_CONSTANT};
                uint32_t index = expression.operation_count++;
                expression.operations[index] = (ta_numeric_operation){source, tag, TA_REG_PACK_WORD, {0}};
                expression.operands[expression.operand_count++] = (ta_operand_reference){.index = index, .kind = TA_TEMPORARY};
                end += 4;
                continue;
            }
            if (ta_region_operand(&expression, &fn->instructions[end])) {
                if (fn->instructions[end].register_opcode == TA_REG_LOOKUP_RETURN)
                    called += fn->instructions[end].block_end;
                ++end;
            }
            else {
                ta_choice_cost choice = ta_region_choice(&expression, fn, end);
                if (!choice.taken) break;
                end += choice.taken;
                skipped += choice.skipped;
            }
        }
        if (end > pc && expression.operand_count == 0 && (expression.writes || expression.cell_writes)) {
            if (expression.guarded && expressions != 0)
                block->resumes[block->resume_count++] = (ta_block_resume){.position = pc, .cost = block->cost, .first = block->count};
            uint8_t unused = 0;
            if (!ta_register_expression(build, &expression, &unused)) return false;
            if (expression.writes) block->writes = true;
            if (expression.cell_writes) block->cell_writes = true;
            if (expression.has_dispatch) block->has_dispatch = true;
            block->cost += end - pc;
            ++expressions;
            pc = end;
            continue;
        }
        if (end == fn->count || end == pc || expression.operand_count != 1) break;
        const ta_instruction *terminal = &fn->instructions[end];
        /* An arm of an if with a result ends at its else, or at the end the local.set after it
         * takes the value from; WASM validation puts nothing else on the stack there. */
        bool jump_store = (terminal->opcode == TA_OP_BR && terminal->carries_value &&
            !terminal->trims_stack && fn->instructions[terminal->target].opcode == TA_OP_LOCAL_SET) ||
            (terminal->opcode == TA_OP_ELSE && terminal->target < fn->count &&
             fn->instructions[terminal->target].opcode == TA_OP_LOCAL_SET);
        bool end_store = terminal->opcode == TA_OP_END && end + 1 < fn->count &&
            fn->instructions[end + 1].opcode == TA_OP_LOCAL_SET;
        bool table = terminal->opcode == TA_OP_BR_TABLE && !terminal->carries_value && current->starts_empty;
        bool returns = fn->type->result != TA_VOID && current->starts_empty &&
            (terminal->opcode == TA_OP_RETURN || (terminal->opcode == TA_OP_END && end + 1 == fn->count));
        bool branch = table || terminal->opcode == TA_OP_IF || (terminal->opcode == TA_OP_BR_IF &&
            !terminal->trims_stack && !terminal->carries_value);
        bool discard = terminal->opcode == TA_OP_DROP;
        if (!jump_store && !end_store && !branch && !discard && !returns && terminal->opcode != TA_OP_LOCAL_SET) break;
        /* A guarded expression may return to the interpreter, at its own first instruction:
         * the expressions before it have assigned their locals, and the WASM stack holds
         * what it held at the block's entry. */
        if (expression.guarded && expressions != 0)
            block->resumes[block->resume_count++] = (ta_block_resume){.position = pc, .cost = block->cost, .first = block->count};
        uint8_t result;
        if (!ta_register_expression(build, &expression, &result)) return false;
        if (expression.writes) block->writes = true;
        if (expression.cell_writes) block->cell_writes = true;
        if (expression.has_dispatch) block->has_dispatch = true;
        block->cost += end - pc + 1 - skipped + called;
        ++expressions;
        pc = end + 1;
        if (returns) {
            block->condition = result;
            block->taken = TA_RETURN_TARGET;
            block->next = end;
            block->linear_end = linear_end == UINT32_MAX ? pc : linear_end;
            return true;
        }
        if (table) {
            block->condition = result;
            block->extended = true;
            block->taken = TA_TABLE_TARGET;
            block->next = end;
            block->linear_end = linear_end == UINT32_MAX ? pc : linear_end;
            return true;
        }
        if (branch) {
            block->condition = result;
            block->branch_on_zero = terminal->opcode == TA_OP_IF;
            block->taken = terminal->target;
            break;
        }
        if (discard) continue;
        uint8_t destination = (uint8_t)(jump_store ? fn->instructions[terminal->target].argument :
                                        end_store ? fn->instructions[end + 1].argument : terminal->argument);
        if (end_store) {
            ++pc;
            ++block->cost;
        }
        if (expression.operation_count != 0) block->ops[block->count - 1].destination = destination;
        else block->ops[block->count++] = (ta_register_op){.opcode = TA_OP_LOCAL_GET, .left = result, .right = result, .destination = destination};
        if (jump_store) {
            block->linear_end = linear_end == UINT32_MAX ? pc : linear_end;
            block->next = terminal->target + 1;
            ++block->cost;
            return true;
        }
    }
    block->linear_end = linear_end == UINT32_MAX ? pc : linear_end;
    block->next = pc;
    return block->cost != 0;
}

/* A function whose every reachable path simply selects and returns a
 * literal can supply a value directly to its caller's register expression.
 * Retain the original table and instructions for debugging and short fuel
 * slices. No code or constants are duplicated in the prepared module. */
uint32_t ta_return_table(const ta_prepared_function *fn)
{
    if (fn->type->count != 1) return 0;
    const ta_instruction *ops = fn->instructions;
    uint32_t pc = 0;
    while (pc < fn->count && ops[pc].opcode == TA_OP_BLOCK) ++pc;
    if (pc >= fn->count || ops[pc].opcode != TA_OP_LOCAL_GET || ops[pc].argument != 0) return 0;
    ++pc;
    if (fn->type->arguments[0] == TA_NUMBER) {
        if (fn->count - pc < 2 || ops[pc].opcode != TA_OP_I32_CONST ||
            ops[pc + 1].register_opcode != TA_REG_CASE_INDEX) return 0;
        pc += 2;
    } else if (fn->type->arguments[0] != TA_BOOLEAN) return 0;
    if (pc >= fn->count || pc >= TA_BLOCK_INSTRUCTIONS || ops[pc].opcode != TA_OP_BR_TABLE ||
        ops[pc].carries_value) return 0;
    for (uint32_t i = 0; i <= ops[pc].argument; ++i) {
        uint32_t target = ops[pc].jumps[i].target;
        if (target >= fn->count - 1 || ops[target + 1].opcode != TA_OP_RETURN) return 0;
        uint8_t op = ops[target].opcode;
        if (!((op == TA_OP_F64_CONST && fn->type->result == TA_NUMBER) ||
              (op == TA_OP_I32_CONST && fn->type->result == TA_BOOLEAN) ||
              (op == TA_OP_I64_CONST && fn->type->result == TA_I64))) return 0;
    }
    return pc;
}

void ta_prepare_regions(ta_prepared_function *fn, ta_arena *arena)
{
    ta_register_constants pool = {.first = fn->local_count + TA_REGION_OPERATIONS};
    fn->root_count = fn->local_count;
    fn->const_base = pool.first;
    fn->frame_width = fn->local_count;
    if (pool.first >= TA_REGISTERS || fn->count < 2) return;
    size_t before = arena->used;
    fn->blocks = ta_allocate(arena, fn->count * sizeof *fn->blocks, _Alignof(ta_numeric_block *));
    if (fn->blocks == NULL) return;
    ta_zero(fn->blocks, fn->count * sizeof *fn->blocks);
    /* A branch may enter the middle of a previously prepared sequence.
     * Prepare entries once at forward/backward targets and raw-code exits. */
    bool have_space = true;
    for (uint32_t i = 0; i < fn->count; ++i) {
        ta_instruction *op = &fn->instructions[i];
        if (op->opcode == TA_OP_BR_TABLE)
            for (uint32_t k = 0; k <= op->argument; ++k) fn->instructions[op->jumps[k].target].block_entry = true;
        if (op->opcode == TA_OP_IF || op->opcode == TA_OP_ELSE || op->opcode == TA_OP_BR || op->opcode == TA_OP_BR_IF)
            fn->instructions[op->target].block_entry = true;
        if ((op->opcode == TA_OP_IF || op->opcode == TA_OP_BR_IF) && i + 1 < fn->count)
            fn->instructions[i + 1].block_entry = true;
        if (((op->opcode == TA_OP_BR && op->carries_value && !op->trims_stack) || op->opcode == TA_OP_ELSE) &&
            op->target < fn->count && fn->instructions[op->target].opcode == TA_OP_LOCAL_SET)
            fn->instructions[op->target + 1].block_entry = true;
    }
    uint32_t covered = 0;
    for (uint32_t i = 0; i < fn->count; ++i) {
        if (i < covered && !fn->instructions[i].block_entry) continue;
        ta_block_builder block = {.taken = TA_NO_TARGET};
        uint32_t previous = pool.count;
        if (!ta_prepare_block(fn, i, (ta_block_build){&pool, &block})) {
            pool.count = previous;
            continue;
        }
        size_t bytes = block.count * sizeof block.ops[0], resumes = block.resume_count * sizeof block.resumes[0];
        ta_numeric_block *compiled = ta_allocate(arena, sizeof *compiled + bytes + _Alignof(ta_block_resume) + resumes +
                                                 (block.has_thirds ? block.count : 0), _Alignof(ta_numeric_block));
        if (compiled == NULL) { have_space = false; break; }
        compiled->next = block.next;
        compiled->taken = block.taken;
        compiled->cost = block.cost;
        compiled->condition = block.condition;
        compiled->branch_on_zero = block.branch_on_zero;
        compiled->extended = block.extended;
        compiled->count = (uint8_t)block.count;
        compiled->resume_count = (uint8_t)block.resume_count;
        ta_copy(compiled->operations, block.ops, bytes);
        compiled->thirds = block.has_thirds;
        compiled->pure_return = block.taken == TA_RETURN_TARGET && !block.writes && !block.cell_writes && !block.has_dispatch;
        compiled->fast_safe = !block.writes && !block.has_dispatch && block.taken != TA_TABLE_TARGET;
        if (block.has_thirds) ta_copy(compiled->operations + block.count, block.thirds, block.count);
        ta_copy((ta_block_resume *)(uintptr_t)ta_block_resumes(compiled), block.resumes, resumes);
        fn->blocks[i] = compiled;
        if (block.linear_end > covered) covered = block.linear_end;
    }
    double *constants = ta_allocate(arena, pool.count * sizeof(double), _Alignof(double));
    if (!have_space || constants == NULL) {
        arena->used = before;
        fn->blocks = NULL;
        return;
    }
    ta_copy(constants, pool.values, pool.count * sizeof(double));
    fn->constants = constants;
    fn->constant_count = pool.count;
    fn->frame_width = pool.first + pool.count;
    if (fn->frame_width <= TA_FAST_REGISTERS && fn->type->count >= 4 && fn->blocks[0] != NULL) {
        enum { TA_FAST_DAG_LIMIT = 8 };
        uint32_t queue[TA_FAST_DAG_LIMIT] = {0}, queued = 1;
        bool valid = true;
        for (uint32_t q = 0; q < queued && valid; ++q) {
            uint32_t at = queue[q];
            const ta_numeric_block *b = fn->blocks[at];
            if (!b || !b->fast_safe || !fn->instructions[at].starts_empty) { valid = false; break; }
            if (b->taken == TA_RETURN_TARGET) continue;
            uint32_t edges[2] = {b->next, b->taken};
            for (uint32_t e = 0; e < 2; ++e) {
                uint32_t to = edges[e];
                if (to == TA_NO_TARGET) continue;
                if (to <= at || to >= fn->count || fn->blocks[to] == NULL) { valid = false; break; }
                bool seen = false;
                for (uint32_t k = 0; k < queued; ++k) if (queue[k] == to) { seen = true; break; }
                if (!seen) {
                    if (queued == TA_FAST_DAG_LIMIT) { valid = false; break; }
                    queue[queued++] = to;
                }
            }
        }
        fn->fast_entry = valid;
    }
}

static bool ta_bind_coercion_records(ta_tinyscript_module *module)
{
    ta_input records = {module->coercion_records, 0, false};
    uint32_t count = ta_unsigned(&records);
    if (!module->dispatch || count > module->import_count) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t slot = ta_unsigned(&records), target = ta_unsigned(&records);
        if (records.failed || slot >= module->import_count || target <= module->import_count || target > module->function_count)
            return false;
        ta_prepared_function *import = &module->functions[slot];
        const ta_type *type = module->functions[target - 1].type;
        if (import->coercion || !ta_intrinsics[module->imports[slot]].coerce_mask || type->result != import->type->result ||
            !ta_equal((ta_bytes){type->arguments, type->count}, (ta_bytes){import->type->arguments, import->type->count}))
            return false;
        /* An adapter converts two neighbouring arguments at most, so the dispatch checks two. */
        unsigned mask = ta_intrinsics[module->imports[slot]].coerce_mask, offset = mask > 3u ? 1 : 0;
        if ((mask >> offset) > 3u || offset >= import->type->count) return false;
        import->coercion_depth = (uint8_t)(import->type->count - offset);
        import->coercion_mask = (uint8_t)(mask >> offset);
        import->coercion = target;
    }
    return !records.failed && records.position == records.bytes.length;
}

static bool ta_bind_abi_records(ta_tinyscript_module *module)
{
    ta_input records = {module->abi_records, 0, false};
    uint32_t count = ta_unsigned(&records);
    if (count == 0 || count > module->function_count - module->import_count) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t index = ta_unsigned(&records);
        if (index < module->import_count || index >= module->function_count) return false;
        ta_prepared_function *fn = &module->functions[index];
        ta_bytes signature = ta_slice(&records, 1u + fn->type->count);
        if (records.failed || fn->source_signature != NULL || fn->name.length == 0 ||
            ta_export_carriers[signature.data[0]] != fn->type->result) return false;
        for (uint32_t arg = 0; arg < fn->type->count; ++arg)
            if (ta_export_carriers[signature.data[arg + 1]] != fn->type->arguments[arg]) return false;
        fn->source_signature = signature.data;
    }
    return !records.failed && records.position == records.bytes.length;
}

/* Earlier Tinyscript images used a fixed import list and had no ABI
 * section. Only that layout implies the legacy boolean and input conventions. */
static bool ta_bind_callables(ta_tinyscript_module *module)
{
    ta_input entries = {module->callable_records, 0, false};
    while (entries.position < entries.bytes.length) {
        uint32_t slot = ta_unsigned(&entries);
        uint8_t kind = ta_byte(&entries);
        uint32_t arity = ta_unsigned(&entries), offset = ta_unsigned(&entries);
        /* Version 1 has no argument reach: every argument is read, so a wide spread call refuses. */
        uint8_t reach = module->callable_version >= 2 ? ta_byte(&entries) : 0;
        if (entries.failed || reach > TA_SOURCE_PARAMETERS + 1 || !module->table_count || slot < TA_FIRST_GUEST_SLOT ||
            slot >= module->tables[0].length || (kind < TA_JS_CALLABLE || kind > TA_JS_DERIVED) ||
            arity > TA_SOURCE_PARAMETERS || offset > module->data.length || module->data.length - offset < 4)
            return false;
        const uint8_t *p = module->data.data + offset;
        uint32_t units = p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        uint32_t ref = module->tables[0].slots[slot];
        if (units > (module->data.length - offset - 4) / 2 || ref <= module->import_count ||
            ref > module->function_count || module->functions[ref - 1].callable_kind) return false;
        ta_prepared_function *fn = &module->functions[ref - 1];
        fn->callable_kind = kind;
        fn->source_arity = (uint8_t)arity;
        fn->name_offset = offset;
        fn->argument_reach = reach;
    }
    return true;
}

bool ta_bind_source_text(ta_tinyscript_module *module, ta_arena *arena)
{
    if (!module->source_records.length) return true;
    if (!module->table_count) return false;
    const ta_funcref_table *table = &module->tables[0];
    if (table->length > (arena->capacity - arena->used) / sizeof(ta_bytes)) return false;
    module->source_text = ta_allocate(arena, table->length * sizeof(ta_bytes), _Alignof(ta_bytes));
    if (!module->source_text) return false;
    ta_zero(module->source_text, table->length * sizeof(ta_bytes));
    ta_input entries = {module->source_records, 0, false};
    while (entries.position < entries.bytes.length) {
        ta_bytes source = ta_read_name(&entries);
        uint32_t count = ta_unsigned(&entries);
        if (!count || count > table->length) return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t slot = ta_unsigned(&entries), start = ta_unsigned(&entries), end = ta_unsigned(&entries);
            if (entries.failed || slot < TA_FIRST_GUEST_SLOT || slot >= table->length || !table->slots[slot] ||
                !module->functions[table->slots[slot]-1].callable_kind || module->source_text[slot].data ||
                end <= start || end > source.length || (source.data[start] & 0xc0) == 0x80 ||
                (end < source.length && (source.data[end] & 0xc0) == 0x80)) return false;
            module->source_text[slot] = (ta_bytes){source.data + start, end - start};
        }
    }
    return !entries.failed;
}
typedef struct {
    const ta_instruction *instructions;
    uint32_t position, limit;
} ta_dispatch_scan;

/* Matches ta_value_is_native(id): local.get 1; i64.const (TA_NATIVE | id); i64.eq. */
static bool ta_match_native_guard(ta_dispatch_scan *scan, uint32_t *native_id)
{
    if (scan->limit - scan->position < 3) return false;
    const ta_instruction *op = scan->instructions + scan->position;
    if (op[0].opcode != TA_OP_LOCAL_GET || op[0].argument != 1) return false;
    if (op[1].opcode != TA_OP_I64_CONST || ta_tag_kind(op[1].bits) != TA_NATIVE) return false;
    if (op[2].opcode != TA_OP_I64_EQ) return false;
    *native_id = (uint32_t)op[1].bits;
    scan->position += 3;
    return true;
}

/* Verifies that table slot 1 is the plain native entry (ta_driver_native_entry or the
 * new.target == undefined branch of ta_driver_native_construct_entry) calling
 * TA_INTRINSIC_CALL_NATIVE_FRAME directly with the dispatch's operand layout. */
static bool ta_plain_native_entry(const ta_tinyscript_module *module, const ta_instruction *call, uint32_t arity)
{
    const ta_funcref_table *table = &module->tables[call->table_index];
    if (table->length <= 1 || !table->slots[1]) return false;
    uint32_t entry = table->slots[1] - 1;
    if (entry < module->import_count || entry >= module->function_count) return false;
    const ta_prepared_function *fn = &module->functions[entry];
    const ta_instruction *op = fn->instructions;
    if (!op || fn->count < arity + 5) return false;
    uint32_t at = 0;
    bool construct_branch = false;
    if (fn->count > arity + 5) {
        if (op[0].opcode != TA_OP_LOCAL_GET || op[0].argument != arity + 2) return false;
        if (op[1].opcode != TA_OP_I64_CONST || op[1].bits != ta_tag_prefix(TA_VOID)) return false;
        if (op[2].opcode != TA_OP_I64_EQ || op[3].opcode != TA_OP_IF) return false;
        at = 4;
        construct_branch = true;
    }
    if (at + arity + 5 > fn->count) return false;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 0) return false;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != arity + 1) return false;
    for (uint32_t k = 0; k < arity; ++k)
        if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 1 + k) return false;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != arity + 3) return false;
    if (op[at].opcode != TA_OP_CALL || op[at].argument >= module->import_count ||
        module->imports[op[at].argument] != TA_INTRINSIC_CALL_NATIVE_FRAME ||
        module->functions[op[at].argument].type->count != arity + 3)
        return false;
    ++at;
    if (!construct_branch) return op[at].opcode == TA_OP_END && at + 1 == fn->count;
    if (op[at].opcode != TA_OP_ELSE) return false;
    uint32_t after_if = op[at].target;
    return after_if < fn->count && op[after_if].opcode == TA_OP_END && after_if + 1 == fn->count;
}

/* The dispatch's indirect call when the dispatch ends with the plain ta_driver_dispatch_body
 * sequence, optionally preceded by top-level native-only search-protocol guards
 * (`if (callee == TA_NATIVE_X [|| callee == TA_NATIVE_Y]) { ... }`). Guest callees and any
 * non-guarded TA_NATIVE callee can then bypass the dispatch frame directly. NULL for any other
 * body (a linked image's table-less form, or an unrecognized hook). */
static const ta_instruction *ta_plain_dispatch(ta_tinyscript_module *module)
{
    const ta_prepared_function *fn = &module->functions[module->dispatch - 1];
    const ta_instruction *op = fn->instructions;
    uint32_t arity = fn->type->count - 3;
    if (!op || fn->count < arity + 8) return NULL;
    uint32_t tail = fn->count - (arity + 8);
    ta_dispatch_scan scan = {op, 0, tail};
    module->dispatch_hook_count = 0;
    while (scan.position < tail) {
        uint32_t first_native = 0, second_native = 0;
        bool has_second = false;
        if (!ta_match_native_guard(&scan, &first_native)) return NULL;
        if (scan.limit - scan.position >= 4 && op[scan.position].opcode == TA_OP_LOCAL_GET &&
            ta_match_native_guard(&scan, &second_native)) {
            if (scan.position >= tail || op[scan.position++].opcode != TA_OP_I32_OR) return NULL;
            has_second = true;
        }
        if (scan.position >= tail || op[scan.position].opcode != TA_OP_IF) return NULL;
        uint32_t next = op[scan.position].target;
        if (next <= scan.position + 1 || next > tail || op[next - 1].opcode != TA_OP_END) return NULL;
        if (module->dispatch_hook_count + (has_second ? 2u : 1u) >
            sizeof module->dispatch_hook_natives / sizeof module->dispatch_hook_natives[0])
            return NULL;
        module->dispatch_hook_natives[module->dispatch_hook_count++] = first_native;
        if (has_second) module->dispatch_hook_natives[module->dispatch_hook_count++] = second_native;
        scan.position = next;
    }
    uint32_t at = tail;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 0) return NULL;
    for (uint32_t k = 0; k < arity; ++k)
        if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 2 + k) return NULL;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 1) return NULL;
    if (op[at].opcode != TA_OP_I64_CONST || op[at++].bits != ta_tag_prefix(TA_VOID)) return NULL;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != arity + 2) return NULL;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 1) return NULL;
    if (op[at].opcode != TA_OP_CALL || op[at].argument >= module->import_count ||
        module->imports[op[at++].argument] != TA_INTRINSIC_DISPATCH_SLOT) return NULL;
    const ta_instruction *call = &op[at++];
    if (call->opcode != TA_OP_CALL_INDIRECT || call->table_index >= module->table_count ||
        call->argument >= module->type_count) return NULL;
    const ta_type *expected = &module->types[call->argument];
    if (expected->count != arity + 4 || expected->result != fn->type->result) return NULL;
    if (op[at].opcode != TA_OP_END) return NULL;
    module->plain_native_dispatch = ta_plain_native_entry(module, call, arity);
    return call;
}


bool ta_finish_abi(ta_tinyscript_module *module)
{
    if (module->array_visitor) {
        uint32_t i = module->array_visitor - 1;
        if (i < module->import_count || i >= module->function_count) return false;
        const ta_type *signature = module->functions[i].type;
        const uint8_t args[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN, TA_NUMBER, TA_BOOLEAN}; /* The wider visitor adds the last. */
        /* Version 1 is the five-parameter form, version 2 the wide form's six (d-visitor-version). */
        if (signature->result != TA_I64 || signature->count != sizeof args - 2u + module->array_visitor_version ||
            !ta_equal((ta_bytes){args, signature->count}, (ta_bytes){signature->arguments, signature->count})) return false;
    }
    if (!ta_bind_callables(module)) return false;
    module->plain_dispatch = NULL;
    module->plain_native_dispatch = false;
    module->dispatch_hook_count = 0;
    if (module->dispatch) {
        if (module->dispatch <= module->import_count || module->dispatch > module->function_count) return false;
        const ta_type *type = module->functions[module->dispatch - 1].type;
        if (type->result != TA_I64 || type->count < 3 || type->count > TA_SOURCE_PARAMETERS + 3 ||
            type->arguments[type->count - 1] != TA_BOOLEAN) return false;
        for (unsigned i = 0; i + 1 < type->count; ++i) if (type->arguments[i] != TA_I64) return false;
        module->plain_dispatch = ta_plain_dispatch(module);
    }
    if (module->definition_driver) {
        if (module->definition_driver <= module->import_count || module->definition_driver > module->function_count) return false;
        const ta_type *type = module->functions[module->definition_driver - 1].type;
        static const uint8_t arguments[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN};
        if (type->result != TA_I64 || !ta_equal((ta_bytes){type->arguments, type->count},
                                                (ta_bytes){arguments, sizeof arguments})) return false;
    }
    if (module->own_value_driver) {
        if (module->own_value_driver <= module->import_count || module->own_value_driver > module->function_count) return false;
        const ta_type *type = module->functions[module->own_value_driver - 1].type;
        static const uint8_t arguments[] = {TA_I64, TA_BOOLEAN, TA_BOOLEAN, TA_BOOLEAN};
        if (type->result != TA_VOID || !ta_equal((ta_bytes){type->arguments, type->count},
                                                 (ta_bytes){arguments, sizeof arguments})) return false;
    }
    if (module->iterable_driver) {
        if (module->iterable_driver <= module->import_count || module->iterable_driver > module->function_count) return false;
        const ta_type *type = module->functions[module->iterable_driver - 1].type;
        static const uint8_t arguments[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN};
        if (type->result != TA_I64 || !ta_equal((ta_bytes){type->arguments, type->count},
                                                (ta_bytes){arguments, sizeof arguments})) return false;
    }
    if (module->coercion_records.data && !ta_bind_coercion_records(module)) return false;
    if (module->explicit_abi) {
        if (module->abi_records.length != 0 && !ta_bind_abi_records(module)) return false;
        module->scalar_abi = true;
        return !module->input_memory || (module->memory_exported && module->pages == 2 &&
                                         module->data.length <= TA_INPUT_ADDRESS);
    }
    enum { legacy_base = 6, legacy_bigint = 13 };
    if (module->import_count != legacy_base && module->import_count != legacy_bigint) return true;
    for (uint32_t index = 0; index < module->import_count; ++index)
        if (module->imports[index] != index) return true;
    module->scalar_abi = true;
    if (module->memory_exported && module->import_count == legacy_base &&
        (module->pages != 2 || module->data.length > TA_INPUT_ADDRESS)) return false;
    module->input_memory = module->memory_exported && module->pages == 2 && module->data.length <= TA_INPUT_ADDRESS;
    return true;
}

static uint32_t ta_literal_units_hash(ta_bytes units)
{
    uint32_t hash = UINT32_C(2166136261);
    size_t i = 0;
    for (; i + 4 <= units.length; i += 4) {
        uint32_t word = (uint32_t)units.data[i] | ((uint32_t)units.data[i + 1] << 8) |
            ((uint32_t)units.data[i + 2] << 16) | ((uint32_t)units.data[i + 3] << 24);
        hash = (hash ^ word) * UINT32_C(0x9e3779b1);
    }
    for (; i < units.length; ++i) hash = (hash ^ units.data[i]) * UINT32_C(16777619);
    hash ^= hash >> 16;
    return hash;
}

typedef struct {
    uint32_t *slots;
    uint32_t mask;
    uint32_t count;
} ta_literal_index_build;

static void ta_literal_index_visit(const ta_tinyscript_module *module, ta_literal_index_build *build, uint32_t offset)
{
    ta_bytes units;
    if (offset >= module->data.length || !ta_literal_utf16_at(module->data, offset, &units)) return;
    if (units.length < 4 || units.length > 64) return;
    if (!build->slots) {
        ++build->count;
        return;
    }
    uint32_t slot = ta_literal_units_hash(units) & build->mask;
    while (build->slots[slot]) {
        ta_bytes existing;
        if (ta_literal_utf16_at(module->data, build->slots[slot] - 1, &existing) && ta_equal(existing, units)) return;
        slot = (slot + 1) & build->mask;
    }
    build->slots[slot] = offset + 1;
    ++build->count;
}

static bool ta_intrinsic_has_name_const(unsigned intrinsic)
{
    return intrinsic == TA_INTRINSIC_VALUE_READ_FIELD || intrinsic == TA_INTRINSIC_OBJECT_READ_FIELD ||
        intrinsic == TA_INTRINSIC_SHAPE_READ || intrinsic == TA_INTRINSIC_SHAPE_WRITE ||
        intrinsic == TA_INTRINSIC_STRING_EQUAL || intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD;
}

static void ta_literal_index_scan(const ta_tinyscript_module *module, ta_literal_index_build *build)
{
    for (uint32_t i = 0; i < module->layout_count; ++i) {
        const ta_record_shape *shape = module->literal_layouts[i];
        for (uint32_t k = 0; k < shape->count; ++k)
            if (shape->keys[k].type == TA_STRING && shape->keys[k].value >= 0)
                ta_literal_index_visit(module, build, (uint32_t)shape->keys[k].value);
    }
    for (uint32_t f = module->import_count; f < module->function_count; ++f) {
        const ta_prepared_function *fn = &module->functions[f];
        for (uint32_t j = 0; j < fn->count; ++j) {
            const ta_instruction *op = &fn->instructions[j];
            if (op->opcode == TA_OP_I64_CONST && ta_tag_kind(op->bits) == TA_STRING) {
                int32_t ref = (int32_t)op->bits;
                if (ref >= 0) ta_literal_index_visit(module, build, (uint32_t)ref);
            } else if (op->opcode == TA_OP_CALL && op->argument < module->import_count &&
                       ta_intrinsic_has_name_const(module->imports[op->argument])) {
                uint32_t lookback = j < 3 ? j : 3;
                for (uint32_t d = 1; d <= lookback; ++d) {
                    const ta_instruction *prev = &fn->instructions[j - d];
                    if (prev->opcode == TA_OP_I32_CONST && prev->number >= 0 && prev->number < (double)module->data.length)
                        ta_literal_index_visit(module, build, (uint32_t)(int32_t)prev->number);
                }
            }
        }
    }
}

static void ta_prepare_literal_index(ta_tinyscript_module *module, ta_arena *arena)
{
    module->length_offset = -1;
    if (!module->explicit_abi || module->data.length < 4) return;
    ta_literal_index_build count_pass = {0};
    ta_literal_index_scan(module, &count_pass);
    if (!count_pass.count) return;
    uint32_t capacity = 64;
    while (capacity < count_pass.count * 2 && capacity <= UINT32_MAX / 2) capacity *= 2;
    if (capacity > (arena->capacity - arena->used) / sizeof(uint32_t)) return;
    uint32_t *index = ta_allocate(arena, (size_t)capacity * sizeof *index, _Alignof(uint32_t));
    if (!index) return;
    ta_zero(index, (size_t)capacity * sizeof *index);
    ta_literal_index_build fill_pass = {.slots = index, .mask = capacity - 1};
    ta_literal_index_scan(module, &fill_pass);
    module->literal_index = index;
    module->literal_mask = capacity - 1;
    static const uint8_t length_units[12] = {'l', 0, 'e', 0, 'n', 0, 'g', 0, 't', 0, 'h', 0};
    uint32_t slot = ta_literal_units_hash((ta_bytes){length_units, sizeof length_units}) & module->literal_mask;
    while (index[slot]) {
        uint32_t at = index[slot] - 1;
        ta_bytes existing;
        if (ta_literal_utf16_at(module->data, at, &existing) &&
            ta_equal(existing, (ta_bytes){length_units, sizeof length_units})) {
            module->length_offset = (int32_t)at;
            break;
        }
        slot = (slot + 1) & module->literal_mask;
    }
}

bool ta_module_literal_find(const ta_tinyscript_executor *state, ta_bytes units, uint32_t *offset)
{
    const ta_tinyscript_module *module = state->module;
    if (!module->literal_index) return false;
    uint32_t mask = module->literal_mask;
    uint32_t slot = ta_literal_units_hash(units) & mask;
    while (module->literal_index[slot]) {
        uint32_t at = module->literal_index[slot] - 1;
        ta_bytes existing;
        if (ta_literal_utf16_at(module->data, at, &existing) && ta_equal(existing, units)) {
            *offset = at;
            return true;
        }
        slot = (slot + 1) & mask;
    }
    return false;
}

/* Prepare each descriptor once. It borrows the same immutable UTF-16 bytes
 * as the rest of the module and is shared by all instances and realms.
 * The high identity bit separates image layouts from managed layout handles. */
bool ta_prepare_layouts(ta_tinyscript_module *module, ta_arena *arena)
{
    if (!module->layout_records.data) {
        ta_prepare_literal_index(module, arena);
        return true;
    }
    ta_input input = {.bytes = module->layout_records};
    uint32_t total = ta_unsigned(&input);
    if (!total || total > (input.bytes.length - input.position) / 2 ||
        total > INT32_MAX || total > (arena->capacity - arena->used) / sizeof *module->literal_layouts) return false;
    module->literal_layouts = ta_allocate(arena, total * sizeof *module->literal_layouts, _Alignof(const ta_record_shape *));
    if (!module->literal_layouts) return false;
    module->layout_count = total;
    while (total) {
        uint32_t count = ta_unsigned(&input);
        if (!count || count > TA_LITERAL_FIELDS) return false;
        size_t bytes = sizeof(ta_record_shape) + count * sizeof(ta_key);
        ta_record_shape *shape = ta_allocate(arena, bytes, _Alignof(ta_record_shape));
        if (!shape) return false;
        *shape = (ta_record_shape){.identity = UINT32_C(0x80000000) | --total};
        module->literal_layouts[total] = shape;
        for (unsigned i = 0; i < count; ++i) {
            uint32_t ref = ta_unsigned(&input);
            ta_bytes name;
            if (input.failed || ref > INT32_MAX || !ta_literal_utf16_at(module->data, ref, &name) || !ta_image_field_name(name))
                return false;
            ta_key key = {.type = TA_STRING, .value = ref};
            ta_string_key_units(&key, name);
            key.hash = ta_key_hash_compute(&key);
            if (ta_shape_find(shape, &key) < shape->count) return false;
            shape->keys[shape->count++] = key;
        }
    }
    if (input.failed || input.position != input.bytes.length) return false;
    ta_prepare_literal_index(module, arena);
    return true;
}

ta_bytes ta_module_data(const ta_tinyscript_executor *state)
{
    return state->module->data;
}

bool ta_module_regexp(const ta_tinyscript_executor *state, uint32_t index, ta_bytes *program)
{
    const ta_tinyscript_module *module = state->module;
    if (index >= module->regexp_count) return false;
    *program = (ta_bytes){module->regexp_records.data + module->regexp_offsets[2 * index], module->regexp_offsets[2 * index + 1]};
    return true;
}

uint32_t *ta_regexp_workspace(ta_tinyscript_executor *state, uint32_t *words)
{
    *words = TA_REGEXP_WORDS - TA_NATIVE_JOURNAL_WORDS; /* The journal keeps the last words. */
    return state->regexp_words;
}

uint32_t *ta_regexp_grow_stack(ta_tinyscript_executor *state, ta_bytes used, uint32_t *words)
{
    if (*words > UINT32_MAX / 2) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return NULL;
    }
    uint32_t needed = *words * 2;
    bool moving = used.data == (const uint8_t *)state->regexp_stack;
    if (moving || state->regexp_stack_words < needed) {
        uint32_t *grown = state->allocator.allocate ?
            state->allocator.allocate(state->allocator.context, needed * sizeof *grown, _Alignof(uint32_t)) : NULL;
        if (!grown) {
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return NULL;
        }
        ta_copy(grown, used.data, used.length);
        if (state->regexp_stack)
            state->allocator.release(state->allocator.context, state->regexp_stack, state->regexp_stack_words * sizeof *grown);
        state->regexp_stack = grown;
        state->regexp_stack_words = needed;
    } else ta_copy(state->regexp_stack, used.data, used.length);
    *words = state->regexp_stack_words;
    return state->regexp_stack;
}

ta_native_journal *ta_native_journal_of(ta_tinyscript_executor *state)
{
    return &state->native.journal;
}

ta_guest_function ta_function_info(const ta_tinyscript_executor *state, ta_binary64 function)
{
    ta_guest_function info = {0};
    if (ta_tag_kind(function.bits) != TA_FUNCTION) return info;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(function));
    if (!slot) {
        ta_linked_function(state, function, &info);
        return info;
    }
    const ta_tinyscript_module *module = state->module;
    const ta_prepared_function *fn = &module->slot_functions[module->tables[0].slots[slot] - 1];
    return (ta_guest_function){fn->callable_kind, fn->source_arity, fn->name_offset,
        module->source_text ? module->source_text[slot] : (ta_bytes){0}, fn->argument_reach};
}
