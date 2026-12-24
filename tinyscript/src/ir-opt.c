/* Mid-level IR optimizer (docs/ir.md): runs C analysis passes (dominating TDZ check elimination,
 * unreachable tail trimming) and spec-generated bottom-up local rewrite rules (build/ir-rewrite.inc)
 * over a function's flat ta_ir arena tree before either backend emits bytes. */
#include "ir.h"

/* Backend-neutral execution points: entry (3*n), operation (3*n+1), and shared exception
 * dispatch (3*n+2). Point 0 exits the function. The graph borrows arena scratch; querying
 * must finish before allocation-free rewrites, and close must precede any allocation. */
typedef struct {
    uint32_t incoming, outgoing, live, next_read;
    bool reachable, dead_store;
} ta_ir_flow_point;

typedef struct {
    uint32_t source, target, incoming, outgoing;
} ta_ir_flow_edge;

typedef struct {
    ta_ir *ir;
    size_t saved;
    ta_ir_flow_point *points;
    ta_ir_flow_edge *edges;
    uint32_t *continuation, *handler, *order, *work, *reads;
    ta_frame_interval *intervals; /* Optional, only during final-frame queries. */
    uint32_t point_count, edge_count, edge_capacity, count, local_count;
} ta_ir_flow;

/* A call can throw or suspend even when its particular backend later fuses it into an opcode.
 * Suspension's normal successor is its resumption; lowered resume-kind tests express abrupt
 * return/throw and finally paths in the same tree. Never classify calls by backend encoding. */
static bool ta_ir_flow_call(uint8_t kind)
{
    return kind == TA_IR_CALL_INTRINSIC || kind == TA_IR_CALL_DEFINITION || kind == TA_IR_CALL_INDIRECT;
}

static void *ta_ir_flow_array(ta_arena *arena, uint32_t count, size_t width)
{
    if (width != 0 && count > SIZE_MAX / width) return NULL;
    void *array = ta_allocate(arena, (size_t)count * width, _Alignof(uint64_t));
    if (array != NULL) ta_zero(array, (size_t)count * width);
    return array;
}

/* Edges are one-based, just like tree nodes; an absent edge list is zero. */
static bool ta_ir_flow_connect(ta_ir_flow *flow, uint32_t source, uint32_t target)
{
    if (source >= flow->point_count || target >= flow->point_count ||
        flow->edge_count + 1 >= flow->edge_capacity) return false;
    uint32_t edge = ++flow->edge_count;
    flow->edges[edge] = (ta_ir_flow_edge){.source = source, .target = target,
        .incoming = flow->points[target].incoming, .outgoing = flow->points[source].outgoing};
    flow->points[target].incoming = edge;
    flow->points[source].outgoing = edge;
    return true;
}

static uint32_t ta_ir_flow_target(const ta_ir_flow *flow, uint32_t target)
{
    if (target == 0 || target >= flow->ir->count) return flow->point_count;
    return flow->ir->nodes[target].kind == TA_IR_LOOP ? 3 * target : flow->continuation[target];
}

/* Children execute before the operation, except an if's arms and a table's target metadata.
 * Exception dispatch is shared per try_table, avoiding call-count times handler-depth storage.
 * Unknown call tags conservatively reach every enclosing handler; explicit throws select the
 * innermost matching tag. Traps exit the function, never enter language exception handlers. */
static bool ta_ir_flow_node(ta_ir_flow *flow, uint32_t node)
{
    const ta_ir *ir = flow->ir;
    const ta_ir_node *entry = &ir->nodes[node];
    uint32_t start = 3 * node, operation = start + 1, dispatch = start + 2;
    if (entry->kind == TA_IR_CASE) return true;
    if (!ta_ir_flow_connect(flow, start, entry->first ? 3 * entry->first : operation)) return false;
    if (entry->kind == TA_IR_IF) {
        uint32_t condition = entry->first;
        uint32_t consequent = condition ? ir->nodes[condition].next : 0;
        uint32_t alternative = consequent ? ir->nodes[consequent].next : 0;
        if (consequent == 0) return false;
        return ta_ir_flow_connect(flow, operation, 3 * consequent) &&
            ta_ir_flow_connect(flow, operation, alternative ? 3 * alternative : flow->continuation[node]);
    }
    if (entry->kind == TA_IR_BR_TABLE) {
        if (entry->first == 0) return false;
        for (uint32_t child = ir->nodes[entry->first].next; child != 0; child = ir->nodes[child].next)
            if (ir->nodes[child].kind != TA_IR_CASE ||
                !ta_ir_flow_connect(flow, operation, ta_ir_flow_target(flow, ir->nodes[child].target))) return false;
        return true;
    }
    if (entry->kind == TA_IR_BR || entry->kind == TA_IR_BR_IF) {
        if (!ta_ir_flow_connect(flow, operation, ta_ir_flow_target(flow, entry->target))) return false;
        if (entry->kind == TA_IR_BR) return true;
    }
    if (entry->kind == TA_IR_THROW) {
        uint32_t handler = flow->handler[node];
        while (handler != 0 && ir->nodes[handler].index != entry->index) handler = flow->handler[handler];
        return ta_ir_flow_connect(flow, operation, handler ? ta_ir_flow_target(flow, ir->nodes[handler].target) : 0);
    }
    if (entry->kind == TA_IR_RETURN || entry->kind == TA_IR_UNREACHABLE)
        return ta_ir_flow_connect(flow, operation, 0);
    if (ta_ir_flow_call(entry->kind) && flow->handler[node] != 0 &&
        !ta_ir_flow_connect(flow, operation, 3 * flow->handler[node] + 2)) return false;
    if (entry->kind == TA_IR_TRY_TABLE) {
        if (!ta_ir_flow_connect(flow, dispatch, ta_ir_flow_target(flow, entry->target)) ||
            !ta_ir_flow_connect(flow, dispatch, flow->handler[node] ? 3 * flow->handler[node] + 2 : 0)) return false;
    }
    return ta_ir_flow_connect(flow, operation, flow->continuation[node]);
}

static bool ta_ir_flow_begin(ta_ir_flow *flow, ta_ir *ir, uint32_t root)
{
    *flow = (ta_ir_flow){0};
    if (ir->failed || ir->arena == NULL || root == 0 || root >= ir->count || ir->count > UINT32_MAX / 6) return false;
    /* Only borrow the main gap: overflow blocks cannot be rewound by restoring used. A short
     * gap declines analysis, without changing ir->failed or exhausting compilation's arena. */
    ta_arena scratch = *ir->arena;
    scratch.spill = NULL;
    flow->ir = ir;
    flow->saved = scratch.used;
    flow->point_count = 3 * ir->count;
    flow->edge_capacity = 6 * ir->count;
    flow->points = ta_ir_flow_array(&scratch, flow->point_count, sizeof *flow->points);
    flow->edges = ta_ir_flow_array(&scratch, flow->edge_capacity, sizeof *flow->edges);
    flow->continuation = ta_ir_flow_array(&scratch, ir->count, sizeof *flow->continuation);
    flow->handler = ta_ir_flow_array(&scratch, ir->count, sizeof *flow->handler);
    flow->order = ta_ir_flow_array(&scratch, ir->count, sizeof *flow->order);
    flow->work = ta_ir_flow_array(&scratch, flow->point_count, sizeof *flow->work);
    if (flow->points == NULL || flow->edges == NULL || flow->continuation == NULL ||
        flow->handler == NULL || flow->order == NULL || flow->work == NULL) return false;
    flow->order[flow->count++] = root;
    for (uint32_t at = 0; at < flow->count; ++at) {
        uint32_t node = flow->order[at];
        const ta_ir_node *entry = &ir->nodes[node];
        if (entry->kind == TA_IR_LOCAL_GET || entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
            if (entry->index == UINT32_MAX) return false;
            if (flow->local_count <= entry->index) flow->local_count = entry->index + 1;
        }
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (child >= ir->count || ir->nodes[child].parent != node || flow->count >= ir->count) return false;
            flow->order[flow->count++] = child;
            flow->handler[child] = entry->kind == TA_IR_TRY_TABLE ? node : flow->handler[node];
            uint32_t next = ir->nodes[child].next;
            if (next >= ir->count) return false;
            flow->continuation[child] = next ? 3 * next : 3 * node + 1;
            if (entry->kind == TA_IR_IF)
                flow->continuation[child] = child == entry->first ? 3 * node + 1 : flow->continuation[node];
            else if (entry->kind == TA_IR_BR_TABLE && child == entry->first)
                flow->continuation[child] = 3 * node + 1;
        }
    }
    for (uint32_t at = 0; at < flow->count; ++at)
        if (!ta_ir_flow_node(flow, flow->order[at])) return false;
    flow->reads = ta_ir_flow_array(&scratch, flow->local_count, sizeof *flow->reads);
    if (flow->reads == NULL) return false;
    uint32_t count = 0;
    flow->points[3 * root].reachable = true;
    flow->work[count++] = 3 * root;
    while (count != 0) {
        uint32_t point = flow->work[--count];
        for (uint32_t edge = flow->points[point].outgoing; edge != 0; edge = flow->edges[edge].outgoing) {
            uint32_t target = flow->edges[edge].target;
            if (flow->points[target].reachable) continue;
            flow->points[target].reachable = true;
            flow->work[count++] = target;
        }
    }
    for (uint32_t at = 0; at < flow->count; ++at) {
        uint32_t node = flow->order[at], point = 3 * node + 1;
        const ta_ir_node *entry = &ir->nodes[node];
        if (!flow->points[point].reachable) continue;
        if (entry->kind == TA_IR_LOCAL_GET) {
            flow->points[point].next_read = flow->reads[entry->index];
            flow->reads[entry->index] = point;
        } else if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
            flow->points[point].dead_store = true;
        }
    }
    ir->arena->used = scratch.used;
    return true;
}

static void ta_ir_flow_end(ta_ir_flow *flow)
{
    flow->ir->arena->used = flow->saved;
    *flow = (ta_ir_flow){0};
}

static void ta_ir_flow_interval(ta_ir_flow *flow, uint32_t local, uint32_t point)
{
    if (flow->intervals == NULL) return;
    ta_frame_interval *interval = &flow->intervals[local];
    if (point < interval->first) interval->first = point;
    if (point > interval->last) interval->last = point;
}

static void ta_ir_flow_local(ta_ir_flow *flow, uint32_t local, uint8_t *live)
{
    const ta_ir *ir = flow->ir;
    /* Local+1 is a generation, not a bit matrix. No point clearing or whole-tree scan is
     * needed between locals; only this local's reachable reads seed its propagation. */
    uint32_t generation = local + 1;
    uint32_t count = 0;
    for (uint32_t point = flow->reads[local]; point != 0; point = flow->points[point].next_read) {
        flow->points[point].live = generation;
        flow->work[count++] = point;
    }
    /* Monotone backward propagation: each live-in bit changes once. A local write kills its
     * incoming value after evaluating its RHS, not before it (local.set L (local.get L)). */
    while (count != 0) {
        uint32_t point = flow->work[--count];
        ta_ir_flow_interval(flow, local, point);
        /* Saved locals are slot-backed at every write, even dead ones. If another local is
         * live here, the writer must occupy this same point too. This includes tee's store
         * after its RHS, while default reads propagate all the way to the common entry. */
        const ta_ir_node *written = &ir->nodes[point / 3];
        if (point % 3 == 1 && (written->kind == TA_IR_LOCAL_SET || written->kind == TA_IR_LOCAL_TEE))
            ta_ir_flow_interval(flow, written->index, point);
        if (live != NULL && point % 3 == 1 && ta_ir_flow_call(ir->nodes[point / 3].kind)) live[local] = 1;
        for (uint32_t edge = flow->points[point].incoming; edge != 0; edge = flow->edges[edge].incoming) {
            uint32_t source = flow->edges[edge].source;
            if (!flow->points[source].reachable || flow->points[source].live == generation) continue;
            const ta_ir_node *entry = &ir->nodes[source / 3];
            if (source % 3 == 1 && entry->index == local &&
                (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE)) {
                flow->points[source].dead_store = false;
                ta_ir_flow_interval(flow, local, source);
                continue;
            }
            flow->points[source].live = generation;
            flow->work[count++] = source;
        }
    }
}

typedef struct {
    uint32_t first, end, base, child;
    bool dispatched;
} ta_ir_continuation_frame;

typedef struct {
    ta_ir_flow *flow;
    ta_ir_continuation_frame *frames;
    ta_continuation_plan plan;
    uint8_t *operands, *arguments;
    ta_continuation_edge *branches;
    uint32_t height, argument_count, branch_count;
} ta_ir_continuation_state;

static bool ta_ir_continuation_suspend(uint32_t intrinsic)
{
    return intrinsic == TA_INTRINSIC_GENERATOR_START || intrinsic == TA_INTRINSIC_ASYNC_START ||
        intrinsic == TA_INTRINSIC_GENERATOR_YIELD || intrinsic == TA_INTRINSIC_GENERATOR_DELEGATE ||
        intrinsic == TA_INTRINSIC_GENERATOR_RETURN;
}

static bool ta_ir_continuation_container(uint8_t kind)
{
    return kind == TA_IR_SEQUENCE || kind == TA_IR_BLOCK || kind == TA_IR_LOOP ||
        kind == TA_IR_IF || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_TRY_TABLE;
}

static uint8_t ta_ir_continuation_result(uint8_t type)
{
    return type == TA_IR_NEVER ? TA_VOID : type;
}

/* Targets remain symbolic label nodes until every empty or unreachable region has an end.
 * A loop rejoins its entry with no value; the other labels join at their ends. */
static ta_continuation_edge ta_ir_continuation_edge(const ta_ir_continuation_state *state, uint32_t target)
{
    const ta_ir *ir = state->flow->ir;
    return (ta_continuation_edge){.target = target, .base = state->frames[target].base,
        .result = ir->nodes[target].kind == TA_IR_LOOP ? TA_VOID : ta_ir_continuation_result(ir->nodes[target].type)};
}

static bool ta_ir_continuation_operation(ta_ir_continuation_state *state, uint32_t node, bool synthetic)
{
    const ta_ir *ir = state->flow->ir;
    const ta_ir_node *entry = &ir->nodes[node];
    uint8_t kind = synthetic ? TA_IR_BR : entry->kind;
    ta_continuation_step step = {.node = node, .index = entry->index, .height = state->height,
        .kind = kind, .result = synthetic ? TA_VOID : ta_ir_continuation_result(entry->type),
        .handler = UINT32_MAX, .handler_base = UINT32_MAX,
        .branch = {.target = UINT32_MAX, .result = TA_VOID}};
    if (!synthetic) {
        if (kind == TA_IR_IF || kind == TA_IR_BR_TABLE) step.pops = 1;
        else
            for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next)
                if (ir->nodes[child].type != TA_VOID && ir->nodes[child].type != TA_IR_NEVER) ++step.pops;
    }
    if (step.pops > state->height || state->argument_count > 2 * ir->count - step.pops) return false;
    step.arguments = state->arguments + state->argument_count;
    for (uint32_t at = 0; at < step.pops; ++at)
        state->arguments[state->argument_count++] = state->operands[state->height - step.pops + at];
    uint32_t handler = state->flow->handler[node];
    if (kind == TA_IR_THROW)
        while (handler != 0 && ir->nodes[handler].index != entry->index) handler = state->flow->handler[handler];
    if (handler != 0) {
        uint32_t target = ir->nodes[handler].target;
        step.handler = target;
        step.handler_base = state->frames[target].base;
    }
    if (synthetic) {
        step.branch = (ta_continuation_edge){.target = entry->parent, .base = state->height, .result = TA_VOID};
    } else if (kind == TA_IR_IF) {
        /* The false target is patched specially to the else's entry, not the if's end. */
        step.branch = (ta_continuation_edge){.target = node, .base = state->frames[node].base, .result = TA_VOID};
        step.result = TA_VOID;
    } else if (kind == TA_IR_BR || kind == TA_IR_BR_IF) {
        step.branch = ta_ir_continuation_edge(state, entry->target);
    } else if (kind == TA_IR_BR_TABLE) {
        step.branches = state->branches + state->branch_count;
        for (uint32_t child = ir->nodes[entry->first].next; child != 0; child = ir->nodes[child].next) {
            if (state->branch_count == ir->count) return false;
            state->branches[state->branch_count++] = ta_ir_continuation_edge(state, ir->nodes[child].target);
            ++step.branch_count;
        }
    }
    step.suspend = !synthetic && kind == TA_IR_CALL_INTRINSIC && ta_ir_continuation_suspend(entry->index);
    state->height -= step.pops;
    if (step.result != TA_VOID) {
        if (state->height == ir->count) return false;
        state->operands[state->height++] = step.result;
    }
    if (state->height > state->plan.maximum) state->plan.maximum = state->height;
    if (state->plan.count == 2 * ir->count) return false;
    state->plan.steps[state->plan.count++] = step;
    return true;
}

/* Structural events only adjust the abstract operand stack. There are no control delimiters in
 * the resulting plan. Graph reachability prevents stack-polymorphic dead code from popping real
 * operands; structured joins restore the label's prefix and its one result (including catches). */
static bool ta_ir_continuation_walk(ta_ir_continuation_state *state, uint32_t root)
{
    const ta_ir *ir = state->flow->ir;
    uint32_t node = root;
    bool entering = true;
    for (;;) {
        const ta_ir_node *entry = &ir->nodes[node];
        ta_ir_continuation_frame *frame = &state->frames[node];
        if (entering) {
            if (entry->kind == TA_IR_ELSE) state->height = state->frames[entry->parent].base;
            *frame = (ta_ir_continuation_frame){.first = state->plan.count, .base = state->height, .child = entry->first};
        }
        if (frame->child != 0) {
            uint32_t child = frame->child;
            if (entry->kind == TA_IR_IF && child != entry->first && !frame->dispatched) {
                if (state->flow->points[3 * node + 1].reachable && !ta_ir_continuation_operation(state, node, false)) return false;
                frame->dispatched = true;
            }
            frame->child = ir->nodes[child].next;
            node = child;
            entering = true;
            continue;
        }
        if (ta_ir_continuation_container(entry->kind)) {
            state->height = frame->base;
            uint8_t result = ta_ir_continuation_result(entry->type);
            if (result != TA_VOID) {
                if (state->height == ir->count) return false;
                state->operands[state->height++] = result;
                if (state->flow->points[state->flow->continuation[node]].reachable && state->height > state->plan.maximum)
                    state->plan.maximum = state->height;
            }
            if (entry->kind == TA_IR_THEN && entry->next != 0 && state->flow->points[3 * node + 1].reachable &&
                !ta_ir_continuation_operation(state, entry->next, true)) return false;
        } else if (entry->kind != TA_IR_CASE && state->flow->points[3 * node + 1].reachable &&
            !ta_ir_continuation_operation(state, node, false)) return false;
        frame->end = state->plan.count;
        if (node == root) return true;
        node = entry->parent;
        entering = false;
    }
}

static uint32_t ta_ir_continuation_target(const ta_ir_continuation_state *state, uint32_t node)
{
    return state->flow->ir->nodes[node].kind == TA_IR_LOOP ? state->frames[node].first : state->frames[node].end;
}

static void ta_ir_continuation_leader(ta_continuation_plan *plan, uint32_t target)
{
    if (target < plan->count) plan->steps[target].leader = true;
}

static void ta_ir_continuation_patch(ta_ir_continuation_state *state)
{
    const ta_ir *ir = state->flow->ir;
    ta_continuation_plan *plan = &state->plan;
    ta_ir_continuation_leader(plan, 0);
    for (uint32_t at = 0; at < plan->count; ++at) {
        ta_continuation_step *step = &plan->steps[at];
        if (step->handler != UINT32_MAX) {
            step->handler = ta_ir_continuation_target(state, step->handler);
            ta_ir_continuation_leader(plan, step->handler);
        }
        if (step->branch.target != UINT32_MAX) {
            uint32_t target = step->branch.target;
            if (step->kind == TA_IR_IF) {
                uint32_t then = ir->nodes[ir->nodes[target].first].next;
                uint32_t otherwise = ir->nodes[then].next;
                step->branch.target = otherwise ? state->frames[otherwise].first : state->frames[target].end;
            } else step->branch.target = ta_ir_continuation_target(state, target);
            ta_ir_continuation_leader(plan, step->branch.target);
        }
        /* Branch arrays are mutable scratch until the plan is published. */
        ta_continuation_edge *branches = step->branch_count ? state->branches + (step->branches - state->branches) : NULL;
        for (uint32_t branch = 0; branch < step->branch_count; ++branch) {
            branches[branch].target = ta_ir_continuation_target(state, branches[branch].target);
            ta_ir_continuation_leader(plan, branches[branch].target);
        }
        uint8_t kind = step->kind;
        /* Calls are potential resume points, not structural boundaries. Selection retains the
         * facts needed to add only real resume successors when all pieces are bound. */
        if (kind == TA_IR_IF || kind == TA_IR_BR || kind == TA_IR_BR_IF ||
            kind == TA_IR_BR_TABLE || kind == TA_IR_RETURN || kind == TA_IR_THROW || kind == TA_IR_UNREACHABLE)
            ta_ir_continuation_leader(plan, at + 1);
    }
}

bool ta_ir_continuations(ta_ir *ir, uint32_t root, ta_ir_continuation_outputs *outputs)
{
    if (outputs == NULL || outputs->plan == NULL) return false;
    ta_ir_flow flow;
    if (!ta_ir_flow_begin(&flow, ir, root)) return false;
    ta_arena scratch = *ir->arena;
    scratch.spill = NULL;
    ta_ir_continuation_state state = {.flow = &flow};
    state.frames = ta_ir_flow_array(&scratch, ir->count, sizeof *state.frames);
    state.operands = ta_ir_flow_array(&scratch, ir->count, sizeof *state.operands);
    state.plan.steps = ta_ir_flow_array(&scratch, 2 * ir->count, sizeof *state.plan.steps);
    state.arguments = ta_ir_flow_array(&scratch, 2 * ir->count, sizeof *state.arguments);
    state.branches = ta_ir_flow_array(&scratch, ir->count, sizeof *state.branches);
    if (state.frames == NULL || state.operands == NULL || state.plan.steps == NULL || state.arguments == NULL || state.branches == NULL ||
        !ta_ir_continuation_walk(&state, root)) {
        ta_ir_flow_end(&flow);
        return false;
    }
    ta_ir_continuation_patch(&state);
    /* At most two KiB of transient ranges. This is not another graph pass or a liveness
     * matrix: the existing backward visits accumulate conservative numeric point intervals.
     * Disjoint intervals imply disjoint graph points, regardless of tree allocation order. */
    ta_arena optional = scratch;
    ta_frame_live *live = outputs->live;
    if (live != NULL && (ir->function == NULL ||
        (uint64_t)ir->function->parameter_count + ir->function->local_count != live->count ||
        flow.local_count > live->count)) live = NULL;
    if (live != NULL && live->count <= TA_FRAME_LOCAL_INTERVALS &&
        live->count - ir->function->parameter_count > 1) {
        flow.intervals = ta_ir_flow_array(&optional, live->count, sizeof *flow.intervals);
        if (flow.intervals != NULL)
            for (uint32_t local = 0; local < live->count; ++local) flow.intervals[local].first = UINT32_MAX;
    }
    /* Reserve compacted ranges without writing them: check every allocation before mutating
     * optional outputs, but leave the borrowed graph intact for the last liveness query. */
    scratch.used = flow.saved;
    ta_continuation_step *steps = ta_allocate(&scratch, (size_t)state.plan.count * sizeof *steps, _Alignof(uint64_t));
    uint8_t *arguments = ta_allocate(&scratch, state.argument_count, _Alignof(uint64_t));
    ta_continuation_edge *branches = ta_allocate(&scratch, (size_t)state.branch_count * sizeof *branches, _Alignof(uint64_t));
    if (steps == NULL || arguments == NULL || branches == NULL) {
        ta_ir_flow_end(&flow);
        return false;
    }
    /* The compacted arrays overwrite the graph. Finish optional frame queries while its
     * reachability, read lists and exceptional edges still describe the final prepared tree. */
    ta_frame_interval *intervals = NULL;
    if (flow.intervals != NULL)
        intervals = ta_allocate(&scratch, (size_t)live->count * sizeof *intervals, _Alignof(uint64_t));
    if (intervals == NULL) flow.intervals = NULL;
    if (live != NULL)
        for (uint32_t local = 0; local < flow.local_count; ++local) ta_ir_flow_local(&flow, local, live->locals);
    /* Compact only after the last graph query. Copies move downward in source order, so
     * overlapping ranges never destroy an array still to copy. */
    ta_copy(steps, state.plan.steps, (size_t)state.plan.count * sizeof *steps);
    ta_copy(arguments, state.arguments, state.argument_count);
    ta_copy(branches, state.branches, (size_t)state.branch_count * sizeof *branches);
    if (intervals != NULL) ta_copy(intervals, flow.intervals, (size_t)live->count * sizeof *intervals);
    if (live != NULL) live->intervals = intervals;
    for (uint32_t at = 0; at < state.plan.count; ++at) {
        steps[at].arguments = steps[at].pops ? arguments + (steps[at].arguments - state.arguments) : NULL;
        steps[at].branches = steps[at].branch_count ? branches + (steps[at].branches - state.branches) : NULL;
    }
    state.plan.steps = steps;
    *outputs->plan = state.plan;
    outputs->live = live;
    ir->arena->used = scratch.used;
    return true;
}

enum {
    TA_IR_OPT_MAX_PASSES = 8,
    TA_IR_OPT_TDZ_SLOTS = 64,
    TA_IR_OPT_STACK_LIMIT = 512,
    TA_IR_OPT_CONST_LOCALS = 256,
};

typedef struct {
    uint32_t nodes[4];
    uint32_t count;
} ta_ir_match;

/* Pure leaf check: never traps, never reads mutable external state, never branches. */
static bool ta_ir_is_pure(const ta_ir *ir, uint32_t node)
{
    if (node == 0 || node >= ir->count) return false;
    switch (ir->nodes[node].kind) {
    case TA_IR_I32_CONST:
    case TA_IR_I64_CONST:
    case TA_IR_F64_CONST:
    case TA_IR_LOCAL_GET:
        return true;
    default:
        return false;
    }
}

/* True when a node is guaranteed to evaluate to 0 or 1 in its i32 lane. */
static bool ta_ir_is_01_boolean(const ta_ir *ir, uint32_t node)
{
    if (node == 0 || node >= ir->count) return false;
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind == TA_IR_I32_CONST) {
        uint32_t value = (uint32_t)entry->bits;
        return value == 0u || value == 1u;
    }
    if (entry->kind == TA_IR_UNARY) return entry->opcode == TA_IR_OP_I32_EQZ;
    if (entry->kind == TA_IR_BINARY) {
        switch (entry->opcode) {
        case TA_IR_OP_I32_EQ: case TA_IR_OP_I32_NE:
        case TA_IR_OP_I32_LT_S: case TA_IR_OP_I32_LT_U:
        case TA_IR_OP_I32_GT_S: case TA_IR_OP_I32_GT_U:
        case TA_IR_OP_I32_LE_S: case TA_IR_OP_I32_LE_U:
        case TA_IR_OP_I32_GE_S: case TA_IR_OP_I32_GE_U:
        case TA_IR_OP_I64_EQ: case TA_IR_OP_I64_NE:
        case TA_IR_OP_F64_EQ: case TA_IR_OP_F64_NE:
        case TA_IR_OP_F64_LT: case TA_IR_OP_F64_GT:
        case TA_IR_OP_F64_LE: case TA_IR_OP_F64_GE:
            return true;
        default:
            return false;
        }
    }
    return false;
}

/* Marks dead_root and its descendants (excluding keep) inert so linear passes like ta_ir_represent
 * never visit replaced or trimmed nodes. */
static void ta_ir_clear_dead(ta_ir *ir, uint32_t dead_root, uint32_t keep)
{
    if (dead_root == keep) return;
    uint32_t at = dead_root;
    bool entering = true;
    while (at != 0) {
        uint32_t child = ir->nodes[at].first;
        if (child == keep && child != 0) child = ir->nodes[child].next;
        if (entering && child != 0) {
            at = child;
            continue;
        }
        uint32_t parent = ir->nodes[at].parent, next = ir->nodes[at].next;
        if (next == keep && next != 0) next = ir->nodes[next].next;
        ir->nodes[at].first = 0;
        ir->nodes[at].last = 0;
        ir->nodes[at].parent = 0;
        ir->nodes[at].next = 0;
        if (at == dead_root) break;
        entering = next != 0;
        at = entering ? next : parent;
    }
}

/* Replaces old_node in its parent's child list (or *root) with replacement. */
static void ta_ir_replace_link(ta_ir *ir, uint32_t old_node, uint32_t replacement)
{
    ta_ir_node *nodes = ir->nodes;
    uint32_t parent = nodes[old_node].parent;
    uint32_t next = nodes[old_node].next;
    if (parent != 0) {
        if (nodes[parent].first == old_node) {
            nodes[parent].first = replacement;
        } else {
            for (uint32_t prev = nodes[parent].first; prev != 0; prev = nodes[prev].next) {
                if (nodes[prev].next == old_node) {
                    nodes[prev].next = replacement;
                    break;
                }
            }
        }
        if (nodes[parent].last == old_node) nodes[parent].last = replacement;
    }
    ta_ir_clear_dead(ir, old_node, replacement);
    nodes[replacement].parent = parent;
    nodes[replacement].next = next;
}

static uint32_t ta_ir_rewrite_splice(ta_ir *ir, uint32_t node, uint32_t child)
{
    if (child == 0 || child == node) return 0;
    ir->nodes[child].parent = 0;
    ir->nodes[child].next = 0;
    return child;
}

/* Fold helpers invoked by build/ir-rewrite.inc (exact 3-parameter signature). */
static uint32_t ta_ir_fold_box_number(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    ta_binary64 value = {.bits = ir->nodes[match->nodes[0]].bits};
    uint64_t canonical = value.number == value.number ? value.bits : UINT64_C(0x7ff8000000000000);
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = canonical, .type = TA_DYNAMIC});
}

/* ToInt32 of an f64 constant that is an integer in the int32 range is that integer; any other
 * constant stays for the runtime's reduction modulo 2^32. */
static uint32_t ta_ir_fold_int32(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    double value = ((ta_binary64){.bits = ir->nodes[match->nodes[0]].bits}).number;
    if (!(value >= -2147483648.0 && value <= 2147483647.0) || value != (double)(int32_t)value) return 0;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)value, .type = ir->nodes[node].type});
}

static uint32_t ta_ir_fold_pack_word(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t low = (uint32_t)ir->nodes[match->nodes[0]].bits;
    uint64_t tag = ir->nodes[match->nodes[1]].bits;
    uint8_t type = ir->nodes[node].type;
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = tag | (uint64_t)low, .type = type});
}

static uint32_t ta_ir_fold_double_eqz(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t inner = match->nodes[0];
    if (!ta_ir_is_01_boolean(ir, inner)) return 0;
    return ta_ir_rewrite_splice(ir, node, inner);
}

static uint32_t ta_ir_fold_i32_eqz(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint32_t value = (uint32_t)ir->nodes[match->nodes[0]].bits;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value == 0u ? 1 : 0, .type = TA_BOOLEAN});
}

static uint32_t ta_ir_fold_f64_neg(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint64_t flipped = ir->nodes[match->nodes[0]].bits ^ (UINT64_C(1) << 63);
    ta_binary64 result = {.bits = flipped};
    return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = result.number});
}

static uint32_t ta_ir_fold_i32_binary(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode;
    uint32_t left_u = (uint32_t)ir->nodes[match->nodes[1]].bits;
    uint32_t right_u = (uint32_t)ir->nodes[match->nodes[2]].bits;
    int32_t left_s = (int32_t)left_u;
    int32_t right_s = (int32_t)right_u;
    uint32_t out = 0;
    switch (opcode) {
    case TA_IR_OP_I32_ADD: out = left_u + right_u; break;
    case TA_IR_OP_I32_SUB: out = left_u - right_u; break;
    case TA_IR_OP_I32_MUL: out = left_u * right_u; break;
    case TA_IR_OP_I32_AND: out = left_u & right_u; break;
    case TA_IR_OP_I32_OR: out = left_u | right_u; break;
    case TA_IR_OP_I32_XOR: out = left_u ^ right_u; break;
    case TA_IR_OP_I32_SHL: out = left_u << (right_u & 31u); break;
    case TA_IR_OP_I32_SHR_U: out = left_u >> (right_u & 31u); break;
    case TA_IR_OP_I32_SHR_S: out = (uint32_t)(left_s >> (right_u & 31u)); break;
    case TA_IR_OP_I32_EQ: out = left_u == right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_NE: out = left_u != right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_LT_S: out = left_s < right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_LT_U: out = left_u < right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_GT_S: out = left_s > right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_GT_U: out = left_u > right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_LE_S: out = left_s <= right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_LE_U: out = left_u <= right_u ? 1u : 0u; break;
    case TA_IR_OP_I32_GE_S: out = left_s >= right_s ? 1u : 0u; break;
    case TA_IR_OP_I32_GE_U: out = left_u >= right_u ? 1u : 0u; break;
    default: return 0;
    }
    uint8_t type = ir->nodes[node].type;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)out, .type = type});
}

static uint32_t ta_ir_fold_i64_binary(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode;
    uint64_t left = ir->nodes[match->nodes[1]].bits;
    uint64_t right = ir->nodes[match->nodes[2]].bits;
    switch (opcode) {
    case TA_IR_OP_I64_EQ:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left == right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_I64_NE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left != right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_I64_OR:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left | right, .type = ir->nodes[node].type});
    case TA_IR_OP_I64_AND:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left & right, .type = ir->nodes[node].type});
    case TA_IR_OP_I64_XOR:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = left ^ right, .type = ir->nodes[node].type});
    default:
        return 0;
    }
}

static uint32_t ta_ir_fold_f64_binary(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode;
    double left = ((ta_binary64){.bits = ir->nodes[match->nodes[1]].bits}).number;
    double right = ((ta_binary64){.bits = ir->nodes[match->nodes[2]].bits}).number;
    switch (opcode) {
    case TA_IR_OP_F64_ADD: {
        double value = left + right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_SUB: {
        double value = left - right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_MUL: {
        double value = left * right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_DIV: {
        double value = left / right;
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = value == value ? value : ta_binary64_nan()});
    }
    case TA_IR_OP_F64_EQ:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left == right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_NE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left != right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_LT:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left < right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_GT:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left > right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_LE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left <= right ? 1 : 0, .type = TA_BOOLEAN});
    case TA_IR_OP_F64_GE:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = left >= right ? 1 : 0, .type = TA_BOOLEAN});
    default:
        return 0;
    }
}

static uint32_t ta_ir_fold_drop_pure(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    (void)match;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
}

static uint32_t ta_ir_fold_drop_tee(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    (void)node;
    uint32_t tee = match->nodes[0];
    uint32_t value = ir->nodes[tee].first;
    if (value == 0) return 0;
    uint32_t slot = ir->nodes[tee].index;
    uint8_t variable = ir->nodes[tee].variable;
    uint32_t site = ir->nodes[tee].site;
    ir->nodes[tee].first = 0;
    ir->nodes[tee].last = 0;
    ir->nodes[value].parent = 0;
    ir->nodes[value].next = 0;
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){
        .local = slot, .variable = variable, .site = site, .value = value});
}

/* A unary conversion of a constant: an i64 reinterpreted as f64 or wrapped to i32, an i32 extended
 * to i64. Each is a bit operation, so the constant's bits give the result exactly. */
static uint32_t ta_ir_fold_unary_const(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[match->nodes[0]].opcode, type = ir->nodes[node].type;
    uint8_t kind = ir->nodes[match->nodes[1]].kind;
    uint64_t bits = ir->nodes[match->nodes[1]].bits;
    bool wide = opcode == TA_IR_OP_F64_REINTERPRET_I64 || opcode == TA_IR_OP_I32_WRAP_I64;
    if (kind != (wide ? TA_IR_I64_CONST : TA_IR_I32_CONST)) return 0;
    switch (opcode) {
    case TA_IR_OP_F64_REINTERPRET_I64:
        return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = ((ta_binary64){.bits = bits}).number});
    case TA_IR_OP_I32_WRAP_I64:
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(uint32_t)bits, .type = type});
    case TA_IR_OP_I64_EXTEND_I32_U:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = (uint64_t)(uint32_t)bits, .type = type});
    case TA_IR_OP_I64_EXTEND_I32_S:
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = (uint64_t)(int64_t)(int32_t)(uint32_t)bits, .type = type});
    default:
        return 0;
    }
}

/* The comparison that is true exactly when opcode's is false, or 0: integer orderings invert
 * (lt_s / ge_s), floating orderings do not (NaN makes both false), equality always does. */
static uint8_t ta_ir_inverse_compare(uint8_t opcode)
{
    switch (opcode) {
    case TA_IR_OP_I32_EQ: return TA_IR_OP_I32_NE;
    case TA_IR_OP_I32_NE: return TA_IR_OP_I32_EQ;
    case TA_IR_OP_I32_LT_S: return TA_IR_OP_I32_GE_S;
    case TA_IR_OP_I32_GE_S: return TA_IR_OP_I32_LT_S;
    case TA_IR_OP_I32_LT_U: return TA_IR_OP_I32_GE_U;
    case TA_IR_OP_I32_GE_U: return TA_IR_OP_I32_LT_U;
    case TA_IR_OP_I32_GT_S: return TA_IR_OP_I32_LE_S;
    case TA_IR_OP_I32_LE_S: return TA_IR_OP_I32_GT_S;
    case TA_IR_OP_I32_GT_U: return TA_IR_OP_I32_LE_U;
    case TA_IR_OP_I32_LE_U: return TA_IR_OP_I32_GT_U;
    case TA_IR_OP_I64_EQ: return TA_IR_OP_I64_NE;
    case TA_IR_OP_I64_NE: return TA_IR_OP_I64_EQ;
    case TA_IR_OP_I64_LT_S: return TA_IR_OP_I64_GE_S;
    case TA_IR_OP_I64_GE_S: return TA_IR_OP_I64_LT_S;
    case TA_IR_OP_I64_LT_U: return TA_IR_OP_I64_GE_U;
    case TA_IR_OP_I64_GE_U: return TA_IR_OP_I64_LT_U;
    case TA_IR_OP_I64_GT_S: return TA_IR_OP_I64_LE_S;
    case TA_IR_OP_I64_LE_S: return TA_IR_OP_I64_GT_S;
    case TA_IR_OP_I64_GT_U: return TA_IR_OP_I64_LE_U;
    case TA_IR_OP_I64_LE_U: return TA_IR_OP_I64_GT_U;
    case TA_IR_OP_F64_EQ: return TA_IR_OP_F64_NE;
    case TA_IR_OP_F64_NE: return TA_IR_OP_F64_EQ;
    default: return 0;
    }
}

/* i32.eqz of an invertible comparison is the inverted comparison: one node fewer, and a branch on
 * it is a fused compare-and-branch in Backend A. */
static uint32_t ta_ir_fold_eqz_compare(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t compare = match->nodes[0];
    uint8_t inverse = ta_ir_inverse_compare(ir->nodes[compare].opcode);
    if (inverse == 0 || ir->nodes[compare].type != ir->nodes[node].type) return 0;
    ir->nodes[compare].opcode = inverse;
    return ta_ir_rewrite_splice(ir, node, compare);
}

/* Whether c is the identity of opcode on the side it is on: x op c, or c op x when on_left. f64
 * keeps -0 and NaN: x * 1, x - +0 and x + -0 return x's value for every x (x + +0 does not: -0). */
static bool ta_ir_is_identity(uint8_t opcode, uint64_t c, bool on_left)
{
    uint64_t one = ta_ir_double_bits(1.0), negative_zero = UINT64_C(1) << 63;
    switch (opcode) {
    case TA_IR_OP_F64_MUL: return c == one;
    case TA_IR_OP_F64_ADD: return c == negative_zero;
    case TA_IR_OP_F64_SUB: return !on_left && c == 0;
    case TA_IR_OP_I32_ADD: case TA_IR_OP_I32_OR: case TA_IR_OP_I32_XOR:
        return (uint32_t)c == 0;
    case TA_IR_OP_I32_SUB: case TA_IR_OP_I32_SHL: case TA_IR_OP_I32_SHR_S: case TA_IR_OP_I32_SHR_U:
        return !on_left && (uint32_t)c == 0;
    case TA_IR_OP_I32_MUL: return (uint32_t)c == 1;
    case TA_IR_OP_I32_AND: return (uint32_t)c == UINT32_MAX;
    case TA_IR_OP_I64_ADD: case TA_IR_OP_I64_OR: case TA_IR_OP_I64_XOR:
        return c == 0;
    case TA_IR_OP_I64_SUB: return !on_left && c == 0;
    case TA_IR_OP_I64_AND: return c == UINT64_MAX;
    default: return false;
    }
}

/* x op c (or c op x) with c op's identity is x, when x has the operation's type: the parent sees the
 * same value under the same representation. */
static uint32_t ta_ir_fold_identity(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint8_t opcode = ir->nodes[node].opcode;
    uint8_t input = ta_ir_opcodes[opcode].input;
    uint8_t want = input == TA_NUMBER ? TA_IR_F64_CONST : input == TA_DYNAMIC ? TA_IR_I64_CONST : TA_IR_I32_CONST;
    for (uint32_t side = 0; side < 2; ++side) {
        uint32_t constant = match->nodes[1 + side], value = match->nodes[2 - side];
        if (ir->nodes[constant].kind != want || ir->nodes[value].type != ir->nodes[node].type ||
            !ta_ir_is_identity(opcode, ir->nodes[constant].bits, side == 0)) continue;
        return ta_ir_rewrite_splice(ir, node, value);
    }
    return 0;
}

/* True if any branch inside subtree targets label_node (iterative, zero recursion). */
static bool ta_ir_has_target(const ta_ir *ir, uint32_t subtree, uint32_t label_node)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = subtree;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_BR || entry->kind == TA_IR_BR_IF || entry->kind == TA_IR_CASE) &&
            entry->target == label_node)
            return true;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return true; /* conservative on deep trees */
            stack[depth++] = child;
        }
    }
    return false;
}

static uint32_t ta_ir_fold_if_branch(ta_ir *ir, uint32_t node, uint32_t branch)
{
    if (branch == 0) return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (ta_ir_has_target(ir, branch, node)) return 0;
    ir->nodes[branch].kind = TA_IR_SEQUENCE;
    ir->nodes[branch].type = ir->nodes[node].type;
    return ta_ir_rewrite_splice(ir, node, branch);
}

static uint32_t ta_ir_fold_if_else(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t cond = (uint32_t)ir->nodes[match->nodes[0]].bits;
    return ta_ir_fold_if_branch(ir, node, cond != 0u ? match->nodes[1] : match->nodes[2]);
}

static uint32_t ta_ir_fold_if_then(ta_ir *ir, uint32_t node, const ta_ir_match *match)
{
    uint32_t cond = (uint32_t)ir->nodes[match->nodes[0]].bits;
    return ta_ir_fold_if_branch(ir, node, cond != 0u ? match->nodes[1] : 0);
}

#include "ir-rewrite.inc"

/* Iterative post-order bottom-up rewrite pass over root; zero C recursion. */
bool ta_ir_rewrite(ta_ir *ir, uint32_t *root)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    uint32_t current = *root;
    bool entering = true;
    while (!ir->failed) {
        if (entering && ir->nodes[current].first != 0) {
            current = ir->nodes[current].first;
            continue;
        }
        uint32_t parent = ir->nodes[current].parent;
        uint32_t next = ir->nodes[current].next;
        uint32_t passes = 0;
        while (!ir->failed && passes < TA_IR_OPT_MAX_PASSES) {
            uint32_t replacement = ta_ir_rewrite_node(ir, current);
            if (replacement == 0 || replacement == current) break;
            ta_ir_replace_link(ir, current, replacement);
            if (current == *root) *root = replacement;
            current = replacement;
            ++passes;
        }
        if (parent == 0) break;
        entering = next != 0;
        current = entering ? next : parent;
    }
    return !ir->failed;
}

typedef struct {
    uint32_t node;
    uint32_t child;
    uint32_t saved_checked;
} ta_ir_tdz_frame;

/* Eliminates dominated duplicate TA_INTRINSIC_MODULE_INITIALIZED checks.
 * A module TDZ flag transitions monotonically 0 -> 1, so once a check succeeds on a dominating
 * path outside a try_table, any dominated check of the same flag cannot throw. */
static void ta_ir_eliminate_tdz(ta_ir *ir, uint32_t root)
{
    uint32_t checked[TA_IR_OPT_TDZ_SLOTS];
    uint32_t checked_count = 0;
    ta_ir_tdz_frame stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = (ta_ir_tdz_frame){.node = root, .child = ir->nodes[root].first, .saved_checked = 0};
    while (depth > 0 && !ir->failed) {
        ta_ir_tdz_frame *frame = &stack[depth - 1];
        uint32_t child = frame->child;
        if (child == 0) {
            uint8_t kind = ir->nodes[frame->node].kind;
            if (kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_LOOP ||
                kind == TA_IR_TRY_TABLE || kind == TA_IR_BLOCK)
                checked_count = frame->saved_checked;
            --depth;
            continue;
        }
        frame->child = ir->nodes[child].next;
        const ta_ir_node *entry = &ir->nodes[child];
        if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_MODULE_INITIALIZED &&
            entry->first != 0 && ir->nodes[entry->first].kind == TA_IR_GLOBAL_GET &&
            ir->nodes[entry->first].next == 0) {
            uint32_t flag = ir->nodes[entry->first].index;
            bool seen = false;
            for (uint32_t i = 0; i < checked_count; ++i) {
                if (checked[i] == flag) { seen = true; break; }
            }
            if (seen) {
                uint32_t empty = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                if (empty != 0) ta_ir_replace_link(ir, child, empty);
                continue;
            }
            if (checked_count < TA_IR_OPT_TDZ_SLOTS) checked[checked_count++] = flag;
            continue;
        }
        if (entry->first != 0 && depth < TA_IR_OPT_STACK_LIMIT) {
            stack[depth++] = (ta_ir_tdz_frame){
                .node = child, .child = entry->first, .saved_checked = checked_count};
        }
    }
}

/* Trims unreachable sibling statements following an unconditional transfer (return, throw, br,
 * br_table, unreachable) inside statement containers. Compound blocks/ifs are excluded because an
 * inner br can target the block's end even when its body's type is TA_IR_NEVER. */
static bool ta_ir_is_terminator(uint8_t kind)
{
    return kind == TA_IR_RETURN || kind == TA_IR_THROW || kind == TA_IR_BR ||
        kind == TA_IR_BR_TABLE || kind == TA_IR_UNREACHABLE;
}

static void ta_ir_trim_dead(ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        uint8_t kind = ir->nodes[at].kind;
        bool container = kind == TA_IR_SEQUENCE || kind == TA_IR_BLOCK ||
            kind == TA_IR_THEN || kind == TA_IR_ELSE;
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
            if (ir->nodes[child].first != 0 && depth < TA_IR_OPT_STACK_LIMIT)
                stack[depth++] = child;
            if (container && ta_ir_is_terminator(ir->nodes[child].kind) && ir->nodes[child].next != 0) {
                uint32_t dead = ir->nodes[child].next;
                ir->nodes[child].next = 0;
                ir->nodes[at].last = child;
                while (dead != 0) {
                    uint32_t following = ir->nodes[dead].next;
                    ta_ir_clear_dead(ir, dead, 0);
                    dead = following;
                }
                break;
            }
        }
    }
}

/* A branch to a block that is the block's last statement (through sequences), as an inlined
 * function's final return lowers, falls through instead: it is its value. The sequences on the way
 * end in that value now, so they take the block's type. */
static void ta_ir_fall_through(ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0 && !ir->failed) {
        uint32_t at = stack[--depth];
        if (ir->nodes[at].kind == TA_IR_BLOCK) {
            uint32_t last = ir->nodes[at].last;
            /* An unreachable after a statement that never ends (an inlined body ending in its return) is dropped. */
            uint32_t previous = ir->nodes[at].first;
            while (previous != 0 && ir->nodes[previous].next != last) previous = ir->nodes[previous].next;
            uint32_t ending = previous;
            while (ending != 0 && ir->nodes[ending].kind == TA_IR_SEQUENCE) ending = ir->nodes[ending].last;
            if (last != 0 && ir->nodes[last].kind == TA_IR_UNREACHABLE && ending != 0 && ta_ir_is_terminator(ir->nodes[ending].kind)) {
                ir->nodes[previous].next = 0;
                ir->nodes[at].last = previous;
                ta_ir_clear_dead(ir, last, 0);
                last = previous;
            }
            while (last != 0 && ir->nodes[last].kind == TA_IR_SEQUENCE) last = ir->nodes[last].last;
            const ta_ir_node *branch = &ir->nodes[last];
            if (last != 0 && branch->kind == TA_IR_BR && branch->target == at && (branch->first == 0) == (ir->nodes[at].type == TA_VOID)) {
                uint32_t value = branch->first != 0 ? branch->first : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                if (value == 0) return;
                for (uint32_t up = ir->nodes[last].parent; up != at; up = ir->nodes[up].parent) ir->nodes[up].type = ir->nodes[at].type;
                ta_ir_replace_link(ir, last, value);
            }
        }
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next)
            if (ir->nodes[child].first != 0 && depth < TA_IR_OPT_STACK_LIMIT) stack[depth++] = child;
    }
}

/* The common enclosing expression of two reads. */
static uint32_t ta_ir_common_parent(const ta_ir *ir, uint32_t left, uint32_t right)
{
    uint32_t left_depth = 0, right_depth = 0;
    for (uint32_t at = left; at != 0; at = ir->nodes[at].parent) ++left_depth;
    for (uint32_t at = right; at != 0; at = ir->nodes[at].parent) ++right_depth;
    while (left_depth > right_depth) { left = ir->nodes[left].parent; --left_depth; }
    while (right_depth > left_depth) { right = ir->nodes[right].parent; --right_depth; }
    while (left != right) { left = ir->nodes[left].parent; right = ir->nodes[right].parent; }
    return left;
}

/* Closure cells are immutable entries of the current callee, not the mutable values inside those
 * cells. The generic entry's callee parameter roots the closure and all its cells until a delayed
 * lookup. Keep the lookup outside every enclosing loop, but inside an arm when all uses are there.
 * Only move entry stores of a constant capture index; no cell read, write, allocation or TDZ check
 * moves. A local used only to pass the cell to a descendant counts just like a direct read. */
static bool ta_ir_sink_captures(ta_ir *ir, uint32_t root)
{
    if (ir->program == NULL || ir->function == NULL || ir->arena == NULL || ir->nodes[root].kind != TA_IR_SEQUENCE) return false;
    uint32_t callee = ir->program->arity + 1;
    if (callee >= ir->function->parameter_count || callee >= TA_MAX_LOCALS) return false;
    uint32_t local_count = callee + 1;
    bool captures = false;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_LOCAL_GET || entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
            if (entry->index >= TA_MAX_LOCALS) return false;
            if (local_count <= entry->index) local_count = entry->index + 1;
            if (entry->index == callee && entry->kind != TA_IR_LOCAL_GET) return false;
        }
        if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_CLOSURE_CELL) captures = true;
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    if (!captures) return false;
    /* Borrow only the main gap, sized to the locals this tree actually names. A short gap
     * declines the optimization without spilling or changing the compilation's arena. */
    ta_arena scratch = *ir->arena;
    scratch.spill = NULL;
    uint8_t *writes = ta_ir_flow_array(&scratch, local_count, sizeof *writes);
    uint32_t *stores = ta_ir_flow_array(&scratch, local_count, sizeof *stores);
    uint32_t *uses = ta_ir_flow_array(&scratch, local_count, sizeof *uses);
    uint32_t *first_read = ta_ir_flow_array(&scratch, local_count, sizeof *first_read);
    if (writes == NULL || stores == NULL || uses == NULL || first_read == NULL) return false;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
            uint32_t slot = entry->index;
            if (writes[slot] < 2) ++writes[slot];
            stores[slot] = at;
        }
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    /* Prove original definitions before doing any use-site ancestor work. Other locals,
     * rewritten handles and conditional definitions never enter common-parent analysis. */
    captures = false;
    for (uint32_t slot = 0; slot < local_count; ++slot) {
        uint32_t store = stores[slot];
        stores[slot] = 0;
        if (writes[slot] != 1 || ir->nodes[store].kind != TA_IR_LOCAL_SET) continue;
        uint32_t value = ir->nodes[store].first;
        if (value == 0 || ir->nodes[value].kind != TA_IR_CALL_INTRINSIC ||
            ir->nodes[value].index != TA_INTRINSIC_CLOSURE_CELL) continue;
        uint32_t function = ir->nodes[value].first;
        uint32_t index = function ? ir->nodes[function].next : 0;
        if (function == 0 || ir->nodes[function].kind != TA_IR_LOCAL_GET || ir->nodes[function].index != callee ||
            index == 0 || ir->nodes[index].kind != TA_IR_I32_CONST || ir->nodes[index].next != 0) continue;
        uint32_t entry = ir->nodes[store].parent;
        while (entry != root && ir->nodes[entry].kind == TA_IR_SEQUENCE) entry = ir->nodes[entry].parent;
        if (entry != root) continue;
        stores[slot] = store;
        captures = true;
    }
    if (!captures) return false;
    /* Analysis and relinking below allocate nothing; no other arena user can overwrite this
     * borrowed scratch before it is released on return. */
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        uint32_t slot = entry->index;
        if (entry->kind == TA_IR_LOCAL_GET && stores[slot] != 0) {
            if (first_read[slot] == 0) first_read[slot] = at;
            uses[slot] = uses[slot] == 0 ? at : ta_ir_common_parent(ir, uses[slot], at);
        }
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    bool changed = false;
    for (uint32_t slot = 0; slot < local_count; ++slot) {
        uint32_t store = stores[slot];
        if (store == 0) continue;
        uint32_t value = ir->nodes[store].first;
        uint32_t target = uses[slot];
        if (target == 0) {
            ta_ir_clear_dead(ir, value, 0);
            ir->nodes[store].first = ir->nodes[store].last = 0;
            ir->nodes[store].kind = TA_IR_SEQUENCE;
            changed = true;
            continue;
        }
        /* A list's first consuming statement also dominates its later consuming statements:
         * preceding early returns need not decode this capture at all. */
        uint8_t kind = ir->nodes[target].kind;
        if (kind == TA_IR_SEQUENCE || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_BLOCK) {
            uint32_t first = first_read[slot];
            while (ir->nodes[first].parent != target) first = ir->nodes[first].parent;
            target = first;
        }
        /* Never turn one entry lookup into a lookup per loop iteration. */
        for (uint32_t parent = target; parent != root; parent = ir->nodes[parent].parent)
            if (ir->nodes[parent].kind == TA_IR_LOOP) target = parent;
        /* Insert only in statement lists, never between an operator and its operands. */
        while (target != root) {
            kind = ir->nodes[ir->nodes[target].parent].kind;
            if (kind == TA_IR_SEQUENCE || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_BLOCK) break;
            target = ir->nodes[target].parent;
        }
        /* The original store must dominate all uses, and the move must actually delay it. */
        uint32_t common = ta_ir_common_parent(ir, store, target);
        if (common == target || common == store) continue;
        uint32_t top = target, before = store;
        while (ir->nodes[top].parent != common) top = ir->nodes[top].parent;
        while (ir->nodes[before].parent != common) before = ir->nodes[before].parent;
        uint32_t after = ir->nodes[before].next;
        while (after != 0 && after != top) after = ir->nodes[after].next;
        if (after == 0 || target == root || target == ir->nodes[store].next) continue;
        uint32_t original = ir->nodes[store].parent;
        uint32_t previous = ir->nodes[original].first;
        if (previous == store) {
            ir->nodes[original].first = ir->nodes[store].next;
            previous = 0;
        }
        else {
            while (ir->nodes[previous].next != store) previous = ir->nodes[previous].next;
            ir->nodes[previous].next = ir->nodes[store].next;
        }
        if (ir->nodes[original].last == store) ir->nodes[original].last = previous;
        uint32_t parent = ir->nodes[target].parent;
        previous = ir->nodes[parent].first;
        if (previous == target) ir->nodes[parent].first = store;
        else {
            while (ir->nodes[previous].next != target) previous = ir->nodes[previous].next;
            ir->nodes[previous].next = store;
        }
        ir->nodes[store].parent = parent;
        ir->nodes[store].next = target;
        changed = true;
    }
    return changed;
}

static bool ta_ir_is_const_kind(uint8_t kind)
{
    return kind == TA_IR_I32_CONST || kind == TA_IR_I64_CONST || kind == TA_IR_F64_CONST;
}

/* Propagates single-definition root-level constant locals to dominated local_get reads. */
static bool ta_ir_const_prop(ta_ir *ir, uint32_t root)
{
    if (ir->nodes[root].kind != TA_IR_SEQUENCE) return false;
    uint8_t writes[TA_IR_OPT_CONST_LOCALS] = {0};
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) &&
            entry->index < TA_IR_OPT_CONST_LOCALS && writes[entry->index] < 2u)
            ++writes[entry->index];
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return false;
            stack[depth++] = child;
        }
    }

    bool seen_read[TA_IR_OPT_CONST_LOCALS] = {0};
    uint32_t const_node[TA_IR_OPT_CONST_LOCALS] = {0};
    bool changed = false;
    for (uint32_t stmt = ir->nodes[root].first; stmt != 0 && !ir->failed; stmt = ir->nodes[stmt].next) {
        const ta_ir_node *entry = &ir->nodes[stmt];
        if (entry->kind == TA_IR_LOCAL_SET && entry->index < TA_IR_OPT_CONST_LOCALS &&
            writes[entry->index] == 1u && !seen_read[entry->index] &&
            entry->first != 0 && ta_ir_is_const_kind(ir->nodes[entry->first].kind)) {
            uint32_t rhs = entry->first;
            uint8_t representation = ta_ir_representation(entry->variable);
            if (ta_ir_representation(ir->nodes[rhs].type) == representation) {
                const_node[entry->index] = rhs;
                uint32_t empty = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                if (empty != 0) {
                    ta_ir_replace_link(ir, stmt, empty);
                    stmt = empty;
                    changed = true;
                }
                continue;
            }
        }
        depth = 0;
        stack[depth++] = stmt;
        while (depth > 0 && !ir->failed) {
            uint32_t at = stack[--depth];
            uint8_t kind = ir->nodes[at].kind;
            uint32_t slot = ir->nodes[at].index;
            if (kind == TA_IR_LOCAL_GET && slot < TA_IR_OPT_CONST_LOCALS) {
                if (const_node[slot] != 0) {
                    const ta_ir_node *src = &ir->nodes[const_node[slot]];
                    uint32_t cloned = ta_ir_add(ir, (ta_ir_node){
                        .kind = src->kind, .bits = src->bits, .type = ir->nodes[at].type});
                    if (cloned != 0) {
                        ta_ir_replace_link(ir, at, cloned);
                        changed = true;
                    }
                    continue;
                }
                seen_read[slot] = true;
            }
            for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
                if (depth >= TA_IR_OPT_STACK_LIMIT) return changed;
                stack[depth++] = child;
            }
        }
    }
    return changed;
}

/* Whether an operator can trap: integer division and remainder, and float-to-integer truncation
 * (the extensions of an i32 numbered among the truncations cannot). */
static bool ta_ir_traps(uint8_t opcode)
{
    return (opcode >= TA_IR_OP_I32_DIV_S && opcode <= TA_IR_OP_I32_REM_U) ||
        (opcode >= TA_IR_OP_I64_DIV_S && opcode <= TA_IR_OP_I64_REM_U) ||
        (opcode >= TA_IR_OP_I32_TRUNC_F32_S && opcode <= TA_IR_OP_I64_TRUNC_F64_U &&
            opcode != TA_IR_OP_I64_EXTEND_I32_S && opcode != TA_IR_OP_I64_EXTEND_I32_U);
}

/* Whether a subtree computes a value with no effect: constants, local reads and non-trapping scalar
 * operators of them. Removing or repeating it changes nothing but the time it takes. */
static bool ta_ir_is_pure_tree(const ta_ir *ir, uint32_t root)
{
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_UNARY || entry->kind == TA_IR_BINARY) {
            if (ta_ir_traps(entry->opcode)) return false;
        } else if (!ta_ir_is_const_kind(entry->kind) && entry->kind != TA_IR_LOCAL_GET) return false;
        if (entry->first != 0) {
            at = entry->first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    return true;
}

/* Whether a subtree reads local slot. */
static bool ta_ir_reads_local(const ta_ir *ir, uint32_t root, uint32_t slot)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_LOCAL_GET && entry->index == slot) return true;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return true;
            stack[depth++] = child;
        }
    }
    return false;
}

/* The store's value detached from it, the store left childless. */
static uint32_t ta_ir_take_value(ta_ir *ir, uint32_t store)
{
    uint32_t value = ir->nodes[store].first;
    ir->nodes[store].first = ir->nodes[store].last = 0;
    ir->nodes[value].parent = ir->nodes[value].next = 0;
    return value;
}

/* Decide every store against the unmodified graph before changing the tree. Rewrites are then
 * allocation-free, so the borrowed graph cannot be overwritten by a growing node array. */
static bool ta_ir_dead_stores(ta_ir *ir, uint32_t root)
{
    ta_ir_flow flow;
    if (!ta_ir_flow_begin(&flow, ir, root)) return false;
    for (uint32_t local = 0; local < flow.local_count; ++local) ta_ir_flow_local(&flow, local, NULL);
    bool changed = false;
    for (uint32_t at = 0; at < flow.count; ++at) {
        uint32_t node = flow.order[at];
        ta_ir_node *entry = &ir->nodes[node];
        if (!flow.points[3 * node + 1].dead_store || entry->first == 0) continue;
        uint32_t value = entry->first;
        /* Before representation, the store may imply a conversion. Do not discard that
         * conversion or change a tee's value type merely because its local is dead. */
        if (ir->nodes[value].type != entry->variable) continue;
        if (entry->kind == TA_IR_LOCAL_TEE) entry->kind = TA_IR_SEQUENCE;
        else if (ta_ir_is_pure_tree(ir, value)) {
            ta_ir_clear_dead(ir, value, 0);
            entry->first = entry->last = 0;
            entry->kind = TA_IR_SEQUENCE;
        } else {
            entry->kind = TA_IR_DROP;
        }
        changed = true;
    }
    ta_ir_flow_end(&flow);
    return changed;
}

/* Loop rotation: a loop that tests its exit first and ends by branching back,
 *     block B { loop L { br_if B (exit); body; br L } }
 * becomes a test before the loop and a conditional back edge,
 *     block B { if (eqz exit') { loop L { body; br_if L (eqz exit) } } }
 * so an iteration runs one branch instead of three (a compare, its exit jump and the back jump),
 * and the back edge's compare fuses with its jump in Backend A. exit' is a copy: the test runs
 * as often and in the same order as before. Only when nothing else in the loop branches to L (a
 * continue that re-tests would skip the test) and the test has no labels or branches of its own. */
enum { TA_IR_ROTATE_NODES = 24 };

/* Puts wrapper, a childless node, where node is in its parent, and node under it. */
static void ta_ir_wrap(ta_ir *ir, uint32_t node, uint32_t wrapper)
{
    ta_ir_node *nodes = ir->nodes;
    uint32_t parent = nodes[node].parent;
    if (nodes[parent].first == node) nodes[parent].first = wrapper;
    else
        for (uint32_t previous = nodes[parent].first; previous != 0; previous = nodes[previous].next)
            if (nodes[previous].next == node) {
                nodes[previous].next = wrapper;
                break;
            }
    if (nodes[parent].last == node) nodes[parent].last = wrapper;
    nodes[wrapper].parent = parent;
    nodes[wrapper].next = nodes[node].next;
    nodes[wrapper].first = nodes[wrapper].last = node;
    nodes[node].parent = wrapper;
    nodes[node].next = 0;
}

static bool ta_ir_copyable(uint8_t kind)
{
    switch (kind) {
    case TA_IR_I32_CONST: case TA_IR_I64_CONST: case TA_IR_F64_CONST: case TA_IR_LOCAL_GET: case TA_IR_GLOBAL_GET:
    case TA_IR_UNARY: case TA_IR_BINARY: case TA_IR_CALL_INTRINSIC:
    case TA_IR_SEQUENCE: /* A module binding's read: sequence(check, global.get). */
        return true;
    default:
        return false;
    }
}

/* A copy of a label-free subtree of at most TA_IR_ROTATE_NODES nodes, or 0. */
static uint32_t ta_ir_copy(ta_ir *ir, uint32_t root)
{
    uint32_t original[TA_IR_ROTATE_NODES], made[TA_IR_ROTATE_NODES], count = 0;
    for (uint32_t node = root; node != 0;) {
        if (count == TA_IR_ROTATE_NODES || !ta_ir_copyable(ir->nodes[node].kind)) return 0;
        original[count++] = node;
        if (ir->nodes[node].first != 0) {
            node = ir->nodes[node].first;
            continue;
        }
        while (node != root && ir->nodes[node].next == 0) node = ir->nodes[node].parent;
        node = node == root ? 0 : ir->nodes[node].next;
    }
    for (uint32_t at = 0; at < count; ++at) {
        ta_ir_node copy = ir->nodes[original[at]];
        uint32_t parent = copy.parent;
        made[at] = ta_ir_add(ir, copy);
        if (made[at] == 0) return 0;
        ir->nodes[made[at]].type = copy.type;
        for (uint32_t up = 0; at != 0 && up < at; ++up)
            if (original[up] == parent) {
                ta_ir_attach(ir, made[up], made[at]);
                break;
            }
    }
    return ir->failed ? 0 : made[0];
}

static bool ta_ir_rotate_loop(ta_ir *ir, uint32_t loop)
{
    ta_ir_node *nodes = ir->nodes;
    /* The loop's statements: its children, or those of the one sequence it holds. */
    uint32_t body = loop;
    if (nodes[loop].first != 0 && nodes[loop].first == nodes[loop].last && nodes[nodes[loop].first].kind == TA_IR_SEQUENCE)
        body = nodes[loop].first;
    uint32_t test = nodes[body].first, back = nodes[body].last, block = test ? nodes[test].target : 0;
    if ((nodes[loop].type != TA_VOID && nodes[loop].type != TA_IR_NEVER) || test == 0 || test == back || nodes[test].kind != TA_IR_BR_IF ||
        block == 0 || nodes[block].kind != TA_IR_BLOCK || nodes[test].first == 0 || nodes[nodes[test].first].next != 0 ||
        nodes[back].kind != TA_IR_BR || nodes[back].target != loop || nodes[back].first != 0)
        return false;
    /* Leaving the loop by its end must reach the block's end, as the exit branch did: the loop is
     * the block's last statement, through sequences. */
    for (uint32_t at = loop; at != block; at = nodes[at].parent) {
        uint32_t parent = nodes[at].parent;
        if (parent == 0 || nodes[parent].last != at || (parent != block && nodes[parent].kind != TA_IR_SEQUENCE)) return false;
    }
    for (uint32_t child = nodes[test].next; child != back; child = nodes[child].next)
        if (ta_ir_has_target(ir, child, loop)) return false;
    uint32_t exit = nodes[test].first;
    uint32_t copy = ta_ir_copy(ir, exit);
    if (copy == 0) return false;
    /* A branch tests nonzero, so eqz(eqz(x)) as a condition is x: the negated exit test of a loop
     * whose test is eqz(x) is x itself, whatever x's values. */
    bool negated = ir->nodes[exit].kind == TA_IR_UNARY && ir->nodes[exit].opcode == TA_IR_OP_I32_EQZ;
    uint32_t entry = negated ? ta_ir_take_value(ir, copy) :
        ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = copy});
    uint32_t then = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_THEN, .type = TA_VOID});
    uint32_t branch = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_IF, .type = TA_VOID});
    if (entry == 0 || then == 0 || branch == 0) return false;
    nodes = ir->nodes;
    /* The test leaves the loop's head; its condition, negated, becomes the back edge. */
    uint32_t previous = test;
    while (nodes[previous].next != back) previous = nodes[previous].next;
    nodes[body].first = nodes[test].next;
    nodes[previous].next = 0;
    nodes[body].last = previous;
    nodes[exit].parent = nodes[exit].next = 0;
    nodes[test].first = nodes[test].last = 0;
    ta_ir_clear_dead(ir, test, 0);
    ta_ir_clear_dead(ir, back, 0);
    uint32_t again = negated ? ta_ir_take_value(ir, exit) :
        ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = exit});
    uint32_t edge = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = loop, .condition = again});
    if (again == 0 || edge == 0) return false;
    ta_ir_attach(ir, body, edge);
    /* It now ends by falling through: a void loop, and so its sequence. */
    ir->nodes[loop].type = TA_VOID;
    ir->nodes[body].type = TA_VOID;
    /* The loop moves under the if's then. */
    ta_ir_wrap(ir, loop, then);
    ta_ir_wrap(ir, then, branch);
    nodes = ir->nodes;
    nodes[entry].parent = branch;
    nodes[entry].next = then;
    nodes[branch].first = entry;
    return !ir->failed;
}

static void ta_ir_rotate_loops(ta_ir *ir, uint32_t root)
{
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = root;
    while (depth > 0 && !ir->failed) {
        uint32_t at = stack[--depth];
        if (ir->nodes[at].kind == TA_IR_LOOP) (void)ta_ir_rotate_loop(ir, at);
        for (uint32_t child = ir->nodes[at].first; child != 0; child = ir->nodes[child].next) {
            if (depth >= TA_IR_OPT_STACK_LIMIT) return;
            stack[depth++] = child;
        }
    }
}

/* Value numbering of pure expressions, scoped by dominance: a small pure expression over locals
 * (a box of a local, value_number(local_get L) or a handle's tag packed onto it; an unbox; scalar
 * arithmetic such as i - 1 and its box) evaluated again while an earlier evaluation of the same
 * expression still holds (none of the locals it reads written since, on every path from it) is a
 * read of a temporary the first evaluation tees. The expressions cannot trap and have no effect, so
 * the reuse is exact; a local feeding several dynamic operations is boxed once per write, and
 * series[i] > series[i - 1] ? series[i] - series[i - 1] : 0 computes i - 1 once.
 *
 * Availability follows execution order, children before their parent, which on the structured tree
 * is dominance: an expression evaluated earlier in a block, or before an if, dominates the later
 * one. Where paths merge, an expression evaluated before a structured node holds unless the node
 * writes one of its locals anywhere: at a loop's head (its back edge) and at the end of a block,
 * loop, if or try_table (branches and catches to it), where the expressions evaluated inside are
 * dropped too. An else starts from what held before its then (the then's own expressions dropped,
 * the ones it killed restored). */
enum { TA_IR_CSE_ENTRIES = 48, TA_IR_CSE_KILLS = 96, TA_IR_CSE_TEMPORARIES = 24, TA_IR_CSE_NODES = 12 };

typedef struct {
    uint32_t node, temporary; /* temporary: one past the slot of the first evaluation's tee, or 0. */
    bool valid;
} ta_ir_box_entry;

typedef struct {
    ta_ir *ir;
    ta_ir_box_entry entries[TA_IR_CSE_ENTRIES];
    uint32_t count, kills[TA_IR_CSE_KILLS], killed, temporaries;
    uint32_t first_temporary; /* The first slot this pass appends: a tee of one only names its value. */
    uint32_t fixed[TA_IR_FIXED_GLOBALS], fixed_count; /* ir->fixed less the globals the tree writes. */
    uint32_t forgets; /* How many times it forgot: a then that forgot leaves its else nothing to restore. */
    bool overflow; /* The kill log filled: an else can no longer be restored, so it forgets. */
} ta_ir_boxes;

typedef struct {
    uint32_t node, child, count, killed, forgets; /* An if's: the state its then began in. */
} ta_ir_cse_frame;

static void ta_ir_boxes_forget(ta_ir_boxes *boxes)
{
    boxes->count = boxes->killed = 0;
    boxes->overflow = false;
    ++boxes->forgets;
}

/* The temporary that holds entry's value: made on its first reuse, its evaluation teed into it. */
static uint32_t ta_ir_box_temporary(ta_ir_boxes *boxes, ta_ir_box_entry *entry)
{
    ta_ir *ir = boxes->ir;
    ta_function *function = ir->function;
    uint8_t type = ir->nodes[entry->node].type;
    if (entry->temporary != 0) return entry->temporary;
    if (boxes->temporaries == TA_IR_CSE_TEMPORARIES || function->parameter_count + function->local_count + 1 >= TA_MAX_LOCALS)
        return 0;
    uint32_t slot = function->parameter_count + function->local_count;
    uint32_t tee = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_LOCAL_TEE, .index = slot, .variable = type});
    if (tee == 0 || !ta_append_local_type(ir->arena, function, type)) return 0;
    ta_ir_wrap(ir, entry->node, tee);
    ++boxes->temporaries;
    return entry->temporary = slot + 1;
}

/* Whether node reads a fixed global: a const binding's, which this tree does not write. */
static bool ta_ir_fixed_read(const ta_ir_boxes *boxes, uint32_t node)
{
    const ta_ir_node *entry = &boxes->ir->nodes[node];
    if (entry->kind != TA_IR_GLOBAL_GET) return false;
    for (uint32_t at = 0; at < boxes->fixed_count; ++at)
        if (boxes->fixed[at] == entry->index) return true;
    return false;
}

/* Whether node is the check that a module binding is initialized, module_initialized(global.get
 * flag). The flag is set once and never cleared, so once one check of it passes, every later one
 * does. */
static bool ta_ir_initialized_check(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    return entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_MODULE_INITIALIZED && entry->first != 0 &&
        ir->nodes[entry->first].next == 0 && ir->nodes[entry->first].kind == TA_IR_GLOBAL_GET;
}

/* Whether node is a sequence of initialized checks, or of the empty sequences a dropped check
 * leaves, then its value: a module binding's read (ta_tree_module_read). */
static bool ta_ir_checked_read(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_SEQUENCE || entry->first == 0 || entry->first == entry->last) return false;
    for (uint32_t child = entry->first; child != entry->last; child = ir->nodes[child].next) {
        const ta_ir_node *step = &ir->nodes[child];
        if (!ta_ir_initialized_check(ir, child) && !(step->kind == TA_IR_SEQUENCE && step->first == 0)) return false;
    }
    return true;
}

/* A shareable expression's node as its value: past the checks of a module binding's read. */
static uint32_t ta_ir_checked_value(const ta_ir *ir, uint32_t node)
{
    while (ta_ir_checked_read(ir, node)) node = ir->nodes[node].last;
    return node;
}

/* The kind of the node that uses node's value: its parent's, or past a sequence it ends, the
 * sequence's user's (a module binding's read is sequence(check, global.get)). */
static uint8_t ta_ir_consumer(const ta_ir *ir, uint32_t node)
{
    uint32_t parent = ir->nodes[node].parent;
    while (parent != 0 && ir->nodes[parent].kind == TA_IR_SEQUENCE && ir->nodes[parent].last == node) {
        node = parent;
        parent = ir->nodes[node].parent;
    }
    return parent == 0 ? TA_IR_NONE : ir->nodes[parent].kind;
}

/* Leaves the globals a tree writes out of the fixed ones: the module's start initializes them. */
static void ta_ir_fixed_globals(ta_ir_boxes *boxes, uint32_t root)
{
    const ta_ir *ir = boxes->ir;
    uint32_t stack[TA_IR_OPT_STACK_LIMIT], depth = 0;
    boxes->fixed_count = ir->fixed_count;
    for (uint32_t at = 0; at < ir->fixed_count; ++at) boxes->fixed[at] = ir->fixed[at];
    stack[depth++] = root;
    while (depth > 0 && boxes->fixed_count != 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_GLOBAL_SET)
            for (uint32_t at = 0; at < boxes->fixed_count; ++at)
                if (boxes->fixed[at] == entry->index) boxes->fixed[at--] = boxes->fixed[--boxes->fixed_count];
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth == TA_IR_OPT_STACK_LIMIT) {
                boxes->fixed_count = 0;
                return;
            }
            stack[depth++] = child;
        }
    }
}

/* What the expression at node costs, or 0 when it is not one to number: an operator, a box,
 * typeof or a fixed global's read whose subtree, of at most TA_IR_CSE_NODES nodes, holds
 * only constants, local reads, fixed globals' reads, tees of this pass's temporaries and
 * non-trapping operators, and reads at least one local or fixed global. The cost counts its
 * operators and reads of globals, a box or typeof as two (a call). typeof reads only the
 * value's tag, not mutable object state, and runs no guest code (interpreter.c). Its value
 * holds across guest calls when its operands do; local writes and control joins still kill it. */
static uint32_t ta_ir_shareable(const ta_ir_boxes *boxes, uint32_t node)
{
    const ta_ir *ir = boxes->ir;
    const ta_ir_node *top = &ir->nodes[node];
    if (top->kind != TA_IR_UNARY && top->kind != TA_IR_BINARY && !ta_ir_fixed_read(boxes, node) &&
        !(top->kind == TA_IR_CALL_INTRINSIC &&
            (top->index == TA_INTRINSIC_VALUE_NUMBER || top->index == TA_INTRINSIC_VALUE_TYPEOF))) return 0;
    uint32_t stack[TA_IR_CSE_NODES], depth = 0, seen = 0, cost = 0;
    bool reads = false;
    stack[depth++] = node;
    while (depth > 0) {
        uint32_t at = stack[--depth];
        const ta_ir_node *entry = &ir->nodes[at];
        if (++seen > TA_IR_CSE_NODES) return 0;
        if (entry->kind == TA_IR_UNARY || entry->kind == TA_IR_BINARY) {
            if (ta_ir_traps(entry->opcode)) return 0;
            cost += 1;
        } else if (entry->kind == TA_IR_CALL_INTRINSIC &&
            (entry->index == TA_INTRINSIC_VALUE_NUMBER || entry->index == TA_INTRINSIC_VALUE_TYPEOF)) cost += 2;
        else if (entry->kind == TA_IR_LOCAL_GET) reads = true;
        else if (entry->kind == TA_IR_GLOBAL_GET) {
            if (!ta_ir_fixed_read(boxes, at)) return 0;
            reads = true;
            cost += 1;
        } else if (entry->kind == TA_IR_LOCAL_TEE) {
            if (entry->index < boxes->first_temporary) return 0;
            reads = true;
        } else if (entry->kind == TA_IR_SEQUENCE) {
            /* A module binding's read, sequence(check, global.get): its value is the read's, its
             * check passed wherever an earlier evaluation dominates (a dropped one is empty). */
            if (!ta_ir_checked_read(ir, at)) return 0;
            if (depth == TA_IR_CSE_NODES) return 0;
            stack[depth++] = entry->last;
            continue;
        } else if (!ta_ir_is_const_kind(entry->kind)) return 0;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth == TA_IR_CSE_NODES) return 0;
            stack[depth++] = child;
        }
    }
    return reads ? cost : 0;
}

/* Whether two shareable expressions compute the same value: the same kinds, operators, operands and
 * constants, child by child; a tee of a temporary and a read of it are the same value, the read
 * standing in for the tee's expression where an earlier reuse replaced it. */
static bool ta_ir_same_value(const ta_ir *ir, uint32_t left, uint32_t right)
{
    uint32_t stack[2 * TA_IR_CSE_NODES], depth = 0;
    stack[depth++] = left;
    stack[depth++] = right;
    while (depth > 0) {
        const ta_ir_node *b = &ir->nodes[ta_ir_checked_value(ir, stack[--depth])];
        const ta_ir_node *a = &ir->nodes[ta_ir_checked_value(ir, stack[--depth])];
        bool a_names = a->kind == TA_IR_LOCAL_TEE || a->kind == TA_IR_LOCAL_GET;
        bool b_names = b->kind == TA_IR_LOCAL_TEE || b->kind == TA_IR_LOCAL_GET;
        if (a_names && b_names && a->kind != b->kind) {
            if (a->index != b->index) return false;
            continue;
        }
        if (a->kind != b->kind || a->opcode != b->opcode || a->index != b->index || a->bits != b->bits ||
            a->type != b->type || a->variable != b->variable) return false;
        uint32_t x = a->first, y = b->first;
        for (; x != 0 && y != 0; x = ir->nodes[x].next, y = ir->nodes[y].next) {
            if (depth + 2 > 2 * TA_IR_CSE_NODES) return false;
            stack[depth++] = x;
            stack[depth++] = y;
        }
        if (x != y) return false;
    }
    return true;
}

/* Kills the expressions reading local among the first keep entries, logging each for an else to
 * restore. */
static void ta_ir_boxes_kill(ta_ir_boxes *boxes, uint32_t local, uint32_t keep)
{
    for (uint32_t at = 0; at < keep; ++at) {
        if (!boxes->entries[at].valid || !ta_ir_reads_local(boxes->ir, boxes->entries[at].node, local)) continue;
        boxes->entries[at].valid = false;
        if (boxes->killed == TA_IR_CSE_KILLS) boxes->overflow = true;
        else boxes->kills[boxes->killed++] = at;
    }
}

/* Kills the boxes among the first keep entries whose local the subtree at node writes: what holds
 * where every path through node merges (its end, or a loop's head). */
static void ta_ir_boxes_kill_writes(ta_ir_boxes *boxes, uint32_t node, uint32_t keep)
{
    const ta_ir *ir = boxes->ir;
    uint32_t stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = node;
    while (depth > 0) {
        const ta_ir_node *entry = &ir->nodes[stack[--depth]];
        if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) ta_ir_boxes_kill(boxes, entry->index, keep);
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (depth == TA_IR_OPT_STACK_LIMIT) {
                ta_ir_boxes_forget(boxes);
                return;
            }
            stack[depth++] = child;
        }
    }
}

/* A node finished: a write kills the expressions reading its local, a shareable expression is
 * reused or remembered. */
static void ta_ir_cse_leave(ta_ir_boxes *boxes, uint32_t node)
{
    ta_ir *ir = boxes->ir;
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
        ta_ir_boxes_kill(boxes, entry->index, boxes->count);
        return;
    }
    if (ta_ir_initialized_check(ir, node)) {
        /* A check of a flag an earlier one checked on every path here passes: it goes. */
        for (uint32_t at = 0; at < boxes->count; ++at) {
            if (!boxes->entries[at].valid || !ta_ir_same_value(ir, boxes->entries[at].node, node)) continue;
            uint32_t passed = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
            if (passed != 0) ta_ir_replace_link(ir, node, passed);
            return;
        }
        if (boxes->count < TA_IR_CSE_ENTRIES) boxes->entries[boxes->count++] = (ta_ir_box_entry){.node = node, .valid = true};
        return;
    }
    uint8_t type = entry->type; /* Read before a temporary's tee may move the nodes. */
    /* The extend of a handle's box is matched with the box, never alone: the emitter fuses the two
     * into one instruction (pack_word). */
    bool fused = entry->kind == TA_IR_UNARY &&
        (entry->opcode == TA_IR_OP_I64_EXTEND_I32_U || entry->opcode == TA_IR_OP_I64_EXTEND_I32_S) &&
        entry->parent != 0 && ta_ir_shareable(boxes, entry->parent) != 0;
    uint32_t cost = fused ? 0 : ta_ir_shareable(boxes, node);
    if (cost == 0) return;
    /* One operator read again costs what computing it does where its value is moved into a local
     * or returned; read as another operator's operand, the read is free. */
    uint8_t consumer = ta_ir_consumer(ir, node);
    bool reuse = cost > 1 || consumer == TA_IR_UNARY || consumer == TA_IR_BINARY || consumer == TA_IR_CALL_INTRINSIC;
    for (uint32_t at = 0; at < boxes->count; ++at) {
        ta_ir_box_entry *box = &boxes->entries[at];
        if (!box->valid || !ta_ir_same_value(ir, box->node, node)) continue;
        if (!reuse) return;
        uint32_t temporary = ta_ir_box_temporary(boxes, box);
        if (temporary == 0) return;
        uint32_t read = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = temporary - 1, .type = type});
        if (read == 0) return;
        /* The expressions recorded inside node go with it: entries after box, the last ones made. */
        for (uint32_t inner = boxes->count; inner-- > at + 1;) {
            uint32_t up = boxes->entries[inner].node;
            while (up != 0 && up != node) up = ir->nodes[up].parent;
            if (up == node) boxes->entries[inner].valid = false;
        }
        ta_ir_replace_link(ir, node, read);
        return;
    }
    if (boxes->count < TA_IR_CSE_ENTRIES) boxes->entries[boxes->count++] = (ta_ir_box_entry){.node = node, .valid = true};
}

void ta_ir_share_boxes(ta_ir *ir, uint32_t root)
{
    if (ir->failed || ir->function == NULL || root == 0) return;
    ta_ir_boxes boxes = {.ir = ir, .first_temporary = ir->function->parameter_count + ir->function->local_count};
    ta_ir_fixed_globals(&boxes, root);
    ta_ir_cse_frame stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = (ta_ir_cse_frame){.node = root, .child = ir->nodes[root].first};
    while (depth > 0 && !ir->failed) {
        ta_ir_cse_frame *frame = &stack[depth - 1];
        uint32_t child = frame->child;
        if (child == 0) {
            uint8_t kind = ir->nodes[frame->node].kind;
            uint32_t node = frame->node;
            --depth;
            if (kind == TA_IR_BLOCK || kind == TA_IR_LOOP || kind == TA_IR_IF || kind == TA_IR_TRY_TABLE) {
                if (boxes.count > frame->count) boxes.count = frame->count;
                ta_ir_boxes_kill_writes(&boxes, node, boxes.count);
            } else ta_ir_cse_leave(&boxes, node);
            continue;
        }
        frame->child = ir->nodes[child].next;
        uint8_t kind = ir->nodes[child].kind;
        if (kind == TA_IR_LOOP) ta_ir_boxes_kill_writes(&boxes, child, boxes.count);
        if (kind == TA_IR_ELSE) {
            /* What held before the then: its kills undone, its boxes dropped. */
            const ta_ir_cse_frame *branch = frame;
            if (boxes.overflow || boxes.forgets != branch->forgets) ta_ir_boxes_forget(&boxes);
            else {
                while (boxes.killed > branch->killed) boxes.entries[boxes.kills[--boxes.killed]].valid = true;
                if (boxes.count > branch->count) boxes.count = branch->count;
            }
        }
        if (kind == TA_IR_THEN) {
            frame->count = boxes.count;
            frame->killed = boxes.killed;
            frame->forgets = boxes.forgets;
        }
        if (depth == TA_IR_OPT_STACK_LIMIT) return;
        stack[depth++] = (ta_ir_cse_frame){.node = child, .child = ir->nodes[child].first, .count = boxes.count};
    }
}
bool ta_ir_optimize(ta_ir *ir, uint32_t *root)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    if (!ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_sink_captures(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_const_prop(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    if (ir->function && ta_ir_dead_stores(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    ta_ir_eliminate_tdz(ir, *root);
    ta_ir_trim_dead(ir, *root);
    ta_ir_fall_through(ir, *root);
    ta_ir_rotate_loops(ir, *root);
    return ta_ir_rewrite(ir, root);
}
