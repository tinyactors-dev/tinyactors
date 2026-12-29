/* Mid-level IR optimizer (docs/ir.md): runs C analysis passes (dominating TDZ check elimination,
 * unreachable tail trimming) and spec-generated bottom-up local rewrite rules (build/ir-rewrite.inc)
 * over a function's flat ta_ir arena tree before either backend emits bytes. */
#include "ir.h"

/* Backend-neutral execution points: entry (3*n), operation (3*n+1), and shared exception
 * dispatch (3*n+2). Point 0 exits the function. The graph borrows arena scratch; querying
 * must finish before allocation-free rewrites, and close must precede any allocation. */
typedef struct {
    uint32_t incoming, outgoing, live, next_use;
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
    uint32_t *continuation, *handler, *order, *work, *reads, *stores;
    uint32_t *target_points, *target_next, *target_head; /* CALL_MULTI target writes by local */
    uint8_t *unreachable; /* per local: an access exists outside the reachable graph */
    const uint32_t *position; /* Optional graph-point order for frame intervals. */
    ta_frame_interval *intervals; /* Optional, only during final-frame queries. */
    uint32_t point_count, edge_count, edge_capacity, count, local_count;
} ta_ir_flow;

/* A call can throw or suspend even when its particular backend later fuses it into an opcode.
 * Suspension's normal successor is its resumption; lowered resume-kind tests express abrupt
 * return/throw and finally paths in the same tree. Never classify calls by backend encoding. */
static bool ta_ir_flow_call(uint8_t kind)
{
    return kind == TA_IR_CALL_INTRINSIC || kind == TA_IR_CALL_DEFINITION ||
        kind == TA_IR_CALL_INDIRECT || kind == TA_IR_CALL_MULTI;
}

static bool ta_ir_call_multi_writes(const ta_ir *ir, const ta_ir_node *entry, uint32_t local)
{
    if (entry->kind != TA_IR_CALL_MULTI) return false;
    for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next)
        if (ir->nodes[child].kind == TA_IR_LOCAL_TARGET && ir->nodes[child].index == local) return true;
    return false;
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
    if (entry->kind == TA_IR_RETURN || entry->kind == TA_IR_RETURN_MULTI || entry->kind == TA_IR_UNREACHABLE)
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
        if (entry->kind == TA_IR_LOCAL_GET || entry->kind == TA_IR_LOCAL_SET ||
            entry->kind == TA_IR_LOCAL_TEE || entry->kind == TA_IR_LOCAL_TARGET) {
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
    flow->stores = ta_ir_flow_array(&scratch, flow->local_count, sizeof *flow->stores);
    flow->unreachable = ta_ir_flow_array(&scratch, flow->local_count, sizeof *flow->unreachable);
    if (flow->reads == NULL || flow->stores == NULL || flow->unreachable == NULL) return false;
    uint32_t target_count = 0;
    for (uint32_t at = 0; at < flow->count; ++at) {
        const ta_ir_node *entry = &ir->nodes[flow->order[at]];
        if (entry->kind != TA_IR_CALL_MULTI) continue;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next)
            if (ir->nodes[child].kind == TA_IR_LOCAL_TARGET) ++target_count;
    }
    if (target_count != 0) {
        flow->target_points = ta_ir_flow_array(&scratch, target_count, sizeof *flow->target_points);
        flow->target_next = ta_ir_flow_array(&scratch, target_count, sizeof *flow->target_next);
        flow->target_head = ta_ir_flow_array(&scratch, flow->local_count, sizeof *flow->target_head);
        if (flow->target_points == NULL || flow->target_next == NULL || flow->target_head == NULL) return false;
        uint32_t target = 0;
        for (uint32_t at = 0; at < flow->count; ++at) {
            uint32_t node = flow->order[at];
            const ta_ir_node *entry = &ir->nodes[node];
            if (entry->kind != TA_IR_CALL_MULTI) continue;
            for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
                if (ir->nodes[child].kind != TA_IR_LOCAL_TARGET) continue;
                uint32_t local = ir->nodes[child].index;
                if (local >= flow->local_count) continue;
                flow->target_points[target] = 3 * node + 1;
                flow->target_next[target] = flow->target_head[local];
                flow->target_head[local] = target + 1;
                ++target;
            }
        }
    }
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
        if (entry->kind == TA_IR_CALL_MULTI) {
            for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next)
                if (ir->nodes[child].kind == TA_IR_LOCAL_TARGET && !flow->points[point].reachable)
                    flow->unreachable[ir->nodes[child].index] = 1;
            continue;
        }
        if (entry->kind != TA_IR_LOCAL_GET && entry->kind != TA_IR_LOCAL_SET && entry->kind != TA_IR_LOCAL_TEE) continue;
        if (!flow->points[point].reachable) {
            flow->unreachable[entry->index] = 1;
            continue;
        }
        if (entry->kind == TA_IR_LOCAL_GET) {
            flow->points[point].next_use = flow->reads[entry->index];
            flow->reads[entry->index] = point;
        } else {
            flow->points[point].next_use = flow->stores[entry->index];
            flow->stores[entry->index] = point;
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

/* An edge to the function exit is fallthrough unless it is an explicit return, throw or trap.
 * A try_table dispatch edge is fallthrough only when its catch target leaves the root. */
static bool ta_ir_flow_fallthrough(const ta_ir_flow *flow, uint32_t source)
{
    const ta_ir *ir = flow->ir;
    uint32_t node = source / 3;
    uint8_t kind = ir->nodes[node].kind;
    if (source % 3 == 2 && kind == TA_IR_TRY_TABLE)
        return ta_ir_flow_target(flow, ir->nodes[node].target) == 0;
    if (kind == TA_IR_RETURN || kind == TA_IR_RETURN_MULTI || kind == TA_IR_UNREACHABLE) return false;
    if (kind == TA_IR_THROW) {
        uint32_t handler = flow->handler[node];
        while (handler != 0 && ir->nodes[handler].index != ir->nodes[node].index)
            handler = flow->handler[handler];
        return handler != 0 && ta_ir_flow_target(flow, ir->nodes[handler].target) == 0;
    }
    return true;
}

bool ta_ir_falls_through(const ta_ir *ir, uint32_t root, bool *falls)
{
    if (ir == NULL || ir->arena == NULL || falls == NULL) return false;
    ta_ir copy = *ir;
    ta_arena arena = *ir->arena;
    arena.spill = NULL;
    copy.arena = &arena;
    ta_ir_flow flow;
    if (!ta_ir_flow_begin(&flow, &copy, root)) return false;
    bool result = false;
    for (uint32_t edge = 1; edge <= flow.edge_count && !result; ++edge) {
        const ta_ir_flow_edge *candidate = &flow.edges[edge];
        if (candidate->target != 0 || !flow.points[candidate->source].reachable) continue;
        result = ta_ir_flow_fallthrough(&flow, candidate->source);
    }
    ta_ir_flow_end(&flow);
    *falls = result;
    return true;
}

static void ta_ir_flow_interval(ta_ir_flow *flow, uint32_t local, uint32_t point)
{
    if (flow->intervals == NULL) return;
    ta_frame_interval *interval = &flow->intervals[local];
    uint32_t at = flow->position != NULL ? flow->position[point] : point;
    if (at < interval->first) interval->first = at;
    if (at > interval->last) interval->last = at;
}

static void ta_ir_flow_local(ta_ir_flow *flow, uint32_t local, uint8_t *live)
{
    const ta_ir *ir = flow->ir;
    /* Local+1 is a generation, not a bit matrix. No point clearing or whole-tree scan is
     * needed between locals; only this local's reachable reads seed its propagation. */
    uint32_t generation = local + 1;
    uint32_t count = 0;
    if (flow->intervals != NULL && flow->reads[local] != 0 && flow->target_head != NULL)
        for (uint32_t link = flow->target_head[local]; link != 0; link = flow->target_next[link - 1])
            ta_ir_flow_interval(flow, local, flow->target_points[link - 1]);
    for (uint32_t point = flow->reads[local]; point != 0; point = flow->points[point].next_use) {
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
        if (point % 3 == 1 && ta_ir_call_multi_writes(ir, written, local))
            ta_ir_flow_interval(flow, local, point);
        if (live != NULL && point % 3 == 1 && ta_ir_flow_call(ir->nodes[point / 3].kind)) live[local] = 1;
        for (uint32_t edge = flow->points[point].incoming; edge != 0; edge = flow->edges[edge].incoming) {
            uint32_t source = flow->edges[edge].source;
            if (!flow->points[source].reachable || flow->points[source].live == generation) continue;
            const ta_ir_node *entry = &ir->nodes[source / 3];
            if (source % 3 == 1 && ((entry->index == local &&
                (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE)) ||
                ta_ir_call_multi_writes(ir, entry, local))) {
                flow->points[source].dead_store = false;
                ta_ir_flow_interval(flow, local, source);
                continue;
            }
            flow->points[source].live = generation;
            flow->work[count++] = source;
        }
    }
}

static void ta_ir_flow_locals(ta_ir_flow *flow, ta_frame_live *live)
{
    if (live == NULL) return;
    for (uint32_t local = 0; local < flow->local_count; ++local) ta_ir_flow_local(flow, local, live->locals);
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

/* Give each graph point a position in the continuation walk's order: a node's entry before its
 * children, its operation after them, its continuation after them. Any total order keeps the
 * intervals sound; this one keeps disjoint live ranges from overlapping because tree allocation
 * order put a parent's write before a child's read. */
static void ta_ir_flow_positions(ta_ir_flow *flow, const ta_ir_continuation_state *state, ta_arena *arena)
{
    const ta_ir *ir = flow->ir;
    uint32_t *position = ta_ir_flow_array(arena, flow->point_count, sizeof *position);
    uint32_t *operation = ta_ir_flow_array(arena, ir->count, sizeof *operation);
    if (position == NULL || operation == NULL) return;
    for (uint32_t point = 0; point < flow->point_count; ++point) position[point] = point;
    for (uint32_t node = 0; node < ir->count; ++node) operation[node] = UINT32_MAX;
    for (uint32_t at = 0; at < state->plan.count; ++at) {
        uint32_t node = state->plan.steps[at].node;
        if (node < ir->count && state->plan.steps[at].kind == ir->nodes[node].kind && operation[node] == UINT32_MAX)
            operation[node] = at;
    }
    for (uint32_t at = 0; at < flow->count; ++at) {
        uint32_t node = flow->order[at];
        uint32_t first = state->frames[node].first, end = state->frames[node].end;
        uint32_t step = operation[node];
        if (step == UINT32_MAX) step = end > first ? end - 1u : first;
        position[3 * node] = 3u * first;
        position[3 * node + 1u] = 3u * step + 1u;
        position[3 * node + 2u] = 3u * end + 2u;
    }
    flow->position = position;
}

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
        live->count > ir->function->parameter_count) {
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
    if (flow.intervals != NULL) ta_ir_flow_positions(&flow, &state, &optional);
    if (flow.position == NULL) outputs->positions = NULL;
    if (outputs->positions != NULL)
        for (uint32_t node = 0; node < ir->count; ++node)
            outputs->positions[node] = flow.position[3 * node + 1];
    ta_ir_flow_locals(&flow, live);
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

/* Fills live->locals with the locals live across reachable calls or exceptional successors.
 * live->count must be the function's parameter and local count; no continuation plan is built. */
bool ta_ir_live_locals(ta_ir *ir, uint32_t root, ta_frame_live *live)
{
    if (ir == NULL || live == NULL || ir->function == NULL) return false;
    if (live->count != ir->function->parameter_count + ir->function->local_count) return false;
    ta_ir_flow flow;
    if (!ta_ir_flow_begin(&flow, ir, root)) return false;
    bool fits = flow.local_count <= live->count;
    if (fits) {
        ta_zero(live->locals, live->count);
        ta_ir_flow_locals(&flow, live);
    }
    ta_ir_flow_end(&flow);
    return fits;
}

enum {
    TA_IR_OPT_MAX_PASSES = 8,
    TA_IR_OPT_CONVERGE = 8,
    TA_IR_OPT_TDZ_SLOTS = 64,
    TA_IR_OPT_STACK_LIMIT = 512,
    TA_IR_OPT_CONST_LOCALS = 256,
};

typedef struct {
    uint32_t nodes[4];
    uint32_t count;
} ta_ir_match;

/* Pure leaf check: never traps, never reads mutable external state, never branches. */
bool ta_ir_is_pure(const ta_ir *ir, uint32_t node)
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

/* Redirect incoming links only. A replacement inside the old subtree still
 * needs its original sibling link while ta_ir_clear_dead walks that subtree. */
static void ta_ir_relink(ta_ir *ir, uint32_t old_node, uint32_t replacement)
{
    ta_ir_node *nodes = ir->nodes;
    uint32_t parent = nodes[old_node].parent;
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
}

static void ta_ir_replace_link(ta_ir *ir, uint32_t old_node, uint32_t replacement)
{
    uint32_t parent = ir->nodes[old_node].parent, next = ir->nodes[old_node].next;
    ta_ir_relink(ir, old_node, replacement);
    ta_ir_clear_dead(ir, old_node, replacement);
    ir->nodes[replacement].parent = parent;
    ir->nodes[replacement].next = next;
}

/* Put wrapper where node was and append node after any initializers. */
static void ta_ir_wrap(ta_ir *ir, uint32_t node, uint32_t wrapper)
{
    ta_ir_relink(ir, node, wrapper);
    ir->nodes[wrapper].parent = ir->nodes[node].parent;
    ir->nodes[wrapper].next = ir->nodes[node].next;
    ir->nodes[node].parent = ir->nodes[node].next = 0;
    ta_ir_attach(ir, wrapper, node);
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

/* ToInt32 of an i32 converted to f64 is that i32: both signed and unsigned conversions preserve
 * every 32-bit word through the exact double, and ToInt32 reduces it back to the same word. */
static uint32_t ta_ir_cancel_int32_conversion(ta_ir *ir, uint32_t node)
{
    const ta_ir_node *outer = &ir->nodes[node];
    if (outer->kind != TA_IR_CALL_INTRINSIC || outer->index != TA_INTRINSIC_NUMBER_INT32 ||
        outer->type != TA_BOOLEAN || outer->first == 0 || ir->nodes[outer->first].next != 0) return 0;
    uint32_t converted = outer->first;
    const ta_ir_node *inner = &ir->nodes[converted];
    if (inner->kind != TA_IR_UNARY || inner->type != TA_NUMBER ||
        (inner->opcode != TA_IR_OP_F64_CONVERT_I32_S && inner->opcode != TA_IR_OP_F64_CONVERT_I32_U) ||
        inner->first == 0 || ir->nodes[inner->first].next != 0 || ir->nodes[inner->first].type != TA_BOOLEAN) return 0;
    return inner->first;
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

typedef enum { TA_REWRITE_NORMAL, TA_REWRITE_FIELDS, TA_REWRITE_FINAL } ta_ir_rewrite_stage;
typedef struct {
    ta_ir_rewrite_stage stage;
    bool changed;
} ta_ir_rewrite_request;
static uint32_t ta_ir_number_typeof_guard(ta_ir *ir, uint32_t node);
static uint32_t ta_ir_truth_simplify(ta_ir *ir, uint32_t test, uint8_t known);

/* Inlining and scalar replacement can expose a function after the source call was lowered.
 * Only discard constant operands. A method must first prove its receiver unobservable. The call
 * uses the same refusal and undefined padding as source selection. */
uint32_t ta_ir_constant_definition(const ta_ir *ir, uint32_t value)
{
    const ta_ir_node *entry = &ir->nodes[value];
    if (!ir->program || ir->program->linked) return UINT32_MAX;
    uint32_t slot;
    if (entry->kind == TA_IR_I32_CONST && entry->type == TA_FUNCTION) slot = (uint32_t)entry->bits;
    else if (entry->kind == TA_IR_I64_CONST && entry->type == TA_DYNAMIC && ta_tag_kind(entry->bits) == TA_FUNCTION)
        slot = (uint32_t)entry->bits;
    else return UINT32_MAX;
    uint32_t definition = slot - TA_FIRST_GUEST_SLOT;
    return definition < ir->program->definitions ? definition : UINT32_MAX;
}

/* The native method a constant method key names for a receiver of `owner`'s kind, by
 * ta_native_method_at metadata; UINT32_MAX when no native method matches. */
static uint32_t ta_ir_native_method(const ta_ir *ir, uint16_t owner, uint32_t key)
{
    if (ir->program == NULL || ir->nodes[key].kind != TA_IR_I32_CONST || ir->nodes[key].type != TA_STRING) return UINT32_MAX;
    ta_bytes units;
    if (!ta_literal_utf16_at((ta_bytes){ir->program->data.data, ir->program->data.length},
            (uint32_t)ir->nodes[key].bits, &units)) return UINT32_MAX;
    for (uint32_t id = 1; id < TA_NATIVE_COUNT; ++id) {
        const ta_native_method *method = ta_native_method_at(id);
        if (method->owner != owner || method->length != units.length) continue;
        if (ta_equal(units, (ta_bytes){method->units, method->length})) return id;
    }
    return UINT32_MAX;
}

/* A native a program's RegExp search protocol hooks in dispatch: private aggregate analysis
 * leaves its calls to the dispatch. */
static bool ta_ir_native_hooked(const ta_ir *ir, uint32_t id)
{
    return ir->program != NULL && ir->program->regex_objects &&
        (id == TA_NATIVE_PROTO_STRING_SEARCH || id == TA_NATIVE_PROTO_REGEXP_SEARCH || id == TA_NATIVE_PROTO_REGEXP_TEST);
}

/* A member call's captured shape before selection: a typed local_tee receiver with one value
 * child and the one property read of a constant key from that same local, with the native method
 * metadata the key names. Private aggregate analysis uses this recognition; it is pure and
 * allocates nothing. */
typedef struct {
    uint32_t call, receiver, value, local, method, key;
    uint32_t arguments[TA_MAX_OPERANDS];
    uint32_t count;
    uint8_t type;
    uint16_t owner, id;
} ta_ir_native_member_call;

static bool ta_ir_native_member_call_match(const ta_ir *ir, uint32_t call, ta_ir_native_member_call *out)
{
    if (ir == NULL || ir->nodes == NULL || call == 0 || call >= ir->count || out == NULL) return false;
    const ta_ir_node *node = &ir->nodes[call];
    if (node->kind != TA_IR_CALL_DEFINITION || node->index != TA_CALL_DISPATCH ||
        node->bits != TA_IR_CALL_ARGUMENTS) return false;
    uint32_t receiver = node->first;
    if (receiver == 0 || ir->nodes[receiver].kind != TA_IR_LOCAL_TEE) return false;
    uint32_t value = ir->nodes[receiver].first;
    if (value == 0 || ir->nodes[value].next != 0) return false;
    uint8_t type = ir->nodes[receiver].variable;
    if (type == TA_DYNAMIC || type == TA_VOID || type == TA_IR_NEVER) return false;
    uint32_t method = ir->nodes[receiver].next;
    if (method == 0 || ir->nodes[method].kind != TA_IR_CALL_INTRINSIC) return false;
    uint32_t intrinsic = ir->nodes[method].index;
    if (intrinsic != TA_INTRINSIC_VALUE_READ_FIELD && intrinsic != TA_INTRINSIC_SHAPE_READ) return false;
    uint32_t local = ir->nodes[receiver].index;
    uint32_t read_receiver = ir->nodes[method].first;
    if (read_receiver == 0 || ir->nodes[read_receiver].kind != TA_IR_LOCAL_GET ||
        ir->nodes[read_receiver].index != local || ir->nodes[read_receiver].type != type) return false;
    uint32_t key = ir->nodes[read_receiver].next;
    uint32_t id = ta_ir_native_method(ir, type, key);
    if (id == UINT32_MAX) return false;
    uint32_t count = 0;
    for (uint32_t child = ir->nodes[method].next; child != 0; child = ir->nodes[child].next) {
        if (count == TA_MAX_OPERANDS) return false;
        out->arguments[count++] = child;
    }
    const ta_native_method *native = ta_native_method_at(id);
    out->call = call;
    out->receiver = receiver;
    out->value = value;
    out->local = local;
    out->method = method;
    out->key = key;
    out->count = count;
    out->type = type;
    out->owner = native->owner;
    out->id = (uint16_t)id;
    return true;
}

static bool ta_ir_select_call(ta_ir *ir, uint32_t node)
{
    ta_ir_node *call = &ir->nodes[node];
    if (call->index != TA_CALL_DISPATCH || call->bits != TA_IR_CALL_ARGUMENTS) return false;
    uint32_t receiver = call->first, value = ir->nodes[receiver].next;
    uint32_t definition = ta_ir_constant_definition(ir, value);
    if (definition == UINT32_MAX) {
        if (!call->refusal) call->refusal = TA_NO_ORIGIN;
        return false;
    }
    if (ir->nodes[receiver].kind != TA_IR_I64_CONST || ir->nodes[receiver].bits != ta_tag_prefix(TA_VOID)) {
        call->refusal = TA_RECEIVER;
        return false;
    }
    const ta_function *callee = &ir->program->functions[definition];
    if (callee == ir->function || !ta_function_written(callee) || callee->result_type == TA_VOID) {
        call->refusal = callee->result_type == TA_VOID ? TA_VOID_RESULT : TA_UNSETTLED;
        return false;
    }
    uint32_t arguments[TA_MAX_PARAMETERS], count = 0;
    for (uint32_t child = ir->nodes[value].next; child; child = ir->nodes[child].next) {
        if (count == TA_MAX_PARAMETERS) { call->refusal = TA_ARITY; return false; }
        arguments[count++] = child;
    }
    call->refusal = ta_ir_call_refusal(ir, callee, (ta_ir_children){arguments, count});
    if (call->refusal != TA_DIRECT) return false;
    if (count < callee->parameter_count) {
        /* Reuse the collected argument slots for the omitted undefined constants. Reserving
         * may move ir->nodes, so read the call node again below. */
        if (!ta_ir_reserve(ir, callee->parameter_count - count)) return false;
        for (uint32_t index = count; index < callee->parameter_count; ++index) {
            arguments[index] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
            if (arguments[index] == 0) return false;
        }
        for (uint32_t index = count; index < callee->parameter_count; ++index)
            ta_ir_attach(ir, node, arguments[index]);
        if (ir->failed) return false;
    }
    call = &ir->nodes[node];
    call->first = ir->nodes[value].next;
    if (!call->first) call->last = 0;
    call->index = definition;
    call->type = callee->result_type;
    ir->nodes[receiver].parent = ir->nodes[receiver].next = 0;
    ir->nodes[value].parent = ir->nodes[value].next = 0;
    return true;
}

/* Iterative post-order bottom-up rewrite pass over root; zero C recursion. */
static bool ta_ir_rewrite_tree(ta_ir *ir, uint32_t *root, ta_ir_rewrite_request *request)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    uint32_t current = *root;
    bool entering = true;
    request->changed = false;
    while (!ir->failed) {
        if (entering && ir->nodes[current].first != 0) {
            current = ir->nodes[current].first;
            continue;
        }
        uint32_t parent = ir->nodes[current].parent;
        uint32_t next = ir->nodes[current].next;
        if (request->stage == TA_REWRITE_FIELDS) {
            if (ir->nodes[current].kind == TA_IR_CALL_DEFINITION && ta_ir_select_call(ir, current))
                request->changed = true;
            /* Field temporaries now carry their initializers' types. Let the representation
             * pass box them for dynamic uses, just as it does for any other scalar. */
            uint32_t left = ir->nodes[current].first, right = left ? ir->nodes[left].next : 0;
            if (left && ta_ir_specialize_scalar(ir, current, (ta_ir_scalar_facts){ir->nodes[left].type,
                right ? ir->nodes[right].type : 0})) request->changed = true;
        }
        uint32_t passes = 0;
        while (!ir->failed && passes < TA_IR_OPT_MAX_PASSES) {
            uint32_t replacement = ta_ir_cancel_int32_conversion(ir, current);
            if (replacement == 0 && request->stage == TA_REWRITE_FINAL) replacement = ta_ir_number_typeof_guard(ir, current);
            if (replacement == 0) replacement = ta_ir_rewrite_node(ir, current);
            if (replacement == 0 || replacement == current) break;
            ta_ir_replace_link(ir, current, replacement);
            if (current == *root) *root = replacement;
            current = replacement;
            request->changed = true;
            ++passes;
        }
        if (parent == 0) break;
        entering = next != 0;
        current = entering ? next : parent;
    }
    return !ir->failed;
}

bool ta_ir_rewrite(ta_ir *ir, uint32_t *root)
{
    ta_ir_rewrite_request request = {.stage = TA_REWRITE_NORMAL};
    return ta_ir_rewrite_tree(ir, root, &request);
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
        if (entry->kind == TA_IR_LOCAL_GET || entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE ||
            entry->kind == TA_IR_LOCAL_TARGET) {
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
        if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE || entry->kind == TA_IR_LOCAL_TARGET) {
            uint32_t slot = entry->index;
            if (writes[slot] < 2) ++writes[slot];
            if (entry->kind != TA_IR_LOCAL_TARGET) stores[slot] = at;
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
        if (writes[slot] != 1 || store == 0 || ir->nodes[store].kind != TA_IR_LOCAL_SET) continue;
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

/* A capture whose every use reads its cell's value (cell_read of the local, nothing else: no
 * write, no closure capturing the cell, no other reader of the handle) needs no handle: each read
 * becomes closure_value(callee, index), the value cell_read(closure_cell(callee, index)) gives at
 * that point, uninitialized binding included. A closure's cells never change once it is made, so
 * looking the cell up again at each read finds the cell the entry's lookup found; the cell's value
 * is still read where the code reads it. A read inside a loop keeps the entry's lookup: one per
 * iteration would cost more than the handle saves. */
static bool ta_ir_fuse_captures(ta_ir *ir, uint32_t root)
{
    if (ir->program == NULL || ir->function == NULL || ir->arena == NULL || ir->nodes[root].kind != TA_IR_SEQUENCE) return false;
    uint32_t callee = ir->program->arity + 1;
    if (callee >= ir->function->parameter_count || callee >= TA_MAX_LOCALS) return false;
    uint32_t local_count = callee + 1;
    bool captures = false;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_LOCAL_GET || entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE ||
            entry->kind == TA_IR_LOCAL_TARGET) {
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
    ta_arena scratch = *ir->arena;
    scratch.spill = NULL;
    uint8_t *writes = ta_ir_flow_array(&scratch, local_count, sizeof *writes);
    uint32_t *stores = ta_ir_flow_array(&scratch, local_count, sizeof *stores);
    uint32_t *indices = ta_ir_flow_array(&scratch, local_count, sizeof *indices);
    if (writes == NULL || stores == NULL || indices == NULL) return false;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE || entry->kind == TA_IR_LOCAL_TARGET) {
            if (writes[entry->index] < 2) ++writes[entry->index];
            if (entry->kind != TA_IR_LOCAL_TARGET) stores[entry->index] = at;
        }
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    /* The entry's lookups: one store each, of closure_cell(callee, constant), in the root's list;
     * indices[slot] is the constant. */
    captures = false;
    for (uint32_t slot = 0; slot < local_count; ++slot) {
        uint32_t store = stores[slot];
        stores[slot] = 0;
        if (writes[slot] != 1 || store == 0 || ir->nodes[store].kind != TA_IR_LOCAL_SET) continue;
        uint32_t value = ir->nodes[store].first;
        if (value == 0 || ir->nodes[value].kind != TA_IR_CALL_INTRINSIC || ir->nodes[value].index != TA_INTRINSIC_CLOSURE_CELL) continue;
        uint32_t function = ir->nodes[value].first;
        uint32_t index = function ? ir->nodes[function].next : 0;
        if (function == 0 || ir->nodes[function].kind != TA_IR_LOCAL_GET || ir->nodes[function].index != callee ||
            index == 0 || ir->nodes[index].kind != TA_IR_I32_CONST || ir->nodes[index].next != 0) continue;
        uint32_t entry = ir->nodes[store].parent;
        while (entry != root && ir->nodes[entry].kind == TA_IR_SEQUENCE) entry = ir->nodes[entry].parent;
        if (entry != root) continue;
        stores[slot] = store;
        indices[slot] = (uint32_t)ir->nodes[index].bits;
        captures = true;
    }
    if (!captures) return false;
    /* Any other use of the handle, or a read in a loop, keeps the lookup (writes[slot] = 0). */
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->kind == TA_IR_LOCAL_GET && stores[entry->index] != 0) {
            uint32_t read = entry->parent;
            bool plain = read != 0 && ir->nodes[read].kind == TA_IR_CALL_INTRINSIC &&
                ir->nodes[read].index == TA_INTRINSIC_CELL_READ && ir->nodes[read].first == at && entry->next == 0;
            for (uint32_t up = read; plain && up != root; up = ir->nodes[up].parent)
                if (ir->nodes[up].kind == TA_IR_LOOP) plain = false;
            if (!plain) writes[entry->index] = 0;
        }
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    /* Each read needs an index constant: the first read of a capture takes the one its removed
     * lookup held, every other read a new one. Reserve the new ones before changing anything, so
     * a short workspace declines here with the tree untouched instead of failing the compilation
     * halfway through. The array grows from the arena's top, so keep the scratch below it. */
    uint32_t added = 0;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        uint32_t slot = entry->index;
        if (entry->kind == TA_IR_LOCAL_GET && stores[slot] != 0 && writes[slot] != 0) {
            if (writes[slot] == 2) ++added;
            writes[slot] = 2;
        }
        if (entry->first != 0) { at = entry->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    size_t bottom = ir->arena->used;
    ir->arena->used = scratch.used;
    bool room = ta_ir_reserve(ir, added);
    ir->arena->used = bottom;
    if (!room) return false;
    /* Each read in place: closure_value(callee, index), the cell_read and its get reused. */
    for (uint32_t at = root; at != 0;) {
        ta_ir_node *entry = &ir->nodes[at];
        uint32_t slot = entry->index;
        if (entry->kind == TA_IR_LOCAL_GET && stores[slot] != 0 && writes[slot] != 0) {
            uint32_t value = ir->nodes[stores[slot]].first, function = ir->nodes[value].first;
            uint32_t index = ir->nodes[value].last;
            if (index != function) { /* The lookup's own constant, detached from it. */
                ir->nodes[function].next = 0;
                ir->nodes[value].last = function;
                ir->nodes[index].parent = 0;
            } else index = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)indices[slot], .type = TA_BOOLEAN});
            entry->index = callee;
            entry->type = TA_DYNAMIC;
            ir->nodes[entry->parent].index = TA_INTRINSIC_CLOSURE_VALUE;
            ta_ir_attach(ir, entry->parent, index);
        }
        if (ir->nodes[at].first != 0) { at = ir->nodes[at].first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    bool changed = false;
    for (uint32_t slot = 0; slot < local_count; ++slot) {
        uint32_t store = stores[slot];
        if (store == 0 || writes[slot] == 0) continue;
        ta_ir_clear_dead(ir, ir->nodes[store].first, 0);
        ir->nodes[store].first = ir->nodes[store].last = 0;
        ir->nodes[store].kind = TA_IR_SEQUENCE;
        ir->nodes[store].type = TA_VOID;
        changed = true;
    }
    return changed;
}

static bool ta_ir_is_const_kind(uint8_t kind)
{
    return kind == TA_IR_I32_CONST || kind == TA_IR_I64_CONST || kind == TA_IR_F64_CONST;
}

static uint32_t ta_ir_scalar_next(const ta_ir *ir, uint32_t root, uint32_t node)
{
    if (ir->nodes[node].first != 0) return ir->nodes[node].first;
    while (node != root && ir->nodes[node].next == 0) node = ir->nodes[node].parent;
    return node == root ? 0 : ir->nodes[node].next;
}

static bool ta_ir_operand_child(const ta_ir *ir, uint32_t node, uint32_t child);

/* Stores on a straight-line path dominate subsequent reads until the next store.
 * Visit stores after their operands: a reused temporary may read its old value in the RHS.
 * A write under control flow (including a backedge) disqualifies the slot. */
static bool ta_ir_const_prop(ta_ir *ir, uint32_t root)
{
    if (ir->nodes[root].kind != TA_IR_SEQUENCE) return false;
    bool conditional[TA_IR_OPT_CONST_LOCALS] = {0};
    for (uint32_t at = root; at; at = ta_ir_scalar_next(ir, root, at)) {
        const ta_ir_node *entry = &ir->nodes[at];
        bool store = entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE;
        bool multi = entry->kind == TA_IR_CALL_MULTI;
        if (!store && !multi) continue;
        uint32_t child = at, parent = entry->parent;
        while (parent && parent != root && (ir->nodes[parent].kind == TA_IR_SEQUENCE ||
                                             ta_ir_operand_child(ir, parent, child))) {
            child = parent;
            parent = ir->nodes[parent].parent;
        }
        if (store) {
            if (entry->index >= TA_IR_OPT_CONST_LOCALS || conditional[entry->index]) continue;
            conditional[entry->index] = parent != root;
        } else {
            for (uint32_t target = entry->first; target != 0; target = ir->nodes[target].next) {
                const ta_ir_node *write = &ir->nodes[target];
                if (write->kind != TA_IR_LOCAL_TARGET || write->index >= TA_IR_OPT_CONST_LOCALS ||
                    conditional[write->index]) continue;
                conditional[write->index] = parent != root;
            }
        }
    }

    uint32_t const_node[TA_IR_OPT_CONST_LOCALS] = {0};
    bool changed = false, entering = true;
    for (uint32_t at = root; at != 0;) {
        ta_ir_node *entry = &ir->nodes[at];
        if (entering && entry->first) {
            at = entry->first;
            continue;
        }
        entering = entry->next != 0;
        at = at == root ? 0 : entering ? entry->next : entry->parent;
        if (entry->kind == TA_IR_CALL_MULTI) {
            for (uint32_t target = entry->first; target != 0; target = ir->nodes[target].next) {
                const ta_ir_node *write = &ir->nodes[target];
                if (write->kind == TA_IR_LOCAL_TARGET && write->index < TA_IR_OPT_CONST_LOCALS)
                    const_node[write->index] = 0;
            }
            continue;
        }
        uint32_t slot = entry->index;
        if (slot >= TA_IR_OPT_CONST_LOCALS || conditional[slot]) continue;
        if (entry->kind == TA_IR_LOCAL_GET && const_node[slot]) {
            const ta_ir_node *value = &ir->nodes[const_node[slot]];
            *entry = (ta_ir_node){.kind = value->kind, .bits = value->bits, .type = value->type,
                .parent = entry->parent, .next = entry->next, .site = entry->site};
            changed = true;
        } else if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) {
            const_node[slot] = 0;
            uint32_t value = entry->first;
            if (value && ir->nodes[value].kind == TA_IR_IF) {
                uint32_t yes = ir->nodes[ir->nodes[value].first].next, no = ir->nodes[yes].next;
                uint32_t left = ir->nodes[yes].last, right = ir->nodes[no].last;
                if (!left || !right || ir->nodes[left].kind != ir->nodes[right].kind ||
                    ir->nodes[left].bits != ir->nodes[right].bits || ir->nodes[left].type != ir->nodes[right].type ||
                    ir->nodes[left].type != ir->nodes[value].type || ta_ir_has_target(ir, value, value)) continue;
                value = left;
            }
            if (!value || !ta_ir_is_const_kind(ir->nodes[value].kind)) continue;
            if (entry->variable != ir->nodes[value].type &&
                !(entry->variable == TA_DYNAMIC && ir->nodes[value].type == TA_FUNCTION)) continue;
            const_node[slot] = value;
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
bool ta_ir_is_pure_tree(const ta_ir *ir, uint32_t root)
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

/* Scalar replacement uses construction facts, never a type's predicted fields or a value's tag.
 * shape_literal's layout proves distinct own data fields, without accessors, computed keys,
 * spread, named evaluation or __proto__. A private dense array is constructed by array_new
 * followed by literal appends, stored appends through aliases, existing-index writes or native
 * push calls recognized by the shared member-call metadata; each element keeps its value in a
 * scalar temporary and construction order and effects stay in place. A private array write
 * replaces an existing own index only; growing the length, filling a hole or reaching an
 * inherited setter refuses the whole candidate. Push construction needs the realm's
 * array_pristine proof and keeps the original array operations as its fallback arm. Other
 * construction paths remain ordinary values. The bounds only decline optimization; neither
 * aliases nor fields are truncated. One shared function budget pays for failed candidates too,
 * including layout searches. Whole-tree scans and commit work reserve conservative node-visit
 * bounds before starting; dominance, order, use scans and sibling checks charge each node they
 * actually visit. */
enum { TA_IR_SCALAR_ALIASES = 16, TA_IR_SCALAR_ACCESSES = 64, TA_IR_SCALAR_WORK_LIMIT = 65536 };
/* A selection adds a comparison per alternative on every iteration. Keep larger tables
 * indexed rather than turning a linear traversal into a quadratic chain of tests. */
enum { TA_IR_SCALAR_SELECTION_ROWS = 4 };
/* A push argument is copied for the fallback arm only when its pure tree is small. */
enum { TA_IR_SCALAR_PURE_NODES = 32 };
enum { TA_IR_SCALAR_LITERAL = 1, TA_IR_SCALAR_PUSH };

typedef struct {
    ta_ir *ir;
    uint32_t *root;
    uint32_t work;
} ta_ir_scalar_pass;

typedef struct {
    uint32_t node, field, receiver;
    uint32_t key; /* Dynamic index local, or UINT32_MAX for a constant or length access. */
    uint32_t payload; /* An array write's scalar value, after the field's type settles. */
} ta_ir_scalar_pair;

typedef struct {
    uint32_t body, local; /* A proven loop bound and its induction local. */
} ta_ir_scalar_bound;

typedef struct {
    uint32_t call, first, count, arg_offset; /* A recognized native push call and its elements. */
} ta_ir_scalar_push;

/* The shared private-array projection plan attached to a deferred for-of loop. The flat scalar
 * fields are row-major: rows elements of stride fields each. */
typedef struct {
    uint32_t count, rows, stride;
    uint32_t temporaries[TA_LITERAL_FIELDS];
    uint8_t types[TA_LITERAL_FIELDS];
    const ta_image_layout *layout;
    uint32_t site;
    uint32_t guard_local; /* Boolean local already holding array_pristine, or UINT32_MAX. */
    uint32_t array_local; /* Array local rebuilt in the false arm, or UINT32_MAX. */
} ta_ir_scalar_plan;

typedef struct {
    ta_ir *ir;
    ta_ir_scalar_pass *pass;
    const ta_image_layout *layout;
    uint32_t root, consumer, descriptor, count, literal;
    uint32_t element_count, literal_elements, push_start;
    uint8_t kind;
    uint32_t locals[TA_IR_SCALAR_ALIASES], stores[TA_IR_SCALAR_ALIASES], alias_count, array_alias_count;
    uint32_t values[TA_LITERAL_FIELDS], temporaries[TA_LITERAL_FIELDS];
    uint8_t types[TA_LITERAL_FIELDS], written[TA_LITERAL_FIELDS];
    uint32_t elements[TA_LITERAL_FIELDS];
    uint8_t element_types[TA_LITERAL_FIELDS], element_kind[TA_LITERAL_FIELDS];
    ta_ir_scalar_push pushes[TA_LITERAL_FIELDS];
    uint32_t push_count, push_args[TA_LITERAL_FIELDS], push_originals[TA_LITERAL_FIELDS], push_arg_count;
    uint32_t push_copy_nodes, guard_local, array_local;
    ta_ir_deferred *loops[TA_LITERAL_FIELDS];
    uint32_t loop_count;
    ta_ir_scalar_pair accesses[TA_IR_SCALAR_ACCESSES];
    uint32_t access_count;
    uint32_t pending[TA_IR_SCALAR_ACCESSES];
    uint32_t pending_count;
} ta_ir_scalar;

/* Reserve without multiplying until the product is known to fit. Exhaustion is not a compiler
 * failure: the candidate stays untouched and the remaining candidates are not attempted. */
static bool ta_ir_scalar_spend(ta_ir_scalar_pass *pass, uint32_t units, uint32_t repeats)
{
    if (repeats != 0 && units > pass->work / repeats) {
        pass->work = 0;
        return false;
    }
    pass->work -= units * repeats;
    return true;
}

/* Only the exact, effect-free handle boxing emitted by ta_ir_box_handle is transparent. */
static uint32_t ta_ir_scalar_box(const ta_ir *ir, uint32_t node, uint8_t type)
{
    uint32_t extend = ir->nodes[node].parent;
    if (extend == 0 || ir->nodes[extend].kind != TA_IR_UNARY ||
        ir->nodes[extend].opcode != TA_IR_OP_I64_EXTEND_I32_U || ir->nodes[node].next != 0) return node;
    uint32_t box = ir->nodes[extend].parent, tag = ir->nodes[extend].next;
    if (box == 0 || ir->nodes[box].kind != TA_IR_BINARY || ir->nodes[box].opcode != TA_IR_OP_I64_OR ||
        ir->nodes[box].first != extend || tag == 0 || ir->nodes[tag].kind != TA_IR_I64_CONST ||
        ir->nodes[tag].bits != ta_tag_prefix(type) || ir->nodes[tag].next != 0) return node;
    return box;
}

/* The scalar a field initializer holds when its tagged word is an exact effect-free box: a
 * value_number box or a box_handle word. The initializer itself stays the fallback. */
static uint8_t ta_ir_scalar_value(const ta_ir *ir, uint32_t node, uint32_t *value)
{
    const ta_ir_node *entry = &ir->nodes[node];
    *value = node;
    if (entry->type != TA_DYNAMIC)
        return entry->type == TA_VOID || entry->type == TA_IR_NEVER ? TA_DYNAMIC : entry->type;
    /* Constant folding has already canonicalized and boxed numeric literals. The tagged
     * constant still proves the lane, just like a value_number around a variable. */
    if (entry->kind == TA_IR_I64_CONST && ta_tag_kind(entry->bits) == TA_NUMBER) return TA_NUMBER;
    uint32_t first = entry->first, second = first ? ir->nodes[first].next : 0;
    if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_VALUE_NUMBER &&
        first != 0 && second == 0 && ir->nodes[first].type == TA_NUMBER) {
        *value = first;
        return TA_NUMBER;
    }
    if (entry->kind != TA_IR_BINARY || entry->opcode != TA_IR_OP_I64_OR || first == 0 ||
        second == 0 || ir->nodes[second].next != 0) return TA_DYNAMIC;
    const ta_ir_node *word = &ir->nodes[first], *tag = &ir->nodes[second];
    if (word->kind != TA_IR_UNARY || word->opcode != TA_IR_OP_I64_EXTEND_I32_U || word->first == 0 ||
        ir->nodes[word->first].next != 0 || tag->kind != TA_IR_I64_CONST) return TA_DYNAMIC;
    uint8_t type = ir->nodes[word->first].type;
    if (type == TA_NUMBER || type == TA_DYNAMIC || type == TA_VOID || type == TA_IR_NEVER ||
        tag->bits != ta_tag_prefix(type)) return TA_DYNAMIC;
    *value = word->first;
    return type;
}

static uint32_t ta_ir_scalar_alias_at(const ta_ir_scalar *scalar, uint32_t local)
{
    for (uint32_t at = 0; at < scalar->alias_count; ++at)
        if (scalar->locals[at] == local) return at;
    return UINT32_MAX;
}

static ta_ir_scalar_pair *ta_ir_scalar_record(ta_ir_scalar *scalar, uint32_t node, uint32_t field)
{
    if (!ta_ir_scalar_spend(scalar->pass, scalar->access_count + 1, 1)) return NULL;
    for (uint32_t at = 0; at < scalar->access_count; ++at)
        if (scalar->accesses[at].node == node)
            return scalar->accesses[at].field == field ? &scalar->accesses[at] : NULL;
    if (scalar->access_count == TA_IR_SCALAR_ACCESSES) return NULL;
    ta_ir_scalar_pair *pair = &scalar->accesses[scalar->access_count++];
    *pair = (ta_ir_scalar_pair){.node = node, .field = field, .key = UINT32_MAX};
    return pair;
}

/* The common enclosing ancestor of two nodes, charging one unit per parent step actually
 * visited; UINT32_MAX when the work budget is exhausted. */
static uint32_t ta_ir_scalar_common_parent(ta_ir_scalar *scalar, uint32_t left, uint32_t right)
{
    const ta_ir *ir = scalar->ir;
    uint32_t left_depth = 0, right_depth = 0;
    for (uint32_t at = left; at != 0; at = ir->nodes[at].parent) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        ++left_depth;
    }
    for (uint32_t at = right; at != 0; at = ir->nodes[at].parent) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        ++right_depth;
    }
    while (left_depth > right_depth) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        left = ir->nodes[left].parent;
        --left_depth;
    }
    while (right_depth > left_depth) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        right = ir->nodes[right].parent;
        --right_depth;
    }
    while (left != right) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        left = ir->nodes[left].parent;
        right = ir->nodes[right].parent;
    }
    return left;
}

/* A statement before use on every path: only sequences may enclose its definition on the way to
 * the common statement list. In particular, a definition inside a branch, loop, labelled block
 * or try cannot prove a read outside it; exceptional entry never becomes normal dominance.
 * Returns the common statement list, 0 when not dominated, or UINT32_MAX on budget exhaustion;
 * each parent and sibling step is charged as it is visited. */
static uint32_t ta_ir_scalar_dominance(ta_ir_scalar *scalar, uint32_t store, uint32_t use)
{
    const ta_ir *ir = scalar->ir;
    uint32_t common = ta_ir_scalar_common_parent(scalar, store, use);
    if (common == UINT32_MAX) return UINT32_MAX;
    if (common == 0 || common == store || common == use) return 0;
    uint8_t kind = ir->nodes[common].kind;
    if (kind != TA_IR_SEQUENCE && kind != TA_IR_BLOCK && kind != TA_IR_THEN && kind != TA_IR_ELSE) return 0;
    while (ir->nodes[store].parent != common) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        store = ir->nodes[store].parent;
        if (ir->nodes[store].kind != TA_IR_SEQUENCE) return 0;
    }
    while (ir->nodes[use].parent != common) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        use = ir->nodes[use].parent;
    }
    for (uint32_t after = ir->nodes[store].next; after != 0; after = ir->nodes[after].next) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return UINT32_MAX;
        if (after == use) return common;
    }
    return 0;
}

static bool ta_ir_scalar_dominates(ta_ir_scalar *scalar, uint32_t store, uint32_t use)
{
    uint32_t common = ta_ir_scalar_dominance(scalar, store, use);
    return common != 0 && common != UINT32_MAX;
}

/* The actual own field by name, not shape_read's speculative slot. A missing field may consult
 * an inherited getter or setter that observes or mutates the object, so it refuses the whole
 * candidate. A shape_write carries its key, slot hint and boxed value in that order. */
static uint32_t ta_ir_scalar_field(const ta_ir_scalar *scalar, uint32_t node)
{
    const ta_ir *ir = scalar->ir;
    uint32_t receiver = ir->nodes[node].first;
    uint32_t key = receiver ? ir->nodes[receiver].next : 0;
    if (key == 0 || ir->nodes[key].kind != TA_IR_I32_CONST) return UINT32_MAX;
    uint32_t hint = ir->nodes[key].next;
    if (ir->nodes[node].index == TA_INTRINSIC_SHAPE_READ) {
        if (hint == 0 || ir->nodes[hint].kind != TA_IR_I32_CONST || ir->nodes[hint].next != 0) return UINT32_MAX;
    } else if (ir->nodes[node].index == TA_INTRINSIC_SHAPE_WRITE) {
        uint32_t value = hint ? ir->nodes[hint].next : 0;
        if (hint == 0 || ir->nodes[hint].kind != TA_IR_I32_CONST || value == 0 || ir->nodes[value].next != 0)
            return UINT32_MAX;
    } else if (hint != 0) return UINT32_MAX;
    uint32_t name = (uint32_t)ir->nodes[key].bits;
    ta_bytes data = {ir->program->data.data, ir->program->data.length};
    /* A read names "length" by the built-in key (ta_tree_member_name); a literal's field, by its text. */
    for (uint32_t field = 0; field < scalar->count; ++field) {
        uint32_t reference = scalar->layout->names[field];
        ta_bytes left = {ta_length_units, sizeof ta_length_units}, right;
        if (name == reference) return field;
        if ((name != (uint32_t)TA_FIELD_LENGTH && !ta_literal_utf16_at(data, name, &left)) ||
            !ta_literal_utf16_at(data, reference, &right) || left.length != right.length) continue;
        if (left.length > scalar->pass->work) {
            scalar->pass->work = 0;
            return UINT32_MAX;
        }
        if (!ta_ir_scalar_spend(scalar->pass, (uint32_t)left.length, 1)) return UINT32_MAX;
        if (ta_equal(left, right)) return field;
    }
    return UINT32_MAX;
}

/* Records a validated access and its exact field for the commit. A written field uses a
 * dynamic temporary, so existing boxing and specialization handle it. */
static bool ta_ir_scalar_access(ta_ir_scalar *scalar, uint32_t node)
{
    const ta_ir *ir = scalar->ir;
    if (ir->nodes[node].kind != TA_IR_CALL_INTRINSIC || ir->nodes[node].type != TA_DYNAMIC) return false;
    uint32_t field = ta_ir_scalar_field(scalar, node);
    if (field == UINT32_MAX || ta_ir_scalar_record(scalar, node, field) == NULL) return false;
    if (ir->nodes[node].index == TA_INTRINSIC_SHAPE_WRITE) {
        scalar->written[field] = 1;
        scalar->types[field] = TA_DYNAMIC;
    }
    return true;
}

static bool ta_ir_scalar_array_access(ta_ir_scalar *scalar, uint32_t node);

/* The statement holding node: the direct child of a statement list (a sequence whose value is
 * void or never, a block, an arm or a loop body). Lowering gives a statement's temporaries back
 * when its frame closes (ta_tree_give_back), so later statements reuse their slots. */
static uint32_t ta_ir_scalar_statement(const ta_ir *ir, uint32_t node)
{
    uint32_t at = node;
    for (;;) {
        uint32_t parent = ir->nodes[at].parent;
        if (parent == 0) return at;
        uint8_t kind = ir->nodes[parent].kind;
        if (kind == TA_IR_BLOCK || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_LOOP ||
            kind == TA_IR_TRY_TABLE ||
            (kind == TA_IR_SEQUENCE &&
             (ir->nodes[parent].type == TA_VOID || ir->nodes[parent].type == TA_IR_NEVER)))
            return at;
        at = parent;
    }
}

/* A local_tee of a record or array, kept by lowering while it reads one field through it. Its
 * kept local is read only by field reads inside the shape_write's value child or by the callee
 * read of a call, and never overwritten there. */
static bool ta_ir_scalar_tee_ok(ta_ir_scalar *scalar, uint32_t tee)
{
    const ta_ir *ir = scalar->ir;
    if (ir->nodes[tee].kind != TA_IR_LOCAL_TEE) return false;
    uint32_t value = ir->nodes[tee].first;
    if (value == 0 || ir->nodes[value].next != 0 || ir->nodes[tee].variable != ir->nodes[value].type) return false;
    uint32_t payload = value;
    bool fresh = false;
    if (ta_ir_scalar_value(ir, value, &payload) != scalar->kind) {
        if (ir->nodes[value].kind != TA_IR_LOCAL_GET) return false;
        payload = value;
    } else if (payload == scalar->literal) {
        fresh = true;
    }
    bool alias = ir->nodes[payload].kind == TA_IR_LOCAL_GET &&
        ta_ir_scalar_alias_at(scalar, ir->nodes[payload].index) != UINT32_MAX;
    if (!alias && !fresh) return false;
    uint32_t parent = ir->nodes[tee].parent;
    /* A receiver passed only to a known function that cannot observe it does not escape.
     * The callee must read its own field from this exact receiver, with no other use of
     * the saved reference. Check field writes after all aliases have been visited. */
    if (ir->nodes[parent].kind == TA_IR_CALL_DEFINITION && ir->nodes[parent].index == TA_CALL_DISPATCH &&
        ir->nodes[parent].bits == TA_IR_CALL_ARGUMENTS && ir->nodes[parent].first == tee) {
        uint32_t read = ir->nodes[tee].next, get = read ? ir->nodes[read].first : 0;
        bool access = get != 0 && ir->nodes[get].kind == TA_IR_LOCAL_GET &&
            ir->nodes[get].index == ir->nodes[tee].index;
        if (access && scalar->kind == TA_ARRAY) access = ta_ir_scalar_array_access(scalar, read);
        else if (access)
            access = (ir->nodes[read].index == TA_INTRINSIC_SHAPE_READ ||
                      ir->nodes[read].index == TA_INTRINSIC_VALUE_READ_FIELD) && ta_ir_scalar_access(scalar, read);
        if (!access) return false;
        uint32_t statement = ta_ir_scalar_statement(ir, tee);
        for (uint32_t at = statement; at != 0; at = ta_ir_scalar_next(ir, statement, at)) {
            if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
            if (at != get && ir->nodes[at].kind == TA_IR_LOCAL_GET &&
                ir->nodes[at].index == ir->nodes[tee].index) return false;
        }
        ta_ir_scalar_pair *pair = &scalar->accesses[scalar->access_count - 1];
        if (pair->node != read) return false;
        pair->receiver = tee;
        return true;
    }
    if (fresh) return false;
    if (parent == 0 || ir->nodes[parent].first != tee || ir->nodes[parent].index != TA_INTRINSIC_SHAPE_WRITE ||
        !ta_ir_scalar_access(scalar, parent)) return false;
    uint32_t key = ir->nodes[tee].next;
    uint32_t hint = key ? ir->nodes[key].next : 0;
    uint32_t value_child = hint ? ir->nodes[hint].next : 0;
    if (value_child == 0) return false;
    uint32_t kept = ir->nodes[tee].index;
    for (uint32_t at = value_child; at != 0; at = ta_ir_scalar_next(ir, value_child, at)) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->index == kept && (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE ||
            entry->kind == TA_IR_LOCAL_TARGET)) return false;
        if (entry->kind != TA_IR_LOCAL_GET || entry->index != kept) continue;
        uint32_t use = entry->parent;
        if (use == 0 || ir->nodes[use].first != at || ir->nodes[use].kind != TA_IR_CALL_INTRINSIC ||
            ir->nodes[use].type != TA_DYNAMIC) return false;
        uint32_t intrinsic = ir->nodes[use].index;
        if (intrinsic != TA_INTRINSIC_SHAPE_READ && intrinsic != TA_INTRINSIC_VALUE_READ_FIELD &&
            intrinsic != TA_INTRINSIC_OBJECT_READ_FIELD) return false;
        if (!ta_ir_scalar_access(scalar, use)) return false;
    }
    return true;
}

static bool ta_ir_scalar_alias(ta_ir_scalar *scalar, uint32_t store)
{
    const ta_ir *ir = scalar->ir;
    uint32_t local = ir->nodes[store].index;
    for (uint32_t at = 0; at < scalar->alias_count; ++at)
        if (scalar->locals[at] == local) return scalar->stores[at] == store;
    if (ir->nodes[store].kind != TA_IR_LOCAL_SET) return false;
    if (scalar->alias_count == TA_IR_SCALAR_ALIASES || local < ir->function->parameter_count) return false;
    scalar->locals[scalar->alias_count] = local;
    scalar->stores[scalar->alias_count++] = store;
    return true;
}

/* The lowering's numeric constant key: an integer in [0, count); a variable, fraction, negative
 * index or out-of-bounds index refuses the whole candidate. */
static bool ta_ir_scalar_array_field(const ta_ir_scalar *scalar, uint32_t key, uint32_t *field)
{
    const ta_ir *ir = scalar->ir;
    if (key == 0 || ir->nodes[key].kind != TA_IR_F64_CONST) return false;
    double index = ((ta_binary64){.bits = ir->nodes[key].bits}).number;
    if (!(index >= 0) || !(index < (double)scalar->element_count)) return false;
    uint32_t at = (uint32_t)index;
    if ((double)at != index) return false;
    *field = at;
    return true;
}

/* A write to an existing own index replaces that element. The array is dense, so the index is
 * an own data property: the write cannot grow the length, fill a hole or invoke an inherited
 * setter. Anything else refuses the whole candidate. The written value keeps the latest state
 * of the element's temporary through later reads. */
static bool ta_ir_scalar_array_write(ta_ir_scalar *scalar, uint32_t node)
{
    const ta_ir *ir = scalar->ir;
    if (ir->nodes[node].kind != TA_IR_CALL_INTRINSIC || ir->nodes[node].index != TA_INTRINSIC_ARRAY_WRITE ||
        ir->nodes[node].type != TA_DYNAMIC) return false;
    uint32_t receiver = ir->nodes[node].first;
    uint32_t key = receiver ? ir->nodes[receiver].next : 0;
    uint32_t value = key ? ir->nodes[key].next : 0;
    if (receiver == 0 || key == 0 || value == 0 || ir->nodes[value].next != 0) return false;
    uint32_t field;
    if (!ta_ir_scalar_array_field(scalar, key, &field)) return false;
    if (ta_ir_scalar_record(scalar, node, field) == NULL) return false;
    uint32_t payload;
    uint8_t type = ta_ir_scalar_value(ir, value, &payload);
    if (type != scalar->types[field]) scalar->types[field] = TA_DYNAMIC;
    scalar->written[field] = 1;
    return true;
}

static bool ta_ir_scalar_number_local(const ta_ir *ir, uint32_t node, uint32_t local)
{
    return node != 0 && ir->nodes[node].kind == TA_IR_LOCAL_GET &&
        ir->nodes[node].index == local && ir->nodes[node].type == TA_NUMBER;
}

static bool ta_ir_scalar_one(const ta_ir *ir, uint32_t node)
{
    return node != 0 && ir->nodes[node].kind == TA_IR_F64_CONST &&
        ir->nodes[node].bits == ta_ir_double_bits(1.0);
}

static bool ta_ir_scalar_count_expression(const ta_ir_scalar *scalar, uint32_t node)
{
    const ta_ir *ir = scalar->ir;
    if (node == 0) return false;
    if (ir->nodes[node].kind == TA_IR_F64_CONST) {
        double bound = ((ta_binary64){.bits = ir->nodes[node].bits}).number;
        return bound >= 0 && bound <= (double)scalar->count;
    }
    /* A matching local number alone does not establish which array supplied the length. */
    if (ir->nodes[node].kind != TA_IR_CALL_INTRINSIC || ir->nodes[node].index != TA_INTRINSIC_ARRAY_LENGTH)
        return false;
    for (uint32_t at = 0; at < scalar->access_count; ++at)
        if (scalar->accesses[at].node == node) return true;
    return false;
}

/* The loop's exit branch tests i >= count (or !(i < count)); body runs with 0 <= i < count. */
static bool ta_ir_scalar_bound_test(const ta_ir_scalar *scalar, uint32_t node, uint32_t local)
{
    const ta_ir *ir = scalar->ir;
    const ta_ir_node *entry = &ir->nodes[node];
    bool inverted = entry->kind == TA_IR_UNARY && entry->opcode == TA_IR_OP_I32_EQZ;
    if (inverted) entry = &ir->nodes[entry->first];
    if (entry->kind != TA_IR_BINARY) return false;
    uint32_t left = entry->first, right = left ? ir->nodes[left].next : 0;
    if (right == 0 || ir->nodes[right].next != 0) return false;
    if (entry->opcode == (inverted ? TA_IR_OP_F64_LT : TA_IR_OP_F64_GE))
        return ta_ir_scalar_number_local(ir, left, local) && ta_ir_scalar_count_expression(scalar, right);
    if (entry->opcode == (inverted ? TA_IR_OP_F64_GT : TA_IR_OP_F64_LE))
        return ta_ir_scalar_number_local(ir, right, local) && ta_ir_scalar_count_expression(scalar, left);
    return false;
}

static uint32_t ta_ir_scalar_loop_body(const ta_ir *ir, uint32_t node)
{
    while (node && ir->nodes[ir->nodes[node].parent].kind != TA_IR_LOOP) node = ir->nodes[node].parent;
    return node;
}

/* The initial zero dominates the loop, the exit comparison proves the bound and the only other
 * store is the post-body increment: together they prove 0 <= local < bound on every iteration.
 * Store facts come from the shared flow graph, and one proof serves every indexed read of the
 * loop. Any unreachable access to the index local declines the proof rather than risk missing a
 * mutation outside the reachable store list. */
static bool ta_ir_scalar_bound_proof(ta_ir_scalar *scalar, const ta_ir_flow *flow, ta_ir_scalar_bound *bound)
{
    const ta_ir *ir = scalar->ir;
    uint32_t body = bound->body, local = bound->local;
    if (!ta_ir_scalar_spend(scalar->pass, 32, 1)) return false;
    if (body == 0 || ir->nodes[body].kind != TA_IR_BLOCK) return false;
    uint32_t loop = ir->nodes[body].parent;
    if (loop == 0 || ir->nodes[loop].kind != TA_IR_LOOP) return false;
    uint32_t test = ir->nodes[loop].first;
    if (test == 0 || test == body || ir->nodes[test].kind != TA_IR_BR_IF) return false;
    uint32_t condition = ir->nodes[test].first;
    if (condition == 0 || !ta_ir_scalar_bound_test(scalar, condition, local)) return false;
    if (local >= flow->local_count || flow->unreachable[local] ||
        (flow->target_head != NULL && flow->target_head[local] != 0)) return false;
    uint32_t init = 0, update = 0, writes = 0;
    for (uint32_t at = flow->stores[local]; at != 0; at = flow->points[at].next_use) {
        uint32_t node = at / 3;
        const ta_ir_node *entry = &ir->nodes[node];
        if (entry->index != local || (entry->kind != TA_IR_LOCAL_SET && entry->kind != TA_IR_LOCAL_TEE)) continue;
        if (++writes > 2) return false;
        uint32_t inside = node;
        while (inside != 0 && inside != loop) inside = ir->nodes[inside].parent;
        if (inside != loop) {
            if (init != 0) return false;
            init = node;
        } else {
            if (update != 0) return false;
            update = node;
        }
    }
    if (init == 0 || update == 0) return false;
    if (ir->nodes[init].kind != TA_IR_LOCAL_SET || ir->nodes[init].variable != TA_NUMBER) return false;
    uint32_t initial = ir->nodes[init].first;
    if (initial == 0 || ir->nodes[initial].next != 0 || ir->nodes[initial].kind != TA_IR_F64_CONST ||
        ir->nodes[initial].bits != 0 || !ta_ir_scalar_dominates(scalar, init, loop)) return false;
    uint32_t step = update;
    while (step != 0 && ir->nodes[step].parent != loop) step = ir->nodes[step].parent;
    uint32_t after = ir->nodes[body].next;
    while (after && after != step) after = ir->nodes[after].next;
    if (!after) return false;
    if (ir->nodes[update].kind != TA_IR_LOCAL_SET) return false;
    uint32_t value = ir->nodes[update].first;
    if (value == 0 || ir->nodes[value].next != 0 || ir->nodes[value].kind != TA_IR_BINARY ||
        ir->nodes[value].opcode != TA_IR_OP_F64_ADD || ir->nodes[value].type != TA_NUMBER) return false;
    uint32_t left = ir->nodes[value].first, right = left ? ir->nodes[left].next : 0;
    if (right == 0 || ir->nodes[right].next != 0) return false;
    bool left_local = ta_ir_scalar_number_local(ir, left, local);
    bool right_local = ta_ir_scalar_number_local(ir, right, local);
    if (!((left_local && ta_ir_scalar_one(ir, right)) || (right_local && ta_ir_scalar_one(ir, left)))) return false;
    return true;
}

/* Consume the per-loop bound evidence for every dynamic indexed read of the candidate. */
static bool ta_ir_scalar_array_bounds(ta_ir_scalar *scalar, const ta_ir_flow *flow)
{
    const ta_ir *ir = scalar->ir;
    ta_ir_scalar_bound bounds[TA_IR_SCALAR_ACCESSES];
    uint32_t bound_count = 0;
    for (uint32_t at = 0; at < scalar->access_count; ++at) {
        ta_ir_scalar_pair *access = &scalar->accesses[at];
        if (access->key == UINT32_MAX) continue;
        if (access->receiver || scalar->count > TA_IR_SCALAR_SELECTION_ROWS) return false;
        uint32_t body = ta_ir_scalar_loop_body(ir, access->node);
        uint32_t local = access->key;
        bool known = false;
        for (uint32_t index = 0; index < bound_count && !known; ++index)
            known = bounds[index].body == body && bounds[index].local == local;
        if (!known) {
            if (bound_count == TA_IR_SCALAR_ACCESSES) return false;
            ta_ir_scalar_bound *bound = &bounds[bound_count];
            *bound = (ta_ir_scalar_bound){.body = body, .local = local};
            if (!ta_ir_scalar_bound_proof(scalar, flow, bound)) return false;
            ++bound_count;
        }
        access->field = 0;
    }
    return true;
}

/* A constant or proven-bounded own-index read of a private dense array, or its fixed length. */
static bool ta_ir_scalar_array_access(ta_ir_scalar *scalar, uint32_t node)
{
    const ta_ir *ir = scalar->ir;
    if (ir->nodes[node].kind != TA_IR_CALL_INTRINSIC) return false;
    uint32_t intrinsic = ir->nodes[node].index;
    if (intrinsic == TA_INTRINSIC_ARRAY_LENGTH) {
        if (ir->nodes[node].type != TA_NUMBER || ir->nodes[node].first == 0 ||
            ir->nodes[ir->nodes[node].first].next != 0) return false;
        return ta_ir_scalar_record(scalar, node, UINT32_MAX) != NULL;
    }
    if (ir->nodes[node].type != TA_DYNAMIC) return false;
    if (intrinsic != TA_INTRINSIC_ARRAY_READ && intrinsic != TA_INTRINSIC_PROPERTY_READ) return false;
    uint32_t receiver = ir->nodes[node].first;
    uint32_t key = receiver ? ir->nodes[receiver].next : 0, field;
    if (receiver == 0 || key == 0 || ir->nodes[key].next != 0) return false;
    if (ta_ir_scalar_array_field(scalar, key, &field))
        return ta_ir_scalar_record(scalar, node, field) != NULL;
    if (ir->nodes[key].kind != TA_IR_LOCAL_GET || ir->nodes[key].type != TA_NUMBER) return false;
    uint32_t local = ir->nodes[key].index;
    ta_ir_scalar_pair *pair = ta_ir_scalar_record(scalar, node, UINT32_MAX);
    if (pair == NULL) return false;
    pair->key = local;
    return true;
}

/* A native push call on a private array alias: the shared member-call metadata proves the
 * constant method key names TA_NATIVE_ARRAY_APPEND for the typed receiver. Its value is
 * discarded; the call becomes element stores in a fast arm guarded by array_pristine and the
 * original call stays in the fallback arm. */
static bool ta_ir_scalar_push_use(ta_ir_scalar *scalar, uint32_t value, uint32_t tee)
{
    const ta_ir *ir = scalar->ir;
    uint32_t call = ir->nodes[tee].parent;
    if (call == 0 || ir->nodes[call].kind != TA_IR_CALL_DEFINITION) return false;
    ta_ir_native_member_call found;
    if (!ta_ir_native_member_call_match(ir, call, &found) || found.receiver != tee || found.value != value ||
        found.owner != TA_ARRAY || found.id != TA_NATIVE_ARRAY_APPEND || ta_ir_native_hooked(ir, found.id)) return false;
    if (ir->nodes[value].kind != TA_IR_LOCAL_GET ||
        ta_ir_scalar_alias_at(scalar, ir->nodes[value].index) == UINT32_MAX) return false;
    uint32_t drop = ir->nodes[call].parent;
    if (drop == 0 || ir->nodes[drop].kind != TA_IR_DROP || ir->nodes[drop].first != call ||
        ir->nodes[call].next != 0) return false;
    if (scalar->push_count == TA_LITERAL_FIELDS || scalar->push_arg_count > TA_LITERAL_FIELDS - found.count) return false;
    if (found.count > TA_LITERAL_FIELDS - scalar->element_count) return false;
    for (uint32_t at = 0; at < scalar->push_count; ++at)
        if (scalar->pushes[at].call == call) return false;
    /* The receiver's kept local is written once and read only by the method read. */
    uint32_t statement = ta_ir_scalar_statement(ir, tee), reads = 0;
    for (uint32_t at = statement; at != 0; at = ta_ir_scalar_next(ir, statement, at)) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        const ta_ir_node *entry = &ir->nodes[at];
        if (entry->index == found.local &&
            (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE || entry->kind == TA_IR_LOCAL_TARGET) &&
            at != tee) return false;
        if (entry->kind == TA_IR_LOCAL_GET && entry->index == found.local) {
            if (at != ir->nodes[found.method].first) return false;
            ++reads;
        }
    }
    if (reads != 1) return false;
    uint32_t first = scalar->element_count, offset = scalar->push_arg_count;
    for (uint32_t index = 0; index < found.count; ++index) {
        uint32_t arg = found.arguments[index], payload = arg;
        uint8_t type = ta_ir_scalar_value(ir, arg, &payload);
        if (payload == 0) return false;
        uint32_t element = scalar->element_count++;
        scalar->elements[element] = payload;
        scalar->element_types[element] = type;
        scalar->element_kind[element] = TA_IR_SCALAR_PUSH;
        scalar->values[element] = payload;
        scalar->types[element] = type;
        scalar->push_args[scalar->push_arg_count] = payload;
        scalar->push_originals[scalar->push_arg_count++] = arg;
    }
    scalar->pushes[scalar->push_count++] = (ta_ir_scalar_push){.call = call, .first = first, .count = found.count,
        .arg_offset = offset};
    if (scalar->push_start == UINT32_MAX) scalar->push_start = first;
    scalar->count = scalar->element_count;
    return true;
}

/* The statement unit holding node: a drop and single-child void sequence wrappers belong to
 * the statement; a list container's direct child is the unit. */
static uint32_t ta_ir_scalar_unit(const ta_ir *ir, uint32_t node)
{
    uint32_t at = node;
    for (;;) {
        uint32_t parent = ir->nodes[at].parent;
        if (parent == 0) return at;
        uint8_t kind = ir->nodes[parent].kind;
        if ((kind == TA_IR_DROP || (kind == TA_IR_SEQUENCE && ir->nodes[parent].type == TA_VOID)) &&
            ir->nodes[parent].first == at && ir->nodes[at].next == 0) {
            at = parent;
            continue;
        }
        return at;
    }
}

/* A construction or push site runs once per construction only in straight-line code: no branch,
 * loop, labelled block or try path may enclose it. The function body root is exempt. */
static bool ta_ir_scalar_once(const ta_ir *ir, uint32_t root, uint32_t node)
{
    if (node == 0 || node >= ir->count || root == 0 || root >= ir->count) return false;
    for (uint32_t at = node; at != root;) {
        uint32_t parent = ir->nodes[at].parent;
        if (parent == 0 || parent >= ir->count) return false;
        at = parent;
        if (at == root) break;
        uint8_t kind = ir->nodes[at].kind;
        if (kind == TA_IR_IF || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_LOOP ||
            kind == TA_IR_TRY_TABLE || kind == TA_IR_BLOCK || kind == TA_IR_BR_TABLE || kind == TA_IR_CASE)
            return false;
    }
    return true;
}

/* A read may run inside a loop after the pushes, but not conditionally or in a try path. A loop
 * body's block is allowed; catch, switch and labelled blocks are not. */
static bool ta_ir_scalar_read_site(const ta_ir *ir, uint32_t root, uint32_t node)
{
    if (node == 0 || node >= ir->count || root == 0 || root >= ir->count) return false;
    bool in_loop = false;
    for (uint32_t at = node; at != root;) {
        uint32_t parent = ir->nodes[at].parent;
        if (parent == 0 || parent >= ir->count) return false;
        at = parent;
        if (at == root) break;
        uint8_t kind = ir->nodes[at].kind;
        if (kind == TA_IR_LOOP) in_loop = true;
        if (kind == TA_IR_IF || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_TRY_TABLE ||
            kind == TA_IR_BR_TABLE || kind == TA_IR_CASE ||
            (kind == TA_IR_BLOCK && !in_loop && ir->nodes[ir->nodes[at].parent].kind != TA_IR_LOOP))
            return false;
    }
    return true;
}

/* True when a sibling subtree has no branch, loop, exception path or early exit that could skip a
 * later site; charges each visited node. */
static bool ta_ir_scalar_straight(ta_ir_scalar *scalar, uint32_t node)
{
    const ta_ir *ir = scalar->ir;
    for (uint32_t at = node; at != 0; at = ta_ir_scalar_next(ir, node, at)) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        uint8_t kind = ir->nodes[at].kind;
        if (kind == TA_IR_IF || kind == TA_IR_THEN || kind == TA_IR_ELSE || kind == TA_IR_LOOP ||
            kind == TA_IR_TRY_TABLE || kind == TA_IR_BLOCK || kind == TA_IR_BR_TABLE ||
            kind == TA_IR_BR || kind == TA_IR_BR_IF || kind == TA_IR_RETURN || kind == TA_IR_THROW ||
            kind == TA_IR_UNREACHABLE)
            return false;
    }
    return true;
}

/* Prove that `to` follows `from` on every straight-line path with no control transfer between;
 * dominance and the sibling walk share one common-parent computation and charge visited steps. */
static bool ta_ir_scalar_order(ta_ir_scalar *scalar, uint32_t from, uint32_t to)
{
    const ta_ir *ir = scalar->ir;
    uint32_t common = ta_ir_scalar_dominance(scalar, from, to);
    if (common == 0 || common == UINT32_MAX) return false;
    uint32_t start = from, target = to;
    while (ir->nodes[start].parent != common) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        start = ir->nodes[start].parent;
    }
    while (ir->nodes[target].parent != common) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        target = ir->nodes[target].parent;
    }
    for (uint32_t at = ir->nodes[start].next; at != 0 && at != target; at = ir->nodes[at].next) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        if (!ta_ir_scalar_straight(scalar, at)) return false;
    }
    return true;
}

/* Count a pure value tree, or refuse it when it is not pure or too large to copy. */
static bool ta_ir_scalar_pure_count(const ta_ir *ir, uint32_t root, uint32_t *count)
{
    uint32_t total = 0;
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        bool pure = ta_ir_is_const_kind(entry->kind) || entry->kind == TA_IR_LOCAL_GET ||
            ((entry->kind == TA_IR_UNARY || entry->kind == TA_IR_BINARY) && !ta_ir_traps(entry->opcode));
        if (!pure || ++total > TA_IR_SCALAR_PURE_NODES) return false;
        if (entry->first != 0) {
            at = entry->first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    *count = total;
    return true;
}

/* Copy a pure value tree into new nodes; only pure kinds pass ta_ir_scalar_pure_count. */
static uint32_t ta_ir_scalar_copy_pure(ta_ir *ir, uint32_t root)
{
    uint32_t original[TA_IR_SCALAR_PURE_NODES], made[TA_IR_SCALAR_PURE_NODES], count = 0;
    for (uint32_t node = root; node != 0;) {
        const ta_ir_node *entry = &ir->nodes[node];
        if (count == TA_IR_SCALAR_PURE_NODES) return 0;
        original[count++] = node;
        if (entry->first != 0) {
            node = entry->first;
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

/* Queue an array consumer until every alias and push has been discovered and the pushed
 * elements are in source order. Its index is checked against the final element count then. */
static bool ta_ir_scalar_defer(ta_ir_scalar *scalar, uint32_t value)
{
    if (scalar->pending_count == TA_IR_SCALAR_ACCESSES) return false;
    scalar->pending[scalar->pending_count++] = value;
    return true;
}

/* Each use must be a field read, a field write or a store of another private, single-definition
 * alias. Arrays allow unboxed aliases, length and bounded reads, stored appends, discarded
 * native pushes and a call whose receiver is the private array and whose callee is such a read.
 * A missing field or generic property operation could reach an inherited accessor and refuses
 * the whole candidate. With discover set, an array consumer is queued instead of checked so
 * its constant index sees every producer, independent of which alias was walked first. */
static bool ta_ir_scalar_use(ta_ir_scalar *scalar, uint32_t value, bool discover)
{
    const ta_ir *ir = scalar->ir;
    /* Fixed field/alias checks; byte comparisons are charged separately by scalar_field. */
    if (!ta_ir_scalar_spend(scalar->pass, 2 * TA_LITERAL_FIELDS + TA_IR_SCALAR_ALIASES + 8, 1)) return false;
    uint32_t raw = value;
    value = ta_ir_scalar_box(ir, value, scalar->kind == TA_ARRAY ? TA_ARRAY : TA_RECORD);
    uint32_t parent = ir->nodes[value].parent;
    if (parent == 0 || ir->nodes[parent].first != value) return false;
    if (scalar->kind == TA_ARRAY && ir->nodes[parent].kind == TA_IR_LOCAL_SET &&
        ir->nodes[parent].variable == TA_DYNAMIC && ir->nodes[value].next == 0 &&
        ir->nodes[raw].kind == TA_IR_LOCAL_GET) {
        for (ta_ir_deferred *loop = ir->deferred; loop != NULL; loop = loop->next) {
            if (loop->source_store != parent || loop->source_node == 0) continue;
            if (loop->source_node != raw && loop->source_node != value) continue;
            if (scalar->loop_count == TA_LITERAL_FIELDS) return false;
            for (uint32_t at = 0; at < scalar->loop_count; ++at)
                if (scalar->loops[at] == loop) return true;
            scalar->loops[scalar->loop_count++] = loop;
            return true;
        }
    }
    if (ir->nodes[parent].kind == TA_IR_LOCAL_SET && ir->nodes[value].next == 0)
        return (scalar->kind != TA_ARRAY || ir->nodes[parent].variable == TA_ARRAY) && ta_ir_scalar_alias(scalar, parent);
    if (scalar->kind == TA_ARRAY && ir->nodes[parent].kind == TA_IR_LOCAL_TEE && ir->nodes[value].next == 0 &&
        ta_ir_scalar_push_use(scalar, value, parent)) return true;
    if (ir->nodes[parent].kind == TA_IR_LOCAL_TEE && ir->nodes[value].next == 0) {
        if (scalar->kind == TA_ARRAY && discover) return ta_ir_scalar_defer(scalar, raw);
        return ta_ir_scalar_tee_ok(scalar, parent);
    }
    if (scalar->kind == TA_ARRAY) {
        if (discover) return ta_ir_scalar_defer(scalar, raw);
        if (ir->nodes[parent].kind == TA_IR_CALL_INTRINSIC && ir->nodes[parent].index == TA_INTRINSIC_ARRAY_WRITE)
            return ir->nodes[value].kind == TA_IR_LOCAL_GET && scalar->alias_count != 0 &&
                ta_ir_scalar_array_write(scalar, parent);
        return ta_ir_scalar_array_access(scalar, parent);
    }
    if (ir->nodes[parent].kind != TA_IR_CALL_INTRINSIC || ir->nodes[parent].type != TA_DYNAMIC) return false;
    uint32_t intrinsic = ir->nodes[parent].index;
    if (intrinsic != TA_INTRINSIC_SHAPE_WRITE && intrinsic != TA_INTRINSIC_SHAPE_READ &&
        intrinsic != TA_INTRINSIC_VALUE_READ_FIELD && intrinsic != TA_INTRINSIC_OBJECT_READ_FIELD) return false;
    return ta_ir_scalar_access(scalar, parent);
}

/* Validate one queued array consumer once the producer set is complete and ordered. */
static bool ta_ir_scalar_validate_array(ta_ir_scalar *scalar, uint32_t raw)
{
    const ta_ir *ir = scalar->ir;
    uint32_t value = ta_ir_scalar_box(ir, raw, TA_ARRAY);
    uint32_t parent = ir->nodes[value].parent;
    if (parent == 0 || ir->nodes[parent].first != value) return false;
    if (ir->nodes[parent].kind == TA_IR_LOCAL_TEE && ir->nodes[value].next == 0)
        return ta_ir_scalar_tee_ok(scalar, parent);
    if (ir->nodes[parent].kind == TA_IR_CALL_INTRINSIC && ir->nodes[parent].index == TA_INTRINSIC_ARRAY_WRITE)
        return ir->nodes[value].kind == TA_IR_LOCAL_GET && scalar->alias_count != 0 &&
            ta_ir_scalar_array_write(scalar, parent);
    return ta_ir_scalar_array_access(scalar, parent);
}

/* Detaches a validated shape_write's value, clearing its receiver, key and slot operands. The
 * receiver, key and slot are pure constants or the private record reference, so dropping them
 * changes no evaluation order or effect. */
static uint32_t ta_ir_scalar_take_write(ta_ir *ir, uint32_t write)
{
    uint32_t receiver = ir->nodes[write].first;
    uint32_t key = receiver ? ir->nodes[receiver].next : 0;
    uint32_t hint = key ? ir->nodes[key].next : 0;
    uint32_t value = ir->nodes[hint].next;
    ir->nodes[hint].next = 0;
    ir->nodes[value].parent = ir->nodes[value].next = 0;
    ir->nodes[write].first = ir->nodes[write].last = 0;
    if (receiver != 0) ta_ir_clear_dead(ir, receiver, 0);
    return value;
}

/* Detaches an array_write's value, clearing its receiver and key operands. Both are pure
 * constants or the private array reference, so dropping them changes no order or effect. */
static uint32_t ta_ir_scalar_take_array_write(ta_ir *ir, uint32_t write)
{
    uint32_t receiver = ir->nodes[write].first;
    uint32_t key = receiver ? ir->nodes[receiver].next : 0;
    uint32_t value = key ? ir->nodes[key].next : 0;
    ir->nodes[key].next = 0;
    ir->nodes[value].parent = ir->nodes[value].next = 0;
    ir->nodes[write].first = ir->nodes[write].last = 0;
    if (receiver != 0) ta_ir_clear_dead(ir, receiver, 0);
    return value;
}

/* Removes a detached initializer from its old parent's child list, so clearing the discarded
 * literal chain cannot reach a value that now lives in the construction sequence. */
static void ta_ir_scalar_detach(ta_ir *ir, uint32_t child)
{
    uint32_t parent = ir->nodes[child].parent;
    if (parent == 0) return;
    uint32_t previous = 0;
    for (uint32_t at = ir->nodes[parent].first; at != 0 && at != child; at = ir->nodes[at].next)
        previous = at;
    uint32_t next = ir->nodes[child].next;
    if (previous != 0) ir->nodes[previous].next = next;
    else if (ir->nodes[parent].first == child) ir->nodes[parent].first = next;
    if (ir->nodes[parent].last == child) ir->nodes[parent].last = previous;
    if (next != 0) ir->nodes[next].parent = parent;
    ir->nodes[child].parent = ir->nodes[child].next = 0;
}

enum { TA_IR_CANDIDATE = 1, TA_IR_OTHER = 2 };

/* A slot can hold unrelated values in disjoint parts of a function. Propagate the candidate
 * and all other definitions (including entry) separately, stopping at each overwrite. A read
 * reached by both cannot be replaced. Each traversal queues each execution point once. */
static void ta_ir_scalar_reach(ta_ir_flow *flow, uint32_t store, uint32_t bit)
{
    const ta_ir *ir = flow->ir;
    uint32_t local = ir->nodes[store].index, count = 0;
    if (bit == TA_IR_OTHER) {
        flow->work[count++] = 3 * flow->order[0];
        if (flow->target_head != NULL)
            for (uint32_t link = flow->target_head[local]; link != 0; link = flow->target_next[link - 1])
                flow->work[count++] = flow->target_points[link - 1];
    }
    for (uint32_t at = flow->stores[local]; at; at = flow->points[at].next_use)
        if ((at / 3 == store) == (bit == TA_IR_CANDIDATE)) flow->work[count++] = at;
    while (count) {
        uint32_t point = flow->work[--count];
        for (uint32_t edge = flow->points[point].outgoing; edge; edge = flow->edges[edge].outgoing) {
            uint32_t target = flow->edges[edge].target;
            const ta_ir_node *entry = &ir->nodes[target / 3];
            if (target % 3 == 1 && ((entry->index == local &&
                (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE)) ||
                ta_ir_call_multi_writes(ir, entry, local))) continue;
            if (flow->points[target].live & bit) continue;
            flow->points[target].live |= bit;
            flow->work[count++] = target;
        }
    }
}

static bool ta_ir_scalar_uses(ta_ir_scalar *scalar, uint32_t store, bool discover)
{
    ta_ir *ir = scalar->ir;
    uint32_t local = ir->nodes[store].index;
    bool reused = false;
    for (uint32_t at = scalar->root; at; at = ta_ir_scalar_next(ir, scalar->root, at)) {
        if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
        if (at != store && ir->nodes[at].index == local &&
            (ir->nodes[at].kind == TA_IR_LOCAL_SET || ir->nodes[at].kind == TA_IR_LOCAL_TEE ||
             ir->nodes[at].kind == TA_IR_LOCAL_TARGET)) {
            reused = true;
            break;
        }
    }
    if (!reused) {
        for (uint32_t at = scalar->root; at; at = ta_ir_scalar_next(ir, scalar->root, at)) {
            if (!ta_ir_scalar_spend(scalar->pass, 1, 1)) return false;
            if (ir->nodes[at].kind == TA_IR_LOCAL_GET && ir->nodes[at].index == local &&
                (!ta_ir_scalar_dominates(scalar, store, at) || !ta_ir_scalar_use(scalar, at, discover))) return false;
        }
        return true;
    }
    ta_ir_flow flow;
    if (!ta_ir_scalar_spend(scalar->pass, ir->count, 24) || !ta_ir_flow_begin(&flow, ir, scalar->root)) return false;
    bool valid = !flow.unreachable[local];
    ta_ir_scalar_reach(&flow, store, TA_IR_CANDIDATE);
    ta_ir_scalar_reach(&flow, store, TA_IR_OTHER);
    for (uint32_t at = flow.reads[local]; valid && at; at = flow.points[at].next_use)
        if (flow.points[at].live & TA_IR_CANDIDATE)
            valid = flow.points[at].live == TA_IR_CANDIDATE && ta_ir_scalar_dominates(scalar, store, at / 3) &&
                ta_ir_scalar_use(scalar, at / 3, discover);
    ta_ir_flow_end(&flow);
    return valid;
}

static bool ta_ir_scalar_object(ta_ir_scalar *object, ta_ir_scalar_pass *pass, uint32_t literal);

/* Project an array of private records only if every selected row is itself private and all
 * its reads name own data fields. Build a separate plan: an escaping row can still benefit
 * from replacing the array alone. Keep the fields in construction order, including unused
 * fields whose initializers may have effects. */
static void ta_ir_scalar_project(ta_ir_scalar *array)
{
    if (!array->alias_count || !array->element_count || array->element_types[0] != TA_RECORD) return;
    ta_ir_scalar flat = *array, row;
    flat.count = flat.access_count = 0;
    for (uint32_t i = 0; i < array->element_count; ++i) {
        if (array->element_types[i] != TA_RECORD || array->written[i] ||
            !ta_ir_scalar_object(&row, array->pass, array->elements[i]) ||
            (i && row.layout != flat.layout) || row.count > TA_LITERAL_FIELDS - flat.count) return;
        flat.layout = row.layout;
        for (uint32_t field = 0; field < row.count; ++field) {
            flat.values[flat.count] = row.values[field];
            flat.types[flat.count++] = row.types[field];
        }
    }
    for (uint32_t at = 0; at < array->access_count; ++at) {
        const ta_ir_scalar_pair *access = &array->accesses[at];
        if (access->field == UINT32_MAX && access->key == UINT32_MAX) {
            if (!ta_ir_scalar_record(&flat, access->node, UINT32_MAX)) return;
            continue;
        }
        row.alias_count = row.access_count = 0;
        if (access->receiver || !ta_ir_scalar_use(&row, access->node, false)) return;
        for (uint32_t alias = 0; alias < row.alias_count; ++alias) {
            if (flat.alias_count == TA_IR_SCALAR_ALIASES || !ta_ir_scalar_uses(&row, row.stores[alias], false)) return;
            flat.locals[flat.alias_count] = row.locals[alias];
            flat.stores[flat.alias_count++] = row.stores[alias];
        }
        for (uint32_t use = 0; use < row.access_count; ++use) {
            const ta_ir_scalar_pair *read = &row.accesses[use];
            if (read->receiver || row.written[read->field]) return;
            /* The only index update is after the body. Never move the selection across it. */
            if (access->key != UINT32_MAX && (!ta_ir_scalar_spend(array->pass, array->ir->count, 2) ||
                ta_ir_scalar_loop_body(array->ir, access->node) != ta_ir_scalar_loop_body(array->ir, read->node))) return;
            uint32_t offset = access->key == UINT32_MAX ? access->field * row.count : 0;
            ta_ir_scalar_pair *projected = ta_ir_scalar_record(&flat, read->node, offset + read->field);
            if (!projected) return;
            projected->key = access->key;
        }
    }
    *array = flat;
}

static uint32_t ta_ir_scalar_rows(const ta_ir_scalar *scalar)
{
    return scalar->element_count;
}

/* Select the same column across rows. Preflight proved one exact type for every arm. */
static uint32_t ta_ir_scalar_select(ta_ir *ir, const ta_ir_scalar *scalar, const ta_ir_scalar_pair *access)
{
    uint32_t rows = ta_ir_scalar_rows(scalar), stride = scalar->count / rows;
    uint32_t column = access->field, last = (rows - 1) * stride + column;
    uint8_t type = scalar->types[column];
    uint32_t result = ta_ir_local_get(ir, (ta_ir_local_get_fields){
        .local = scalar->temporaries[last], .type = type});
    if (result == 0) return 0;
    for (uint32_t field = rows - 1; field-- > 0;) {
        uint32_t key = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = access->key, .type = TA_NUMBER});
        uint32_t constant = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)field});
        uint32_t test = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_EQ, .type = TA_BOOLEAN,
            .left = key, .right = constant});
        uint32_t arm = ta_ir_local_get(ir, (ta_ir_local_get_fields){
            .local = scalar->temporaries[field * stride + column], .type = type});
        uint32_t consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&arm, 1}});
        uint32_t alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&result, 1}});
        result = ta_ir_if(ir, (ta_ir_if_fields){.type = type, .condition = test,
            .consequent = consequent, .alternative = alternative});
        if (result == 0) return 0;
    }
    return result;
}

/* The shared private-array plan attached to a deferred for-of loop. */
const ta_ir_scalar_plan *ta_ir_scalar_plan_for(const ta_ir_deferred *loop)
{
    return loop != NULL ? (const ta_ir_scalar_plan *)loop->private_plan : NULL;
}

uint32_t ta_ir_scalar_plan_guard(ta_ir *ir)
{
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_PRISTINE,
        .type = TA_BOOLEAN});
}

/* The own layout field a constant member key names, or UINT32_MAX. */
static uint32_t ta_ir_scalar_layout_field(const ta_ir *ir, const ta_image_layout *layout, uint32_t key)
{
    if (ir->program == NULL || layout == NULL || key == 0 || ir->nodes[key].kind != TA_IR_I32_CONST ||
        ir->nodes[key].type != TA_STRING) return UINT32_MAX;
    uint32_t name = (uint32_t)ir->nodes[key].bits;
    ta_bytes data = {ir->program->data.data, ir->program->data.length};
    for (uint32_t field = 0; field < layout->count; ++field) {
        uint32_t reference = layout->names[field];
        if (name == reference) return field;
        ta_bytes left, right;
        if (!ta_literal_utf16_at(data, name, &left) || !ta_literal_utf16_at(data, reference, &right) ||
            left.length != right.length) continue;
        if (ta_equal(left, right)) return field;
    }
    return UINT32_MAX;
}

typedef struct {
    const ta_ir_scalar_plan *plan;
    uint32_t column, key;
} ta_ir_scalar_plan_select_fields;

static uint32_t ta_ir_scalar_plan_select(ta_ir *ir, ta_ir_scalar_plan_select_fields fields)
{
    const ta_ir_scalar_plan *plan = fields.plan;
    uint32_t column = fields.column, key_local = fields.key;
    uint32_t rows = plan->rows, stride = plan->stride;
    if (rows == 0 || rows > TA_IR_SCALAR_SELECTION_ROWS || stride == 0 || column >= stride) return 0;
    uint8_t type = plan->types[column];
    uint32_t result = ta_ir_local_get(ir, (ta_ir_local_get_fields){
        .local = plan->temporaries[(rows - 1) * stride + column], .type = type});
    if (result == 0) return 0;
    for (uint32_t row = rows - 1; row-- > 0;) {
        uint32_t key = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = key_local, .type = TA_NUMBER});
        uint32_t constant = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)row});
        uint32_t test = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_EQ, .type = TA_BOOLEAN,
            .left = key, .right = constant});
        uint32_t arm = ta_ir_local_get(ir, (ta_ir_local_get_fields){
            .local = plan->temporaries[row * stride + column], .type = type});
        uint32_t consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&arm, 1}});
        uint32_t alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&result, 1}});
        result = ta_ir_if(ir, (ta_ir_if_fields){.type = type, .condition = test,
            .consequent = consequent, .alternative = alternative});
        if (result == 0) return 0;
    }
    return result;
}

/* The ordinary array a private projection stands for, for the guarded fallback arm. */
uint32_t ta_ir_scalar_plan_materialize(ta_ir *ir, const ta_ir_scalar_plan *plan, uint32_t site)
{
    if (ir == NULL || plan == NULL || plan->rows == 0 || plan->rows > TA_IR_SCALAR_SELECTION_ROWS ||
        plan->stride == 0 || plan->count != plan->rows * plan->stride) return 0;
    if (!ta_ir_reserve(ir, 16 + plan->rows * (8 + 8 * plan->stride))) return 0;
    uint32_t array = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW,
        .type = TA_ARRAY, .site = site});
    if (array == 0) return 0;
    for (uint32_t row = 0; row < plan->rows; ++row) {
        uint32_t value;
        if (plan->layout != NULL) {
            uint32_t arguments[TA_LITERAL_FIELDS + 1];
            arguments[0] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                .i32 = (int32_t)plan->layout->index, .type = TA_BOOLEAN});
            for (uint32_t c = 0; c < plan->stride; ++c) {
                uint32_t field = row * plan->stride + c;
                arguments[1 + c] = ta_ir_local_get(ir, (ta_ir_local_get_fields){
                    .local = plan->temporaries[field], .type = plan->types[field]});
            }
            uint32_t record = arguments[0] == 0 ? 0 : ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                .intrinsic = TA_ALL_INTRINSICS + plan->stride - 1, .type = TA_RECORD, .site = site,
                .arguments = {arguments, plan->stride + 1}});
            value = record == 0 ? 0 : ta_ir_box(ir, record, site);
        } else {
            value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = plan->temporaries[row],
                .type = plan->types[row]});
            if (value != 0 && plan->types[row] != TA_DYNAMIC) value = ta_ir_box(ir, value, site);
        }
        uint32_t arguments[2] = {array, value};
        array = value == 0 ? 0 : ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_ARRAY, .site = site, .arguments = {arguments, 2}});
        if (array == 0) return 0;
    }
    return array;
}

/* Scan (or with apply, rewrite) the loop's binding statements and body: scalar elements read
 * the loop value through the plan; record elements replace field reads on the binding aliases
 * with column selections and give the now-unused binding row a non-nullish dummy value. */
typedef struct {
    ta_ir *ir;
    const ta_ir_deferred *loop;
    const ta_ir_scalar_plan *plan;
    bool apply;
} ta_ir_scalar_plan_scan_fields;

static bool ta_ir_scalar_plan_scan(ta_ir_scalar_plan_scan_fields fields)
{
    ta_ir *ir = fields.ir;
    const ta_ir_deferred *loop = fields.loop;
    const ta_ir_scalar_plan *plan = fields.plan;
    bool apply = fields.apply;
    enum { TA_IR_PLAN_SELECT = 0, TA_IR_PLAN_DUMMY = 1 };
    uint32_t nodes[64], columns[64], count = 0;
    uint8_t kinds[64];
    uint32_t aliases[TA_IR_SCALAR_ALIASES], alias_count = 0;
    uint32_t stmts[TA_LITERAL_FIELDS], stmt_count = 0;
    if (loop == 0 || plan == 0 || plan->rows == 0 || plan->rows > TA_IR_SCALAR_SELECTION_ROWS ||
        plan->stride == 0 || plan->count != plan->rows * plan->stride) return false;
    for (uint32_t at = loop->binding; at != 0; at = ir->nodes[at].next) {
        if (stmt_count == TA_LITERAL_FIELDS) return false;
        stmts[stmt_count++] = at;
    }
    if (plan->layout != NULL) {
        /* Binding locals assigned from the loop value; chained assignments follow. */
        bool grew = true;
        while (grew) {
            grew = false;
            for (uint32_t s = 0; s < stmt_count; ++s)
                for (uint32_t node = stmts[s]; node != 0; node = ta_ir_scalar_next(ir, stmts[s], node)) {
                    const ta_ir_node *entry = &ir->nodes[node];
                    if (entry->kind != TA_IR_LOCAL_SET && entry->kind != TA_IR_LOCAL_TEE) continue;
                    uint32_t value = entry->first;
                    if (value == 0 || ir->nodes[value].kind != TA_IR_LOCAL_GET) continue;
                    uint32_t source = ir->nodes[value].index;
                    bool from_loop = source == loop->value;
                    for (uint32_t alias = 0; alias < alias_count && !from_loop; ++alias)
                        from_loop = aliases[alias] == source;
                    if (!from_loop) continue;
                    bool known = false;
                    for (uint32_t alias = 0; alias < alias_count && !known; ++alias)
                        known = aliases[alias] == entry->index;
                    if (known) continue;
                    if (alias_count == TA_IR_SCALAR_ALIASES) return false;
                    aliases[alias_count++] = entry->index;
                    grew = true;
                }
        }
    }
    for (uint32_t pass = 0; pass < 2; ++pass) {
        uint32_t body = pass == 0 ? 0 : loop->body;
        uint32_t groups = pass == 0 ? stmt_count : (body != 0 ? 1 : 0);
        for (uint32_t group = 0; group < groups; ++group) {
            uint32_t root = pass == 0 ? stmts[group] : body;
            for (uint32_t node = root; node != 0; node = ta_ir_scalar_next(ir, root, node)) {
                const ta_ir_node *entry = &ir->nodes[node];
                if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE ||
                    entry->kind == TA_IR_LOCAL_TARGET) {
                    if (entry->index == loop->value) return false;
                    if (entry->kind == TA_IR_LOCAL_TARGET)
                        for (uint32_t a = 0; a < alias_count; ++a)
                            if (aliases[a] == entry->index) return false;
                } else if (entry->kind == TA_IR_LOCAL_GET && entry->index == loop->value) {
                    uint32_t parent = entry->parent;
                    bool field_receiver = parent != 0 && ir->nodes[parent].kind == TA_IR_CALL_INTRINSIC &&
                        ir->nodes[parent].first == node && plan->layout != NULL &&
                        (ir->nodes[parent].index == TA_INTRINSIC_SHAPE_READ ||
                         ir->nodes[parent].index == TA_INTRINSIC_VALUE_READ_FIELD ||
                         ir->nodes[parent].index == TA_INTRINSIC_PROPERTY_READ);
                    if (plan->layout == NULL) {
                        if (count == 64) return false;
                        nodes[count] = node; columns[count] = 0; kinds[count++] = TA_IR_PLAN_SELECT;
                    } else if (field_receiver) {
                        continue;
                    } else {
                        bool assignment = parent != 0 &&
                            (ir->nodes[parent].kind == TA_IR_LOCAL_SET || ir->nodes[parent].kind == TA_IR_LOCAL_TEE) &&
                            ir->nodes[parent].first == node;
                        bool alias = false;
                        if (assignment)
                            for (uint32_t a = 0; a < alias_count && !alias; ++a)
                                alias = aliases[a] == ir->nodes[parent].index;
                        if (!alias) return false;
                        if (count == 64) return false;
                        nodes[count] = node; columns[count] = 0; kinds[count++] = TA_IR_PLAN_DUMMY;
                    }
                } else if (plan->layout != NULL && entry->kind == TA_IR_CALL_INTRINSIC &&
                    entry->type == TA_DYNAMIC && (entry->index == TA_INTRINSIC_SHAPE_READ ||
                    entry->index == TA_INTRINSIC_VALUE_READ_FIELD || entry->index == TA_INTRINSIC_PROPERTY_READ)) {
                    uint32_t receiver = entry->first;
                    if (receiver == 0 || ir->nodes[receiver].kind != TA_IR_LOCAL_GET) continue;
                    uint32_t source = ir->nodes[receiver].index;
                    bool alias = source == loop->value;
                    for (uint32_t a = 0; a < alias_count && !alias; ++a) alias = aliases[a] == source;
                    if (!alias) continue;
                    uint32_t key = ir->nodes[receiver].next;
                    if (key == 0) return false;
                    uint32_t operands = entry->index == TA_INTRINSIC_SHAPE_READ ? 3 : 2;
                    uint32_t last = receiver;
                    for (uint32_t c = 1; c < operands; ++c) {
                        last = ir->nodes[last].next;
                        if (last == 0) return false;
                    }
                    if (ir->nodes[last].next != 0) return false;
                    uint32_t column = ta_ir_scalar_layout_field(ir, plan->layout, key);
                    if (column == UINT32_MAX || column >= plan->stride) return false;
                    if (count == 64) return false;
                    nodes[count] = node; columns[count] = column; kinds[count++] = TA_IR_PLAN_SELECT;
                }
            }
        }
    }
    /* The loop's binding statements and body must not use the row aliases in other ways. */
    if (plan->layout != NULL) {
        for (uint32_t pass = 0; pass < 2; ++pass) {
            uint32_t body = pass == 0 ? 0 : loop->body;
            uint32_t groups = pass == 0 ? stmt_count : (body != 0 ? 1 : 0);
            for (uint32_t group = 0; group < groups; ++group) {
                uint32_t root = pass == 0 ? stmts[group] : body;
                for (uint32_t node = root; node != 0; node = ta_ir_scalar_next(ir, root, node)) {
                    const ta_ir_node *entry = &ir->nodes[node];
                    if (entry->kind != TA_IR_LOCAL_GET) continue;
                    bool alias = false;
                    for (uint32_t a = 0; a < alias_count && !alias; ++a) alias = aliases[a] == entry->index;
                    if (!alias) continue;
                    uint32_t parent = entry->parent;
                    bool receiver = parent != 0 && ir->nodes[parent].kind == TA_IR_CALL_INTRINSIC &&
                        ir->nodes[parent].first == node &&
                        (ir->nodes[parent].index == TA_INTRINSIC_SHAPE_READ ||
                         ir->nodes[parent].index == TA_INTRINSIC_VALUE_READ_FIELD ||
                         ir->nodes[parent].index == TA_INTRINSIC_PROPERTY_READ);
                    bool nullish = parent != 0 && ir->nodes[parent].kind == TA_IR_BINARY &&
                        (ir->nodes[parent].opcode == TA_IR_OP_I64_EQ || ir->nodes[parent].opcode == TA_IR_OP_I64_NE) &&
                        ((ir->nodes[parent].first == node && ir->nodes[node].next != 0 &&
                          ir->nodes[ir->nodes[node].next].kind == TA_IR_I64_CONST) ||
                         (ir->nodes[parent].first != node && ir->nodes[ir->nodes[parent].first].next == node &&
                          ir->nodes[ir->nodes[parent].first].kind == TA_IR_I64_CONST));
                    if (!receiver && !nullish) return false;
                }
            }
        }
    }
    if (!apply) return true;
    if (!ta_ir_reserve(ir, 16 + count * (2 + 7 * (plan->rows > 0 ? plan->rows - 1 : 0)))) return false;
    for (uint32_t at = 0; at < count; ++at) {
        uint32_t replacement;
        if (kinds[at] == TA_IR_PLAN_SELECT) {
            replacement = ta_ir_scalar_plan_select(ir, (ta_ir_scalar_plan_select_fields){plan, columns[at], loop->index});
        } else {
            uint32_t zero = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0});
            replacement = zero == 0 ? 0 : ta_ir_box(ir, zero, plan->site);
        }
        if (replacement == 0) return false;
        ta_ir_replace_link(ir, nodes[at], replacement);
    }
    return !ir->failed;
}

bool ta_ir_scalar_plan_project(ta_ir *ir, const ta_ir_deferred *loop, const ta_ir_scalar_plan *plan)
{
    return ta_ir_scalar_plan_scan((ta_ir_scalar_plan_scan_fields){ir, loop, plan, true});
}

/* No call, store to memory, property operation or branch in a statement between the guard and
 * the loop can change the realm's hooks the fast bounded iteration assumes are still pristine. */
static bool ta_ir_scalar_pure_statement(const ta_ir *ir, uint32_t root)
{
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *entry = &ir->nodes[at];
        switch (entry->kind) {
        case TA_IR_SEQUENCE: case TA_IR_BLOCK: case TA_IR_LOCAL_GET: case TA_IR_LOCAL_SET:
        case TA_IR_LOCAL_TEE: case TA_IR_DROP: case TA_IR_I32_CONST: case TA_IR_I64_CONST:
        case TA_IR_F64_CONST: case TA_IR_UNARY: case TA_IR_BINARY:
            break;
        default:
            return false;
        }
        if (entry->first != 0) {
            at = entry->first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    return true;
}

/* A shared-guard push keeps its array_pristine result from construction to every for-of consumer.
 * No user statement between them may change Array.prototype's iterator hooks, and a loop that
 * can run again would reuse a guard from another iteration. */
static bool ta_ir_scalar_push_loops_fresh(ta_ir_scalar *scalar)
{
    const ta_ir *ir = scalar->ir;
    if (scalar->kind != TA_ARRAY || scalar->push_count == 0 || scalar->loop_count == 0) return true;
    if (!ta_ir_scalar_spend(scalar->pass, ir->count, 4)) return false;
    uint32_t first = ta_ir_scalar_unit(ir, scalar->pushes[scalar->push_count - 1].call);
    if (first == 0) return false;
    uint32_t parent = ir->nodes[first].parent;
    if (parent == 0) return false;
    for (uint32_t l = 0; l < scalar->loop_count; ++l) {
        ta_ir_deferred *loop = scalar->loops[l];
        if (loop->loop == 0 || loop->loop >= ir->count) return false;
        for (uint32_t at = ir->nodes[loop->loop].parent; at != 0; at = ir->nodes[at].parent)
            if (ir->nodes[at].kind == TA_IR_LOOP) return false;
        uint32_t unit = loop->loop;
        while (unit != 0 && ir->nodes[unit].parent != parent) unit = ir->nodes[unit].parent;
        if (unit == 0) return false;
        uint32_t at = ir->nodes[first].next;
        while (at != 0 && at != unit) {
            if (!ta_ir_scalar_pure_statement(ir, at)) return false;
            at = ir->nodes[at].next;
        }
        if (at != unit) return false;
    }
    return true;
}

/* A statement unit that only stores a known private-array alias. Its alias is already assigned
 * by the fallback arm before the replayed pushes and finish removes the store, so crossing it
 * moves no user effect. */
static bool ta_ir_scalar_alias_unit(const ta_ir_scalar *scalar, uint32_t unit)
{
    for (uint32_t at = 1; at < scalar->alias_count; ++at)
        if (ta_ir_scalar_unit(scalar->ir, scalar->stores[at]) == unit) return true;
    return false;
}

/* Pushes are discovered while walking each alias's uses, which can differ from source order
 * when several aliases push. Sort the push statement units into source order and move their
 * element payloads with them before any consumer index is checked or records project. Only a
 * pure known alias store may sit between consecutive pushes; any other statement declines. */
static bool ta_ir_scalar_push_order(ta_ir_scalar *scalar)
{
    const ta_ir *ir = scalar->ir;
    if (scalar->push_count == 0) return true;
    if (!ta_ir_scalar_spend(scalar->pass, ir->count, 1)) return false;
    uint32_t units[TA_LITERAL_FIELDS], parent = 0;
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        uint32_t call = scalar->pushes[at].call;
        uint32_t drop = ir->nodes[call].parent;
        if (drop == 0 || drop >= ir->count || ir->nodes[drop].kind != TA_IR_DROP) return false;
        units[at] = ta_ir_scalar_unit(ir, call);
        if (units[at] == 0) return false;
        uint32_t up = ir->nodes[units[at]].parent;
        if (up == 0 || (at && up != parent)) return false;
        parent = up;
    }
    uint32_t positions[TA_LITERAL_FIELDS], order[TA_LITERAL_FIELDS];
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        uint32_t position = 0;
        for (uint32_t child = ir->nodes[parent].first; child != 0 && child != units[at];
             child = ir->nodes[child].next)
            ++position;
        positions[at] = position;
        order[at] = at;
    }
    for (uint32_t at = 1; at < scalar->push_count; ++at)
        for (uint32_t at2 = at; at2 > 0 && positions[order[at2 - 1]] > positions[order[at2]]; --at2) {
            uint32_t swap = order[at2 - 1];
            order[at2 - 1] = order[at2];
            order[at2] = swap;
        }
    for (uint32_t at = 0; at + 1 < scalar->push_count; ++at) {
        uint32_t next = units[order[at + 1]], between = ir->nodes[units[order[at]]].next;
        for (; between != 0 && between != next; between = ir->nodes[between].next)
            if (!ta_ir_scalar_alias_unit(scalar, between) || !ta_ir_scalar_pure_statement(ir, between)) return false;
        if (between != next) return false;
    }
    uint32_t reordered = 0;
    for (uint32_t at = 0; at < scalar->push_count; ++at)
        if (order[at] != at) reordered = 1;
    if (!reordered) return true;
    /* Before record projection every value and type belongs to one element. */
    uint32_t values[TA_LITERAL_FIELDS], elements[TA_LITERAL_FIELDS];
    uint8_t types[TA_LITERAL_FIELDS], element_types[TA_LITERAL_FIELDS], element_kind[TA_LITERAL_FIELDS];
    ta_ir_scalar_push sorted[TA_LITERAL_FIELDS];
    uint32_t next = scalar->push_start;
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        ta_ir_scalar_push push = scalar->pushes[order[at]];
        uint32_t old = push.first;
        push.first = next;
        sorted[at] = push;
        for (uint32_t e = 0; e < push.count; ++e) {
            uint32_t element = next + e;
            elements[element] = scalar->elements[old + e];
            element_types[element] = scalar->element_types[old + e];
            element_kind[element] = scalar->element_kind[old + e];
            values[element] = scalar->values[old + e];
            types[element] = scalar->types[old + e];
        }
        next += push.count;
    }
    if (next != scalar->element_count) return false;
    for (uint32_t element = scalar->push_start; element < scalar->element_count; ++element) {
        scalar->elements[element] = elements[element];
        scalar->element_types[element] = element_types[element];
        scalar->element_kind[element] = element_kind[element];
        scalar->values[element] = values[element];
        scalar->types[element] = types[element];
    }
    for (uint32_t at = 0; at < scalar->push_count; ++at) scalar->pushes[at] = sorted[at];
    return true;
}

/* Validate the guarded push construction before any mutation: its statements are straight-line
 * once-only siblings in source order (only pure known alias stores may sit between pushes), no
 * stored append follows a push, and every pushed field's value is a small pure tree that the
 * fallback arm can evaluate again in its original order. */
static bool ta_ir_scalar_push_plan(ta_ir_scalar *scalar)
{
    const ta_ir *ir = scalar->ir;
    if (scalar->push_count == 0) return true;
    if (scalar->alias_count == 0) return false;
    uint32_t construction = ta_ir_scalar_unit(ir, scalar->stores[0]);
    if (construction == 0) return false;
    if (!ta_ir_scalar_once(ir, scalar->root, scalar->stores[0])) return false;
    if (!ta_ir_scalar_once(ir, scalar->root, scalar->literal)) return false;
    /* Projection appends row aliases inside the loop after the array aliases; only the array
     * aliases themselves must be once-only stores ordered after the construction. */
    for (uint32_t at = 1; at < scalar->array_alias_count; ++at) {
        uint32_t store = scalar->stores[at];
        if (!ta_ir_scalar_once(ir, scalar->root, store)) return false;
        if (!ta_ir_scalar_order(scalar, construction, store)) return false;
    }
    uint32_t stride = scalar->layout ? scalar->layout->count : 1;
    if (stride == 0 || scalar->count != scalar->element_count * stride) return false;
    for (uint32_t e = 0; e < scalar->element_count; ++e) {
        if (scalar->element_types[e] == TA_RECORD) {
            if (scalar->layout == NULL) return false;
        } else if (scalar->layout != NULL) return false;
    }
    /* A patched push may change length, contents or kinds. Every read keeps its original array
     * operation in the false arm and reads the real array there; only the fast arm uses temps. */
    for (uint32_t at = 0; at < scalar->access_count; ++at) {
        const ta_ir_scalar_pair *access = &scalar->accesses[at];
        if (access->receiver != 0 || (access->field != UINT32_MAX && access->field >= scalar->count)) return false;
        uint32_t node = access->node;
        if (ir->nodes[node].kind == TA_IR_CALL_INTRINSIC &&
            (ir->nodes[node].index == TA_INTRINSIC_ARRAY_WRITE ||
             ir->nodes[node].index == TA_INTRINSIC_SHAPE_WRITE)) return false;
    }
    uint32_t units[TA_LITERAL_FIELDS];
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        units[at] = ta_ir_scalar_unit(ir, scalar->pushes[at].call);
        if (units[at] == 0) return false;
        if (!ta_ir_scalar_once(ir, scalar->root, units[at])) return false;
        if (!ta_ir_scalar_order(scalar, construction, units[at])) return false;
    }
    uint32_t last_push = units[scalar->push_count - 1];
    for (uint32_t at = 0; at < scalar->access_count; ++at) {
        uint32_t node = scalar->accesses[at].node;
        if (!ta_ir_scalar_read_site(ir, scalar->root, node)) return false;
        if (!ta_ir_scalar_order(scalar, last_push, node)) return false;
    }
    uint32_t copy_nodes = 0;
    for (uint32_t field = scalar->push_start * stride; field < scalar->count; ++field) {
        uint32_t count = 0;
        if (!ta_ir_scalar_pure_count(ir, scalar->values[field], &count)) return false;
        copy_nodes += count;
    }
    scalar->push_copy_nodes = copy_nodes;
    return true;
}

/* Rebuild a private record from the scalar fields starting at first. */
static uint32_t ta_ir_scalar_record_value(ta_ir *ir, const ta_ir_scalar *scalar, uint32_t first)
{
    if (scalar->layout == NULL || scalar->layout->count > TA_LITERAL_FIELDS) return 0;
    uint32_t site = ir->nodes[scalar->literal].site;
    uint32_t stride = scalar->layout->count, arguments[TA_LITERAL_FIELDS + 1];
    arguments[0] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)scalar->layout->index, .type = TA_BOOLEAN});
    if (arguments[0] == 0) return 0;
    for (uint32_t c = 0; c < stride; ++c) {
        uint32_t field = first + c;
        arguments[1 + c] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = scalar->temporaries[field],
            .type = scalar->types[field]});
        if (arguments[1 + c] == 0) return 0;
    }
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_ALL_INTRINSICS + stride - 1,
        .type = TA_RECORD, .site = site, .arguments = {arguments, stride + 1}});
}

/* Commit a push construction as a guarded fast arm of element temporary stores and a fallback
 * arm that rebuilds the ordinary array and replays the original calls in source order. */
static bool ta_ir_scalar_push_commit(ta_ir_scalar *scalar, uint32_t *root, uint32_t base)
{
    ta_ir *ir = scalar->ir;
    if (scalar->push_count == 0) return true;
    if (scalar->guard_local == UINT32_MAX) return false;
    uint32_t site = ir->nodes[scalar->literal].site;
    uint32_t stride = scalar->layout ? scalar->layout->count : 1;
    uint32_t first_field = scalar->push_start * stride;
    uint32_t copies[TA_LITERAL_FIELDS] = {0}, units[TA_LITERAL_FIELDS] = {0};
    for (uint32_t field = first_field; field < scalar->count; ++field) {
        copies[field] = ta_ir_scalar_copy_pure(ir, scalar->values[field]);
        if (copies[field] == 0) return false;
    }
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        units[at] = ta_ir_scalar_unit(ir, scalar->pushes[at].call);
        if (units[at] == 0) return false;
    }
    /* Detach the original push arguments and calls before moving any payload out of them. */
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        const ta_ir_scalar_push *push = &scalar->pushes[at];
        uint32_t call = push->call, drop = ir->nodes[call].parent;
        if (drop == 0 || drop >= ir->count || ir->nodes[drop].kind != TA_IR_DROP ||
            ir->nodes[drop].first != call || ir->nodes[call].next != 0) return false;
        uint32_t receiver = ir->nodes[call].first;
        uint32_t method = receiver ? ir->nodes[receiver].next : 0;
        if (receiver == 0 || method == 0) return false;
        uint32_t arg = ir->nodes[method].next;
        ir->nodes[method].next = 0;
        ir->nodes[call].last = method;
        for (uint32_t k = 0; k < push->count; ++k) {
            if (arg == 0 || arg != scalar->push_originals[push->arg_offset + k]) return false;
            uint32_t next = ir->nodes[arg].next;
            ir->nodes[arg].parent = ir->nodes[arg].next = 0;
            arg = next;
        }
        if (arg != 0) return false;
        ir->nodes[drop].first = ir->nodes[drop].last = 0;
        ir->nodes[call].parent = ir->nodes[call].next = 0;
    }
    uint32_t fast = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    uint32_t slow = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (fast == 0 || slow == 0) return false;
    /* Fast arm: each pushed field's payload becomes its element temporary. */
    for (uint32_t field = first_field; field < scalar->count; ++field) {
        if (scalar->temporaries[field] < base) continue;
        uint32_t payload = scalar->values[field];
        ta_ir_node *initial = &ir->nodes[payload];
        if (scalar->types[field] == TA_NUMBER && initial->kind == TA_IR_I64_CONST) {
            initial->kind = TA_IR_F64_CONST;
            initial->type = TA_NUMBER;
        }
        ta_ir_scalar_detach(ir, payload);
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = scalar->temporaries[field],
            .variable = scalar->types[field], .site = site});
        if (store == 0) return false;
        ta_ir_attach(ir, store, payload);
        ta_ir_attach(ir, fast, store);
    }
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        const ta_ir_scalar_push *push = &scalar->pushes[at];
        for (uint32_t k = 0; k < push->count; ++k) {
            uint32_t original = scalar->push_originals[push->arg_offset + k];
            if (scalar->layout != NULL) ta_ir_clear_dead(ir, original, 0);
            else if (original != scalar->push_args[push->arg_offset + k]) ta_ir_clear_dead(ir, original, 0);
        }
    }
    /* Slow arm: rebuild the ordinary array from the elements built before the first push, set
     * the aliases, then evaluate each push argument and call through the original node. */
    uint32_t home = scalar->locals[0];
    uint32_t alloc = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW,
        .type = TA_ARRAY, .site = site});
    uint32_t set_home = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = home, .variable = TA_ARRAY,
        .site = site, .value = alloc});
    if (alloc == 0 || set_home == 0) return false;
    ta_ir_attach(ir, slow, set_home);
    for (uint32_t e = 0; e < scalar->push_start; ++e) {
        uint32_t array = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = home, .type = TA_ARRAY});
        uint32_t value;
        if (scalar->layout != NULL) {
            uint32_t record = ta_ir_scalar_record_value(ir, scalar, e * stride);
            value = record == 0 ? 0 : ta_ir_box(ir, record, site);
        } else {
            uint8_t type = scalar->types[e];
            value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = scalar->temporaries[e], .type = type});
            if (value != 0 && type != TA_DYNAMIC) value = ta_ir_box(ir, value, site);
        }
        uint32_t arguments[2] = {array, value};
        uint32_t append = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND,
            .type = TA_ARRAY, .site = site, .arguments = {arguments, 2}});
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = home, .variable = TA_ARRAY,
            .site = site, .value = append});
        if (array == 0 || value == 0 || append == 0 || store == 0) return false;
        ta_ir_attach(ir, slow, store);
    }
    for (uint32_t alias = 1; alias < scalar->array_alias_count; ++alias) {
        uint32_t get = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = home, .type = TA_ARRAY});
        uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = scalar->locals[alias],
            .variable = TA_ARRAY, .site = site, .value = get});
        if (get == 0 || set == 0) return false;
        ta_ir_attach(ir, slow, set);
    }
    for (uint32_t at = 0; at < scalar->push_count; ++at) {
        const ta_ir_scalar_push *push = &scalar->pushes[at];
        uint32_t call = push->call, receiver = ir->nodes[call].first;
        uint32_t method = receiver ? ir->nodes[receiver].next : 0;
        uint32_t previous = method;
        for (uint32_t k = 0; k < push->count; ++k) {
            uint32_t element = push->first + k, node;
            if (scalar->layout != NULL) {
                uint32_t arguments[TA_LITERAL_FIELDS + 1];
                arguments[0] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)scalar->layout->index,
                    .type = TA_BOOLEAN});
                for (uint32_t c = 0; c < stride; ++c) {
                    uint32_t field = element * stride + c;
                    arguments[1 + c] = copies[field];
                }
                node = arguments[0] == 0 ? 0 : ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = TA_ALL_INTRINSICS + stride - 1, .type = TA_RECORD, .site = site,
                    .arguments = {arguments, stride + 1}});
            } else {
                node = copies[element];
            }
            if (node == 0) return false;
            ir->nodes[node].parent = call;
            ir->nodes[node].next = 0;
            ir->nodes[previous].next = node;
            previous = node;
        }
        ir->nodes[call].last = previous;
        uint32_t drop = ta_ir_drop(ir, (ta_ir_drop_fields){.value = call});
        if (drop == 0) return false;
        ta_ir_attach(ir, slow, drop);
        uint32_t replacement;
        if (at == 0) {
            uint32_t guard = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_ARRAY_PRISTINE, .type = TA_BOOLEAN, .site = site});
            uint32_t set_guard = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = scalar->guard_local,
                .variable = TA_BOOLEAN, .site = site, .value = guard});
            uint32_t condition = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = scalar->guard_local,
                .type = TA_BOOLEAN});
            uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){.body = {&fast, 1}});
            uint32_t otherwise = ta_ir_else(ir, (ta_ir_else_fields){.body = {&slow, 1}});
            uint32_t choose = guard == 0 || set_guard == 0 || condition == 0 || then == 0 || otherwise == 0 ? 0 :
                ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = condition,
                    .consequent = then, .alternative = otherwise});
            uint32_t body[] = {set_guard, choose};
            replacement = choose == 0 ? 0 :
                ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {body, 2}});
        } else {
            replacement = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        }
        if (replacement == 0) return false;
        uint32_t unit = units[at];
        if (ir->nodes[unit].parent == 0) {
            if (*root != unit) return false;
            *root = replacement;
            ta_ir_clear_dead(ir, unit, 0);
        } else {
            ta_ir_replace_link(ir, unit, replacement);
        }
    }
    return !ir->failed;
}

typedef struct {
    ta_ir *ir;
    uint32_t *root;
    uint32_t node, fast, guard_local;
} ta_ir_scalar_guard_value_fields;

/* Wrap an array access so the fast arm reads a scalar temporary and the false arm keeps the
 * original array operation, using the one boolean guard already stored by the construction. */
static uint32_t ta_ir_scalar_guard_value(ta_ir_scalar_guard_value_fields fields)
{
    ta_ir *ir = fields.ir;
    uint32_t node = fields.node, fast = fields.fast;
    if (ir == NULL || node == 0 || node >= ir->count || fast == 0 || fields.guard_local == UINT32_MAX) return 0;
    uint32_t parent = ir->nodes[node].parent, next = ir->nodes[node].next;
    if (parent == 0 && (fields.root == NULL || *fields.root != node)) return 0;
    uint8_t type = ir->nodes[node].type;
    if (ir->nodes[fast].type != type) {
        if (type != TA_DYNAMIC) return 0;
        fast = ta_ir_box(ir, fast, ir->nodes[node].site);
        if (fast == 0) return 0;
    }
    uint32_t condition = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = fields.guard_local,
        .type = TA_BOOLEAN});
    if (condition == 0) return 0;
    uint32_t consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&fast, 1}});
    uint32_t alternative = ta_ir_else(ir, (ta_ir_else_fields){0});
    if (consequent == 0 || alternative == 0) return 0;
    uint32_t choose = ta_ir_if(ir, (ta_ir_if_fields){.type = type, .site = ir->nodes[node].site,
        .condition = condition, .consequent = consequent});
    if (choose == 0) return 0;
    ta_ir_relink(ir, node, choose);
    ir->nodes[choose].parent = parent;
    ir->nodes[choose].next = next;
    ir->nodes[node].parent = ir->nodes[node].next = 0;
    ta_ir_attach(ir, alternative, node);
    ta_ir_attach(ir, choose, alternative);
    if (parent == 0) *fields.root = choose;
    return ir->failed ? 0 : choose;
}

/* Proves every use of a literal's aliases and commits the shared replacement. The caller has
 * already validated the literal and its initializers. */
static bool ta_ir_scalar_finish(ta_ir_scalar *scalar, uint32_t literal)
{
    ta_ir *ir = scalar->ir;
    ta_ir_scalar_pass *pass = scalar->pass;
    uint32_t *root = pass->root;
    /* Discover aliases to a fixed point before rewriting anything. Every get, including a get
     * before its definition or inside an initializer, is checked against its own definition. */
    uint32_t checked = 0;
    if (scalar->kind == TA_ARRAY) {
        /* Discover every alias and push first, order the producers, then check the consumers
         * against the complete element set, so a read of a later pushed index does not depend
         * on which alias was walked first. */
        while (checked < scalar->alias_count)
            if (!ta_ir_scalar_uses(scalar, scalar->stores[checked++], true)) return false;
        if (!ta_ir_scalar_push_order(scalar)) return false;
        for (uint32_t at = 0; at < scalar->pending_count; ++at)
            if (!ta_ir_scalar_validate_array(scalar, scalar->pending[at])) return false;
    } else {
        while (checked < scalar->alias_count)
            if (!ta_ir_scalar_uses(scalar, scalar->stores[checked++], false)) return false;
    }
    if (scalar->kind == TA_ARRAY) {
        bool indexed = false;
        for (uint32_t at = 0; at < scalar->access_count && !indexed; ++at)
            indexed = scalar->accesses[at].key != UINT32_MAX;
        if (indexed) {
            if (!ta_ir_scalar_spend(scalar->pass, ir->count, 24)) return false;
            ta_ir_flow flow;
            if (!ta_ir_flow_begin(&flow, ir, scalar->root)) return false;
            bool valid = ta_ir_scalar_array_bounds(scalar, &flow);
            ta_ir_flow_end(&flow);
            if (!valid) return false;
        }
        /* Alias discovery is complete here. Record projection may append row aliases, and its
         * early refusals leave every alias an array alias, so set the boundary before it runs. */
        scalar->array_alias_count = scalar->alias_count;
        ta_ir_scalar_project(scalar);
        if (!ta_ir_scalar_push_plan(scalar) || !ta_ir_scalar_push_loops_fresh(scalar)) return false;
        /* A literal array has one rebuilt fallback per loop source and no other consumer. With
         * more than one loop, a direct access or a loop that can run again, the fallback array
         * would be rebuilt or replaced where the original kept one identity and its mutations. */
        if (scalar->kind == TA_ARRAY && scalar->loop_count != 0 && scalar->push_count == 0) {
            if (scalar->loop_count != 1 || scalar->access_count != 0) return false;
            uint32_t loop = scalar->loops[0]->loop;
            if (loop == 0 || loop >= ir->count || ir->nodes[loop].kind != TA_IR_LOOP) return false;
            for (uint32_t at = ir->nodes[loop].parent; at != 0; at = ir->nodes[at].parent)
                if (ir->nodes[at].kind == TA_IR_LOOP) return false;
        }
        /* The field's type is final now; unwrap each write's scalar value once, before any
         * mutation, so the commit cannot fail halfway through. */
        for (uint32_t at = 0; at < scalar->access_count; ++at) {
            ta_ir_scalar_pair *access = &scalar->accesses[at];
            uint32_t node = access->node;
            if (ir->nodes[node].kind != TA_IR_CALL_INTRINSIC || ir->nodes[node].index != TA_INTRINSIC_ARRAY_WRITE) continue;
            uint32_t receiver = ir->nodes[node].first, key = receiver ? ir->nodes[receiver].next : 0;
            uint32_t value = key ? ir->nodes[key].next : 0;
            access->payload = value;
            if (value == 0 || scalar->types[access->field] == TA_DYNAMIC) continue;
            uint32_t payload = value;
            if (ta_ir_scalar_value(ir, value, &payload) != scalar->types[access->field] || payload == 0) return false;
            access->payload = payload;
        }
        if (scalar->loop_count != 0) {
            uint32_t rows = scalar->element_count, stride = scalar->layout ? scalar->layout->count : 1;
            if (rows == 0 || rows > TA_IR_SCALAR_SELECTION_ROWS) return false;
            for (uint32_t c = 0; c < stride; ++c) {
                uint8_t type = scalar->types[c];
                if (type == TA_VOID || type == TA_IR_NEVER) return false;
                for (uint32_t r = 1; r < rows; ++r)
                    if (scalar->types[r * stride + c] != type) return false;
            }
            ta_ir_scalar_plan check = {.count = scalar->count, .rows = rows, .stride = stride,
                .layout = scalar->layout, .site = ir->nodes[literal].site};
            for (uint32_t i = 0; i < scalar->count; ++i) check.types[i] = scalar->types[i];
            for (uint32_t l = 0; l < scalar->loop_count; ++l)
                if (!ta_ir_scalar_plan_scan((ta_ir_scalar_plan_scan_fields){ir, scalar->loops[l], &check, false}))
                    return false;
        }
    }
    for (uint32_t at = 0; at < scalar->access_count; ++at) {
        const ta_ir_scalar_pair *access = &scalar->accesses[at];
        if (!access->receiver) continue;
        if (access->field >= scalar->count) return false;
        uint32_t definition = ta_ir_constant_definition(ir, scalar->values[access->field]);
        if (scalar->written[access->field] || definition == UINT32_MAX ||
            !ta_call_receiver_independent(ir->program, definition)) return false;
    }
    uint32_t consumer_field = UINT32_MAX, consumer_call = 0, consumer_access = UINT32_MAX;
    uint32_t consumer_store = 0;
    bool direct_loop = false;
    if (scalar->kind == TA_ARRAY && scalar->alias_count == 0 && scalar->loop_count != 0 &&
        scalar->consumer != 0 && ir->nodes[scalar->consumer].kind == TA_IR_LOCAL_SET) {
        for (uint32_t l = 0; l < scalar->loop_count; ++l)
            if (scalar->loops[l]->source_store == scalar->consumer) { direct_loop = true; break; }
    }
    if (scalar->alias_count == 0 && !direct_loop) {
        for (uint32_t at = 0; at < scalar->access_count; ++at) {
            const ta_ir_scalar_pair *access = &scalar->accesses[at];
            if (access->node == scalar->consumer) {
                consumer_field = access->field;
                consumer_access = at;
                break;
            }
            /* ta_ir_scalar_tee_ok proved that this receiver belongs to the call. */
            if (!access->receiver || access->receiver != scalar->consumer) continue;
            consumer_field = access->field;
            consumer_access = at;
            consumer_call = ir->nodes[access->receiver].parent;
            break;
        }
        if (consumer_access == UINT32_MAX) return false;
        uint32_t parent = ir->nodes[scalar->consumer].parent;
        if (consumer_call == 0 && parent != 0 &&
            (ir->nodes[parent].kind == TA_IR_LOCAL_SET || ir->nodes[parent].kind == TA_IR_LOCAL_TEE) &&
            ir->nodes[parent].first == scalar->consumer && ir->nodes[scalar->consumer].next == 0) consumer_store = parent;
    }
    ta_function *function = ir->function;
    uint32_t count = scalar->count;
    bool guarded = scalar->kind == TA_ARRAY && scalar->push_count != 0;
    if (function->parameter_count + function->local_count + count + (guarded ? 1 : 0) > TA_MAX_LOCALS) return false;
    scalar->guard_local = UINT32_MAX;
    scalar->array_local = UINT32_MAX;
    /* Choose every temporary before changing the tree. A local that is never written already
     * holds the field for its whole lifetime, unless the field itself is later written and would
     * change that local. Otherwise take the snapshot at construction, in source order. */
    uint32_t base = function->parameter_count + function->local_count, next_temp = base;
    uint32_t row_stride = scalar->kind == TA_ARRAY && scalar->layout != NULL ? scalar->layout->count : 1;
    for (uint32_t field = 0; field < count; ++field) {
        const ta_ir_node *initial = &ir->nodes[scalar->values[field]];
        scalar->temporaries[field] = UINT32_MAX;
        bool pushed = scalar->kind == TA_ARRAY && scalar->push_count != 0;
        if (!scalar->written[field] && !pushed && initial->kind == TA_IR_LOCAL_GET && pass->work >= ir->count) {
            pass->work -= ir->count;
            bool written = false;
            for (uint32_t at = 1; at < ir->count; ++at) {
                const ta_ir_node *other = &ir->nodes[at];
                if ((other->kind == TA_IR_LOCAL_SET || other->kind == TA_IR_LOCAL_TEE ||
                     other->kind == TA_IR_LOCAL_TARGET) && other->index == initial->index) { written = true; break; }
            }
            if (!written) {
                scalar->temporaries[field] = initial->index;
                continue;
            }
        }
        scalar->temporaries[field] = next_temp++;
    }
    if (guarded) {
        if (next_temp >= TA_MAX_LOCALS || scalar->alias_count == 0) return false;
        scalar->guard_local = next_temp;
        scalar->array_local = scalar->locals[0];
    }
    /* Reserve all node and local capacity before the first mutation, so the commit cannot fail
     * halfway through. Field and access pairs were already validated and recorded above. */
    if (!ta_ir_scalar_spend(pass, ir->count, 2 * (scalar->alias_count + scalar->access_count) + 8)) return false;
    uint32_t room = 1 + count + (scalar->alias_count == 0 ? 1 : scalar->alias_count) + scalar->loop_count;
    if (scalar->kind == TA_ARRAY && scalar->loop_count != 0)
        room += scalar->loop_count * (32 + scalar->element_count * (8 + 8 * row_stride));
    if (scalar->kind == TA_ARRAY && scalar->push_count != 0)
        room += 128 + 16 * count + 8 * scalar->push_arg_count + 8 * scalar->push_copy_nodes +
            16 * scalar->push_count + 8 * scalar->alias_count + 16 * scalar->access_count;
    if (guarded) room += 16 + 4 * count + 5 * scalar->alias_count;
    for (uint32_t at = 0; at < scalar->access_count; ++at) {
        const ta_ir_scalar_pair *access = &scalar->accesses[at];
        if (access->key == UINT32_MAX) continue;
        uint32_t rows = ta_ir_scalar_rows(scalar), stride = count / rows;
        for (uint32_t i = access->field + stride; i < count; i += stride)
            if (scalar->types[i] != scalar->types[access->field]) return false;
        uint32_t selected = 1 + 7 * (rows - 1);
        if (!ta_ir_scalar_spend(pass, selected, 1)) return false;
        room += selected;
    }
    if (!ta_ir_reserve(ir, room)) return false;
    for (uint32_t field = 0; field < count; ++field)
        if (scalar->temporaries[field] >= base &&
            !ta_append_local_type(ir->arena, function, scalar->types[field])) {
            function->local_count = base - function->parameter_count;
            return false;
        }
    if (guarded && !ta_append_local_type(ir->arena, function, TA_BOOLEAN)) {
        function->local_count = base - function->parameter_count;
        return false;
    }
    ta_ir_scalar_plan *plan = NULL;
    if (scalar->kind == TA_ARRAY && scalar->loop_count != 0) {
        plan = ta_allocate(ir->arena, sizeof *plan, _Alignof(ta_ir_scalar_plan));
        if (plan == NULL) return false;
        *plan = (ta_ir_scalar_plan){.count = scalar->count, .rows = scalar->element_count,
            .stride = scalar->layout ? scalar->layout->count : 1, .layout = scalar->layout,
            .site = ir->nodes[literal].site, .guard_local = scalar->guard_local,
            .array_local = scalar->array_local};
        for (uint32_t i = 0; i < scalar->count; ++i) {
            plan->temporaries[i] = scalar->temporaries[i];
            plan->types[i] = scalar->types[i];
        }
    }
    /* Preserve every initializer exactly once, in source order, at construction, even unused
     * ones. Scalar locals retain field identities across later calls, writes and repeated reads. */
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (sequence == 0) return false;
    for (uint32_t field = 0; field < count; ++field) {
        if (scalar->temporaries[field] < base) continue;
        if (scalar->kind == TA_ARRAY) {
            uint32_t element = field / row_stride;
            if (scalar->element_kind[element] != TA_IR_SCALAR_LITERAL) continue;
        }
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = scalar->temporaries[field],
            .variable = scalar->types[field], .site = ir->nodes[literal].site});
        ta_ir_node *initial = &ir->nodes[scalar->values[field]];
        if (scalar->types[field] == TA_NUMBER && initial->kind == TA_IR_I64_CONST) {
            initial->kind = TA_IR_F64_CONST;
            initial->type = TA_NUMBER;
        }
        if (scalar->kind == TA_ARRAY) ta_ir_scalar_detach(ir, scalar->values[field]);
        else ir->nodes[scalar->values[field]].parent = ir->nodes[scalar->values[field]].next = 0;
        ta_ir_attach(ir, store, scalar->values[field]);
        ta_ir_attach(ir, sequence, store);
    }
    if (!ta_ir_scalar_push_commit(scalar, root, base)) return false;
    if (scalar->kind == TA_RECORD) {
        ir->nodes[scalar->descriptor].next = 0;
        ir->nodes[literal].last = scalar->descriptor;
    }
    /* Rewrite the recorded accesses directly. A shape_write becomes the temporary's tee of its
     * written value; every read becomes a get of its field's temporary, except a call's callee,
     * which keeps the constant function directly. */
    for (uint32_t at = 0; at < scalar->access_count; ++at) {
        const ta_ir_scalar_pair *access = &scalar->accesses[at];
        uint32_t node = access->node, field = access->field;
        if (scalar->alias_count == 0 && node == scalar->consumer && !consumer_store) continue;
        if (guarded) {
            uint32_t fast;
            if (access->key != UINT32_MAX)
                fast = ta_ir_scalar_select(ir, scalar, access);
            else if (scalar->kind == TA_ARRAY && field >= scalar->count)
                fast = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)scalar->element_count});
            else
                fast = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = scalar->temporaries[field],
                    .type = scalar->types[field]});
            if (fast == 0) return false;
            if (ta_ir_scalar_guard_value((ta_ir_scalar_guard_value_fields){.ir = ir, .root = root,
                .node = node, .fast = fast, .guard_local = scalar->guard_local}) == 0) return false;
            continue;
        }
        if (scalar->kind == TA_RECORD && ir->nodes[node].index == TA_INTRINSIC_SHAPE_WRITE) {
            uint32_t written = ta_ir_scalar_take_write(ir, node);
            ir->nodes[node].kind = TA_IR_LOCAL_TEE;
            ir->nodes[node].index = scalar->temporaries[field];
            ir->nodes[node].variable = scalar->types[field];
            ir->nodes[node].type = scalar->types[field];
            ta_ir_attach(ir, node, written);
        } else if (scalar->kind == TA_ARRAY && ir->nodes[node].kind == TA_IR_CALL_INTRINSIC &&
            ir->nodes[node].index == TA_INTRINSIC_ARRAY_WRITE) {
            uint32_t written = ta_ir_scalar_take_array_write(ir, node);
            if (scalar->types[field] != TA_DYNAMIC) {
                uint32_t payload = access->payload;
                if (payload != written) {
                    ta_ir_scalar_detach(ir, payload);
                    ta_ir_clear_dead(ir, written, 0);
                }
                written = payload;
                if (scalar->types[field] == TA_NUMBER && ir->nodes[written].kind == TA_IR_I64_CONST) {
                    ir->nodes[written].kind = TA_IR_F64_CONST;
                    ir->nodes[written].type = TA_NUMBER;
                }
            }
            ir->nodes[node].kind = TA_IR_LOCAL_TEE;
            ir->nodes[node].index = scalar->temporaries[field];
            ir->nodes[node].variable = scalar->types[field];
            ir->nodes[node].type = scalar->types[field];
            ta_ir_attach(ir, node, written);
        } else if (access->key != UINT32_MAX) {
            uint32_t selection = ta_ir_scalar_select(ir, scalar, access);
            if (selection == 0) return false;
            ta_ir_replace_link(ir, node, selection);
            if (*root == node) *root = selection;
        } else {
            for (uint32_t child = ir->nodes[node].first; child != 0;) {
                uint32_t following = ir->nodes[child].next;
                ta_ir_clear_dead(ir, child, 0);
                child = following;
            }
            ir->nodes[node].first = ir->nodes[node].last = 0;
            uint32_t receiver = access->receiver;
            if (scalar->kind == TA_ARRAY && field >= scalar->count) {
                uint32_t parent = ir->nodes[node].parent, next = ir->nodes[node].next;
                uint32_t site = ir->nodes[node].site;
                ir->nodes[node] = (ta_ir_node){.kind = TA_IR_F64_CONST, .bits = ta_ir_double_bits((double)ta_ir_scalar_rows(scalar)),
                    .type = TA_NUMBER, .parent = parent, .next = next, .site = site};
            } else if (receiver) {
                ta_ir_clear_dead(ir, ir->nodes[receiver].first, 0);
                ir->nodes[receiver] = (ta_ir_node){.kind = TA_IR_I64_CONST, .type = TA_DYNAMIC,
                    .bits = ta_tag_prefix(TA_VOID), .parent = ir->nodes[node].parent, .next = node};
                const ta_ir_node *constant = &ir->nodes[scalar->values[field]];
                ir->nodes[node] = (ta_ir_node){.kind = constant->kind, .bits = constant->bits,
                    .type = constant->type, .parent = ir->nodes[node].parent, .next = ir->nodes[node].next,
                    .site = ir->nodes[node].site};
            } else {
                ir->nodes[node].kind = TA_IR_LOCAL_GET;
                ir->nodes[node].index = scalar->temporaries[field];
                ir->nodes[node].type = scalar->types[field];
            }
        }
    }
    if (scalar->alias_count == 0) {
        uint32_t consumer = scalar->consumer, field = consumer_field;
        if (direct_loop) {
            uint32_t old = ir->nodes[consumer].first;
            ir->nodes[consumer].first = ir->nodes[consumer].last = 0;
            if (old != 0) {
                ir->nodes[old].parent = ir->nodes[old].next = 0;
                ta_ir_clear_dead(ir, old, 0);
            }
            ta_ir_attach(ir, consumer, sequence);
        } else if (consumer_call != 0 || consumer_store) {
            uint32_t parent = consumer_store ? consumer_store : consumer_call;
            ta_ir_wrap(ir, parent, sequence);
            if (*root == parent) *root = sequence;
            ir->nodes[sequence].type = ir->nodes[parent].type;
        } else if (ir->nodes[consumer].kind == TA_IR_CALL_INTRINSIC &&
            ir->nodes[consumer].index == TA_INTRINSIC_SHAPE_WRITE) {
            uint32_t written = ta_ir_scalar_take_write(ir, consumer);
            uint32_t tee = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = scalar->temporaries[field],
                .variable = scalar->types[field], .site = ir->nodes[consumer].site, .value = written});
            ta_ir_attach(ir, sequence, tee);
            ir->nodes[sequence].type = scalar->types[field];
            ta_ir_replace_link(ir, consumer, sequence);
            if (*root == consumer) *root = sequence;
        } else {
            const ta_ir_scalar_pair *access = &scalar->accesses[consumer_access];
            uint32_t result = 0;
            if (access->key != UINT32_MAX)
                result = ta_ir_scalar_select(ir, scalar, access);
            else if (scalar->kind == TA_ARRAY && field >= scalar->count)
                result = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)scalar->count});
            else
                result = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = scalar->temporaries[field],
                    .type = scalar->types[field]});
            if (result == 0) return false;
            ta_ir_attach(ir, sequence, result);
            ir->nodes[sequence].type = ir->nodes[result].type;
            ta_ir_replace_link(ir, consumer, sequence);
            if (*root == consumer) *root = sequence;
        }
    } else {
        for (uint32_t alias = scalar->alias_count; alias-- > 0;) {
            uint32_t store = scalar->stores[alias];
            if (guarded && alias >= scalar->array_alias_count) {
                /* A projected row alias is read only in the slow arms of its field reads. Guard
                 * its store instead of storing a sentinel, so the fast arm neither reads the
                 * unset array nor writes and roots the row local. */
                if (ir->nodes[store].kind != TA_IR_LOCAL_SET) return false;
                uint32_t value = ir->nodes[store].first;
                if (value == 0 || ir->nodes[value].next != 0) return false;
                uint32_t parent = ir->nodes[store].parent, next = ir->nodes[store].next;
                if (parent == 0 && *root != store) return false;
                uint32_t guard = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = scalar->guard_local,
                    .type = TA_BOOLEAN});
                uint32_t slow = guard == 0 ? 0 : ta_ir_unary(ir, (ta_ir_unary_fields){
                    .opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = guard});
                uint32_t site = ir->nodes[store].site;
                uint32_t then = slow == 0 ? 0 : ta_ir_then(ir, (ta_ir_then_fields){.site = site});
                uint32_t choose = then == 0 ? 0 : ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
                    .site = site, .condition = slow, .consequent = then});
                if (choose == 0) return false;
                ta_ir_relink(ir, store, choose);
                ir->nodes[choose].parent = parent;
                ir->nodes[choose].next = next;
                ir->nodes[store].parent = ir->nodes[store].next = 0;
                ta_ir_attach(ir, then, store);
                if (parent == 0) *root = choose;
                continue;
            }
            if (ir->nodes[store].parent == 0 && *root != store) continue;
            uint32_t replacement = alias == 0 ? sequence : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
            ta_ir_replace_link(ir, store, replacement);
            if (*root == store) *root = replacement;
        }
    }
    for (uint32_t l = 0; l < scalar->loop_count; ++l) {
        ta_ir_deferred *loop = scalar->loops[l];
        if (loop->source_store == 0) continue;
        /* A shared-guard push plan leaves its source store to the loop consumer, which rebuilds
         * the real array in the false arm and expands both arms under the same guard local. */
        if (plan != NULL && plan->guard_local != UINT32_MAX) continue;
        uint32_t store = loop->source_store;
        uint32_t old = ir->nodes[store].first;
        uint32_t material = plan == NULL ? 0 : ta_ir_scalar_plan_materialize(ir, plan, ir->nodes[store].site);
        if (material != 0) material = ta_ir_box(ir, material, ir->nodes[store].site);
        if (material == 0) return false;
        ir->nodes[store].first = ir->nodes[store].last = 0;
        if (old != 0) {
            ir->nodes[old].parent = ir->nodes[old].next = 0;
            ta_ir_clear_dead(ir, old, 0);
        }
        ta_ir_attach(ir, store, material);
    }
    if (plan != NULL)
        for (uint32_t l = 0; l < scalar->loop_count; ++l) scalar->loops[l]->private_plan = plan;
    return !ir->failed;
}

static bool ta_ir_scalar_object(ta_ir_scalar *object, ta_ir_scalar_pass *pass, uint32_t literal)
{
    ta_ir *ir = pass->ir;
    if (!ir->program || ir->nodes[literal].kind != TA_IR_CALL_INTRINSIC ||
        ir->nodes[literal].index < TA_ALL_INTRINSICS ||
        ir->nodes[literal].index >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return false;
    if (!ta_ir_scalar_spend(pass, 2 * TA_LITERAL_FIELDS + 8, 1)) return false;
    uint32_t descriptor = ir->nodes[literal].first;
    if (ir->nodes[literal].type != TA_RECORD || descriptor == 0 || ir->nodes[descriptor].kind != TA_IR_I32_CONST) return false;
    const ta_image_layout *layout = ir->program->layouts;
    while (layout != NULL) {
        if (!ta_ir_scalar_spend(pass, 1, 1)) return false;
        if (layout->index == (uint32_t)ir->nodes[descriptor].bits) break;
        layout = layout->previous;
    }
    uint32_t count = ir->nodes[literal].index - TA_ALL_INTRINSICS + 1;
    if (layout == NULL || layout->count != count) return false;
    *object = (ta_ir_scalar){.ir = ir, .pass = pass, .layout = layout, .root = *pass->root, .descriptor = descriptor,
        .count = count, .literal = literal, .kind = TA_RECORD};
    uint32_t value = ir->nodes[descriptor].next;
    for (uint32_t field = 0; field < count; ++field) {
        if (value == 0) return false;
        object->types[field] = ta_ir_scalar_value(ir, value, &object->values[field]);
        value = ir->nodes[value].next;
    }
    return value == 0;
}

static bool ta_ir_scalar_replace_object(ta_ir_scalar_pass *pass, uint32_t literal)
{
    ta_ir *ir = pass->ir;
    ta_ir_scalar scalar;
    if (!ta_ir_scalar_object(&scalar, pass, literal) || !ta_ir_scalar_use(&scalar, literal, false)) return false;
    uint32_t boxed = ta_ir_scalar_box(ir, literal, TA_RECORD);
    scalar.consumer = ir->nodes[boxed].parent;
    return ta_ir_scalar_finish(&scalar, literal);
}

/* A private dense array construction starts at array_new and follows the array value through
 * literal append chains, stored appends through aliases, existing-index writes and discarded
 * native push calls. Check bounds and purity only after discovering all aliases and uses;
 * other construction paths remain ordinary values. */
static bool ta_ir_scalar_replace_array(ta_ir_scalar_pass *pass, uint32_t array_new)
{
    ta_ir *ir = pass->ir;
    if (!ta_ir_scalar_spend(pass, 2 * TA_LITERAL_FIELDS + 8, 1)) return false;
    if (ir->nodes[array_new].kind != TA_IR_CALL_INTRINSIC || ir->nodes[array_new].index != TA_INTRINSIC_ARRAY_NEW ||
        ir->nodes[array_new].type != TA_ARRAY || ir->nodes[array_new].first != 0) return false;
    ta_ir_scalar scalar = {.ir = ir, .pass = pass, .root = *pass->root, .kind = TA_ARRAY,
        .literal = array_new, .push_start = UINT32_MAX};
    uint32_t node = array_new, count = 0;
    for (;;) {
        if (!ta_ir_scalar_spend(pass, 2, 1)) return false;
        uint32_t parent = ir->nodes[node].parent;
        if (parent == 0 || ir->nodes[parent].kind != TA_IR_CALL_INTRINSIC ||
            ir->nodes[parent].index != TA_INTRINSIC_ARRAY_APPEND || ir->nodes[parent].first != node) break;
        if (ir->nodes[parent].type != TA_ARRAY) return false;
        uint32_t value = ir->nodes[node].next;
        if (value == 0 || ir->nodes[value].next != 0 || count == TA_LITERAL_FIELDS) return false;
        uint32_t payload = value;
        scalar.element_types[count] = ta_ir_scalar_value(ir, value, &payload);
        if (payload == 0) return false;
        scalar.elements[count] = payload;
        scalar.element_kind[count] = TA_IR_SCALAR_LITERAL;
        scalar.values[count] = payload;
        scalar.types[count] = scalar.element_types[count];
        ++count;
        node = parent;
    }
    scalar.count = scalar.element_count = scalar.literal_elements = count;
    scalar.literal = node;
    if (!ta_ir_scalar_use(&scalar, node, true)) return false;
    if (scalar.element_count == 0 && scalar.alias_count == 0) return false;
    uint32_t boxed = ta_ir_scalar_box(ir, node, TA_ARRAY);
    scalar.consumer = ir->nodes[boxed].parent;
    return ta_ir_scalar_finish(&scalar, node);
}

static bool ta_ir_scalar_private(ta_ir *ir, uint32_t *root)
{
    if (ir->function == NULL) return false;
    bool changed = false;
    ta_ir_scalar_pass pass = {.ir = ir, .root = root, .work = TA_IR_SCALAR_WORK_LIMIT};
    uint32_t count = ir->count;
    for (uint32_t at = 1; at < count && !ir->failed && ta_ir_scalar_spend(&pass, 1, 1); ++at) {
        if ((ir->nodes[at].parent == 0 && at != *root) || ir->nodes[at].kind != TA_IR_CALL_INTRINSIC) continue;
        uint32_t intrinsic = ir->nodes[at].index;
        if (ir->program != NULL && intrinsic >= TA_ALL_INTRINSICS && intrinsic < TA_ALL_INTRINSICS + TA_LITERAL_FIELDS)
            changed |= ta_ir_scalar_replace_object(&pass, at);
        else if (intrinsic == TA_INTRINSIC_ARRAY_NEW)
            changed |= ta_ir_scalar_replace_array(&pass, at);
    }
    return changed;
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
        if (ir->nodes[value].type != entry->variable && !(entry->kind == TA_IR_LOCAL_SET &&
            entry->variable == TA_DYNAMIC && ir->nodes[value].type == TA_FUNCTION)) continue;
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

/* Value numbering of pure expressions, scoped by dominance and merged at structured joins: a small
 * pure expression over locals (a box of a local, value_number(local_get L) or a handle's tag packed
 * onto it; an unbox; scalar arithmetic such as i - 1 and its box) evaluated again while an earlier
 * evaluation of the same expression still holds (none of the locals it reads written since, on
 * every path from it) is a read of a temporary the first evaluation tees. The expressions cannot
 * trap and have no effect, so the reuse is exact; a local feeding several dynamic operations is
 * boxed once per write, and series[i] > series[i - 1] ? series[i] - series[i - 1] : 0 computes
 * i - 1 once.
 *
 * Availability follows execution order, children before their parent, which on the structured tree
 * is dominance: an expression evaluated earlier in a block, or before an if, dominates the later
 * one. Where paths merge, an expression evaluated before a structured node holds unless the node
 * writes one of its locals anywhere: at a loop's head (its back edge) and at the end of a block,
 * loop, if or try_table (branches and catches to it), where the expressions evaluated inside are
 * dropped too. An else starts from what held before its then (the then's own expressions dropped,
 * the ones it killed restored).
 *
 * A real if/else records expressions available at the end of both arms as pending merge entries.
 * Nothing moves and no arm definition is replaced. When a later use needs one of those values, both
 * arm computations are wrapped in tees into the same fresh temporary and the later use reads it.
 * If no later use arrives, the arm computations stay exactly as they were. Effects and checks are
 * not shareable values: property reads, calls and module TDZ sequences never enter this table. */
enum {
    TA_IR_CSE_ENTRIES = 48, TA_IR_CSE_KILLS = 96, TA_IR_CSE_TEMPORARIES = 24, TA_IR_CSE_NODES = 12,
    TA_IR_CSE_SNAPSHOTS = 16,
};

typedef struct {
    uint32_t node, temporary, alternative; /* alternative: the other arm's definition of a pending merge. */
    bool valid;
} ta_ir_box_entry;

typedef struct {
    uint32_t nodes[TA_IR_CSE_ENTRIES], count;
} ta_ir_cse_snapshot;

typedef struct {
    ta_ir *ir;
    ta_ir_box_entry entries[TA_IR_CSE_ENTRIES];
    uint32_t count, kills[TA_IR_CSE_KILLS], killed, temporaries;
    uint32_t first_temporary; /* The first slot this pass appends: a tee of one only names its value. */
    uint32_t fixed[TA_IR_FIXED_GLOBALS], fixed_count; /* ir->fixed less the globals the tree writes. */
    uint32_t forgets; /* How many times it forgot: a then that forgot leaves its else nothing to restore. */
    bool overflow; /* The kill log filled: an else can no longer be restored, so it forgets. */
    ta_ir_cse_snapshot snapshots[TA_IR_CSE_SNAPSHOTS]; /* bounded nesting: deeper ifs skip merge sharing. */
    uint32_t snapshots_used;
} ta_ir_boxes;

typedef struct {
    uint32_t node, child, count, killed, forgets; /* An if's: the state its then began in. */
    uint32_t snapshot; /* index into snapshots, or TA_IR_CSE_SNAPSHOTS for none. */
    bool has_else;
} ta_ir_cse_frame;

static void ta_ir_boxes_forget(ta_ir_boxes *boxes)
{
    boxes->count = boxes->killed = 0;
    boxes->overflow = false;
    ++boxes->forgets;
}

/* The temporary that holds entry's value: made on its first reuse, its evaluation teed into it.
 * A pending merge entry has one definition in each arm; both are teed into the same fresh slot,
 * and neither definition is replaced, so any existing reads of either arm keep their value. */
static uint32_t ta_ir_box_temporary(ta_ir_boxes *boxes, ta_ir_box_entry *entry)
{
    ta_ir *ir = boxes->ir;
    ta_function *function = ir->function;
    uint8_t type = ir->nodes[entry->node].type;
    if (entry->temporary != 0) return entry->temporary;
    if (entry->alternative != 0 && (entry->alternative == entry->node ||
        ir->nodes[entry->node].parent == 0 || ir->nodes[entry->alternative].parent == 0)) return 0;
    if (entry->alternative == 0 && ir->nodes[entry->node].parent == 0) return 0;
    if (boxes->temporaries == TA_IR_CSE_TEMPORARIES || function->parameter_count + function->local_count + 1 >= TA_MAX_LOCALS)
        return 0;
    uint32_t slot = function->parameter_count + function->local_count;
    uint32_t tee = ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_LOCAL_TEE, .index = slot, .variable = type});
    uint32_t other = entry->alternative != 0 ?
        ta_ir_add(ir, (ta_ir_node){.kind = TA_IR_LOCAL_TEE, .index = slot, .variable = type}) : 0;
    if (tee == 0 || (entry->alternative != 0 && other == 0) || !ta_append_local_type(ir->arena, function, type)) return 0;
    ta_ir_wrap(ir, entry->node, tee);
    if (entry->alternative != 0) ta_ir_wrap(ir, entry->alternative, other);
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
        if (entry->kind == TA_IR_CALL_MULTI)
            for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next)
                if (ir->nodes[child].kind == TA_IR_LOCAL_TARGET) ta_ir_boxes_kill(boxes, ir->nodes[child].index, keep);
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
    if (entry->kind == TA_IR_CALL_MULTI) {
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next)
            if (ir->nodes[child].kind == TA_IR_LOCAL_TARGET)
                ta_ir_boxes_kill(boxes, ir->nodes[child].index, boxes->count);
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

/* Whether node is within one bounded expression of ancestor: used only to avoid recording a
 * subexpression when the larger expression in the same arm is already pending. */
static bool ta_ir_cse_nested(const ta_ir *ir, uint32_t node, uint32_t ancestor)
{
    uint32_t parent = ir->nodes[node].parent;
    for (uint32_t step = 0; parent != 0 && step < TA_IR_CSE_NODES; ++step) {
        if (parent == ancestor) return true;
        parent = ir->nodes[parent].parent;
    }
    return false;
}

/* Records the expressions available at the end of both arms of a real if/else as pending merge
 * entries. Nothing is moved and no arm definition is replaced. If a later use matches a pending
 * entry, ta_ir_box_temporary wraps both arm definitions in tees into one fresh temporary; the later
 * use then reads that temporary. Without a later use, no temporary is made. Pending entries are
 * dropped at the next structured join or killed by a write of a local they read, like any other
 * availability fact. */
static void ta_ir_cse_merge(ta_ir_boxes *boxes, uint32_t if_node, const ta_ir_cse_frame *frame)
{
    ta_ir *ir = boxes->ir;
    uint32_t pending_nodes[TA_IR_CSE_ENTRIES], pending_alternatives[TA_IR_CSE_ENTRIES], pending_count = 0;
    if (frame->has_else && frame->snapshot < TA_IR_CSE_SNAPSHOTS && frame->forgets == boxes->forgets) {
        const ta_ir_cse_snapshot *snapshot = &boxes->snapshots[frame->snapshot];
        for (uint32_t then_at = snapshot->count; then_at-- > 0;) {
            uint32_t then_node = snapshot->nodes[then_at];
            if (ir->nodes[then_node].type == TA_VOID) continue;
            for (uint32_t else_at = boxes->count; else_at-- > frame->count;) {
                if (!boxes->entries[else_at].valid || boxes->entries[else_at].alternative != 0 ||
                    !ta_ir_same_value(ir, then_node, boxes->entries[else_at].node)) continue;
                uint32_t else_node = boxes->entries[else_at].node;
                if (then_node != else_node && ir->nodes[then_node].parent != 0 && ir->nodes[else_node].parent != 0 &&
                    pending_count < TA_IR_CSE_ENTRIES) {
                    pending_nodes[pending_count] = then_node;
                    pending_alternatives[pending_count] = else_node;
                    ++pending_count;
                }
                break;
            }
        }
    }
    /* A branch to the if's end can bypass the definition in its arm. */
    if (pending_count && ta_ir_has_target(ir, if_node, if_node)) pending_count = 0;
    uint32_t kept = 0;
    for (uint32_t at = 0; at < pending_count; ++at) {
        bool nested = false;
        for (uint32_t other = 0; other < pending_count && !nested; ++other)
            if (other != at && (ta_ir_cse_nested(ir, pending_nodes[at], pending_nodes[other]) ||
                ta_ir_cse_nested(ir, pending_alternatives[at], pending_alternatives[other]))) nested = true;
        if (nested) continue;
        pending_nodes[kept] = pending_nodes[at];
        pending_alternatives[kept] = pending_alternatives[at];
        ++kept;
    }
    pending_count = kept;
    if (boxes->count > frame->count) boxes->count = frame->count;
    ta_ir_boxes_kill_writes(boxes, if_node, boxes->count);
    for (uint32_t at = 0; at < pending_count && boxes->count < TA_IR_CSE_ENTRIES; ++at)
        boxes->entries[boxes->count++] = (ta_ir_box_entry){.node = pending_nodes[at], .alternative = pending_alternatives[at], .valid = true};
}

void ta_ir_share_boxes(ta_ir *ir, uint32_t root)
{
    if (ir->failed || ir->function == NULL || root == 0) return;
    ta_ir_boxes boxes = {.ir = ir, .first_temporary = ir->function->parameter_count + ir->function->local_count};
    ta_ir_fixed_globals(&boxes, root);
    ta_ir_cse_frame stack[TA_IR_OPT_STACK_LIMIT];
    uint32_t depth = 0;
    stack[depth++] = (ta_ir_cse_frame){.node = root, .child = ir->nodes[root].first, .snapshot = TA_IR_CSE_SNAPSHOTS};
    while (depth > 0 && !ir->failed) {
        ta_ir_cse_frame *frame = &stack[depth - 1];
        uint32_t child = frame->child;
        if (child == 0) {
            uint8_t kind = ir->nodes[frame->node].kind;
            uint32_t node = frame->node;
            --depth;
            if (kind == TA_IR_THEN && depth > 0) {
                ta_ir_cse_frame *parent = &stack[depth - 1];
                if (parent->snapshot < TA_IR_CSE_SNAPSHOTS) {
                    ta_ir_cse_snapshot *snapshot = &boxes.snapshots[parent->snapshot];
                    snapshot->count = 0;
                    for (uint32_t at = frame->count; at < boxes.count && snapshot->count < TA_IR_CSE_ENTRIES; ++at)
                        if (boxes.entries[at].valid && boxes.entries[at].alternative == 0)
                            snapshot->nodes[snapshot->count++] = boxes.entries[at].node;
                }
            }
            if (kind == TA_IR_IF) {
                ta_ir_cse_merge(&boxes, node, frame);
                if (frame->snapshot < TA_IR_CSE_SNAPSHOTS) --boxes.snapshots_used;
            } else if (kind == TA_IR_BLOCK || kind == TA_IR_LOOP || kind == TA_IR_TRY_TABLE) {
                if (boxes.count > frame->count) boxes.count = frame->count;
                ta_ir_boxes_kill_writes(&boxes, node, boxes.count);
            } else ta_ir_cse_leave(&boxes, node);
            continue;
        }
        frame->child = ir->nodes[child].next;
        uint8_t kind = ir->nodes[child].kind;
        if (kind == TA_IR_LOOP) ta_ir_boxes_kill_writes(&boxes, child, boxes.count);
        if (kind == TA_IR_ELSE) {
            frame->has_else = true;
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
            frame->has_else = false;
            if (boxes.snapshots_used < TA_IR_CSE_SNAPSHOTS) {
                frame->snapshot = boxes.snapshots_used++;
                boxes.snapshots[frame->snapshot].count = 0;
            } else frame->snapshot = TA_IR_CSE_SNAPSHOTS;
        }
        if (depth == TA_IR_OPT_STACK_LIMIT) return;
        stack[depth++] = (ta_ir_cse_frame){.node = child, .child = ir->nodes[child].first, .count = boxes.count, .snapshot = TA_IR_CSE_SNAPSHOTS};
    }
}
/* Facts describe saved local values, never bindings, annotations or heap locations. A forward
 * worklist over the existing normal/exceptional graph carries, for every dynamic local, a set of
 * possible types. Assignments evaluate their right side from the facts at its reads, so numeric
 * and boolean facts propagate around loop backedges to a fixed point. Type sets join by union;
 * aliases of typeof(current value) join by intersection and die at every write of that value.
 * Limits decline optimization, not compilation. Functions without applicable scalar operations or
 * explicit scalar contract assertions do no graph work, and all decisions precede allocation-free
 * changes to the tree. */
enum { TA_IR_REFINE_LOCALS = 32, TA_IR_REFINE_ALIASES = 64, TA_IR_REFINE_TRUTH = 64, TA_IR_REFINE_WORK = 8000000 };
typedef struct {
    ta_ir_flow *flow;
    const uint32_t *locals; /* candidate local slots */
    const uint32_t *tested; /* candidate locals that appear in a type test */
    const uint8_t *alias_slot; /* per candidate: index in tested, or UINT8_MAX */
    uint32_t local_count, tested_count;
    uint32_t *types; /* point_count * local_count type sets */
    uint64_t *aliases; /* point_count * tested_count alias bits */
    uint8_t *seen; /* point_count: has received an incoming edge */
} ta_ir_refinement;

typedef struct {
    uint32_t local;
    uint64_t bits;
} ta_ir_refine_alias;

/* Arrays are objects at runtime, but a proven array needs its own fact bit so a union with a plain
 * object never looks like an array. typeof "object" tests match both bits. */
enum { TA_IR_REFINE_ARRAY = 1 << TA_NAME_COUNT };

static uint32_t ta_ir_refine_all(void)
{
    return (UINT32_C(1) << (TA_NAME_COUNT + 1)) - 1;
}

static uint32_t ta_ir_refine_type(uint8_t type)
{
    if (type == TA_ARRAY) return (uint32_t)TA_IR_REFINE_ARRAY;
    if (type == TA_DYNAMIC || type == TA_I64 || type == TA_IR_NEVER) return ta_ir_refine_all();
    unsigned name = ta_type_name(type);
    return name < TA_NAME_COUNT ? UINT32_C(1) << name : ta_ir_refine_all();
}

/* The existing handle-box fragment, used explicitly by switch comparisons before representation. */
static uint32_t ta_ir_refine_string(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    uint32_t left = entry->first, right = left ? ir->nodes[left].next : 0;
    if (entry->kind == TA_IR_BINARY && entry->opcode == TA_IR_OP_I64_OR && right != 0 &&
        ir->nodes[right].kind == TA_IR_I64_CONST && ir->nodes[right].bits == ta_tag_prefix(TA_STRING) &&
        ir->nodes[left].kind == TA_IR_UNARY && ir->nodes[left].opcode == TA_IR_OP_I64_EXTEND_I32_U)
        return ir->nodes[left].first;
    return node;
}

/* The local a direct typeof call reads, or 0: the operand must be this exact local read, not a
 * cell/property reread or an arbitrary expression containing the local. */
static uint32_t ta_ir_typeof_local(const ta_ir *ir, uint32_t node)
{
    node = ta_ir_refine_string(ir, node);
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_CALL_INTRINSIC || entry->index != TA_INTRINSIC_VALUE_TYPEOF) return 0;
    uint32_t value = entry->first;
    return value != 0 && ir->nodes[value].next == 0 && ir->nodes[value].kind == TA_IR_LOCAL_GET ? value : 0;
}

/* A typeof's argument must be this exact local read; an alias is a saved typeof result for its
 * current value. */
static bool ta_ir_refine_typeof(const ta_ir *ir, uint32_t node, ta_ir_refine_alias alias)
{
    node = ta_ir_refine_string(ir, node);
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind == TA_IR_LOCAL_GET)
        return entry->index < TA_IR_REFINE_ALIASES && (alias.bits & (UINT64_C(1) << entry->index)) != 0;
    uint32_t value = ta_ir_typeof_local(ir, node);
    return value != 0 && ir->nodes[value].index == alias.local;
}

/* Literal string contents, not handle equality: aliased typeof tests use string_equal/value_equal
 * and switches save their discriminant. Direct tests already use canonical type-name words. */
static unsigned ta_ir_refine_name(const ta_ir *ir, uint32_t node)
{
    node = ta_ir_refine_string(ir, node);
    const ta_ir_node *entry = &ir->nodes[node];
    bool boxed = entry->kind == TA_IR_I64_CONST && ta_tag_kind(entry->bits) == TA_STRING;
    if (entry->kind != TA_IR_I32_CONST && !boxed) return TA_NAME_COUNT;
    int32_t word = (int32_t)(uint32_t)entry->bits;
    if (word >= TA_NAME_REFERENCE && word < TA_NAME_REFERENCE + TA_NAME_COUNT)
        return (unsigned)(word - TA_NAME_REFERENCE);
    const ta_program *program = ir->program;
    if ((!boxed && entry->type != TA_STRING) || program == NULL || (uint32_t)word < program->literal_base) return TA_NAME_COUNT;
    uint32_t start = (uint32_t)word - program->literal_base;
    ta_bytes units;
    if (!ta_literal_utf16_at((ta_bytes){program->data.data, program->data.length}, start, &units)) return TA_NAME_COUNT;
    for (unsigned name = 0; name < TA_NAME_COUNT; ++name)
        if (ta_equal(units, ta_type_name_units(name))) return name;
    return TA_NAME_COUNT;
}

typedef struct {
    uint32_t node;
    uint32_t local;
    uint64_t aliases;
    bool truth;
} ta_ir_refine_condition;

/* Strict numeric equality lowers to reinterpret(tagged local) == number. A non-number's tag is
 * a NaN encoding, so equality proves Number; relational comparisons and loose equality do not.
 * Require a constant opposite operand: it cannot overwrite the local after its saved read. */
static uint32_t ta_ir_refine_numeric_test(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_BINARY || (entry->opcode != TA_IR_OP_F64_EQ && entry->opcode != TA_IR_OP_F64_NE)) return 0;
    uint32_t left = entry->first, right = left ? ir->nodes[left].next : 0;
    if (right == 0 || ir->nodes[right].next != 0) return 0;
    if (ir->nodes[left].kind == TA_IR_F64_CONST) { uint32_t swap = left; left = right; right = swap; }
    if (ir->nodes[right].kind != TA_IR_F64_CONST || ir->nodes[left].kind != TA_IR_UNARY ||
        ir->nodes[left].opcode != TA_IR_OP_F64_REINTERPRET_I64) return 0;
    uint32_t value = ir->nodes[left].first;
    return value != 0 && ir->nodes[value].kind == TA_IR_LOCAL_GET && ir->nodes[value].type == TA_DYNAMIC ? value : 0;
}

static uint32_t ta_ir_refine_test(const ta_ir *ir, ta_ir_refine_condition condition)
{
    uint32_t node = condition.node;
    bool truth = condition.truth;
    while (ir->nodes[node].kind == TA_IR_UNARY && ir->nodes[node].opcode == TA_IR_OP_I32_EQZ) {
        truth = !truth;
        node = ir->nodes[node].first;
    }
    const ta_ir_node *entry = &ir->nodes[node];
    uint32_t numeric = ta_ir_refine_numeric_test(ir, node);
    if (numeric != 0 && ir->nodes[numeric].index == condition.local && truth == (entry->opcode == TA_IR_OP_F64_EQ))
        return UINT32_C(1) << TA_NAME_NUMBER;
    bool scalar = entry->kind == TA_IR_BINARY &&
        (entry->opcode == TA_IR_OP_I32_EQ || entry->opcode == TA_IR_OP_I32_NE);
    bool strings = entry->kind == TA_IR_CALL_INTRINSIC &&
        (entry->index == TA_INTRINSIC_STRING_EQUAL || entry->index == TA_INTRINSIC_VALUE_EQUAL ||
            entry->index == TA_INTRINSIC_VALUE_LOOSE_EQUAL);
    if (!scalar && !strings) return ta_ir_refine_all();
    if (scalar && entry->opcode == TA_IR_OP_I32_NE) truth = !truth;
    uint32_t left = entry->first, right = left ? ir->nodes[left].next : 0;
    if (right == 0 || ir->nodes[right].next != 0) return ta_ir_refine_all();
    for (unsigned side = 0; side < 2; ++side) {
        uint32_t value = side ? right : left, literal = side ? left : right;
        unsigned name = ta_ir_refine_name(ir, literal);
        if (name == TA_NAME_COUNT || !ta_ir_refine_typeof(ir, value,
            (ta_ir_refine_alias){.local = condition.local, .bits = condition.aliases})) continue;
        uint32_t type = UINT32_C(1) << name;
        if (name == TA_NAME_OBJECT) type |= (uint32_t)TA_IR_REFINE_ARRAY;
        return truth ? type : ta_ir_refine_all() & ~type;
    }
    return ta_ir_refine_all();
}

/* A direct typeof test of a dynamic local against "number" is lowered after refinement: the
 * comparison was recognized by the same ta_ir_typeof_local and ta_ir_refine_name that proved the
 * local's type for scalar selection, so the test only needs the value's tag, without a
 * value_typeof call in either backend. A saved typeof result or a reread stays a string test. */
static uint32_t ta_ir_number_typeof_guard(ta_ir *ir, uint32_t node)
{
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_BINARY || (entry->opcode != TA_IR_OP_I32_EQ && entry->opcode != TA_IR_OP_I32_NE)) return 0;
    uint32_t left = entry->first, right = left != 0 ? ir->nodes[left].next : 0;
    if (left == 0 || right == 0 || ir->nodes[right].next != 0) return 0;
    for (unsigned side = 0; side < 2; ++side) {
        uint32_t value = side ? right : left, literal = side ? left : right;
        uint32_t local = ta_ir_typeof_local(ir, value);
        if (local == 0 || ir->nodes[local].type != TA_DYNAMIC || ta_ir_refine_name(ir, literal) != TA_NAME_NUMBER) continue;
        bool negate = entry->opcode == TA_IR_OP_I32_NE;
        if (!ta_ir_reserve(ir, 5)) return 0;
        ta_ir_take_value(ir, ir->nodes[local].parent);
        uint32_t guard = ta_ir_tag_guard(ir, local, TA_NUMBER);
        if (guard == 0) return 0;
        return negate ?
            ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = guard}) : guard;
    }
    return 0;
}

/* Scalar operations the specialization pass knows, shared with the fact evaluator. */
static const struct {
    uint32_t intrinsic;
    uint8_t operation, scalar;
} ta_ir_scalar_operations[] = {
    {TA_INTRINSIC_VALUE_ARITHMETIC, TA_OP_F64_SUB, TA_IR_OP_F64_SUB},
    {TA_INTRINSIC_VALUE_ARITHMETIC, TA_OP_F64_MUL, TA_IR_OP_F64_MUL},
    {TA_INTRINSIC_VALUE_ARITHMETIC, TA_OP_F64_DIV, TA_IR_OP_F64_DIV},
    {TA_INTRINSIC_VALUE_RELATIONAL, TA_OP_F64_LT, TA_IR_OP_F64_LT},
    {TA_INTRINSIC_VALUE_RELATIONAL, TA_OP_F64_GT, TA_IR_OP_F64_GT},
    {TA_INTRINSIC_VALUE_RELATIONAL, TA_OP_F64_LE, TA_IR_OP_F64_LE},
    {TA_INTRINSIC_VALUE_RELATIONAL, TA_OP_F64_GE, TA_IR_OP_F64_GE}};

static uint32_t ta_ir_refine_slot(const ta_ir_refinement *state, uint32_t local)
{
    for (uint32_t at = 0; at < state->local_count; ++at)
        if (state->locals[at] == local) return at;
    return UINT32_MAX;
}

/* Pure operands cannot change locals. Read their facts at the store, where the
 * worklist has merged both paths, even if one arm has not been visited yet. */
static uint32_t ta_ir_refine_operand_fact(const ta_ir_refinement *state, uint32_t node, uint32_t store)
{
    const ta_ir *ir = state->flow->ir;
    if (node == 0 || node >= ir->count) return ta_ir_refine_all();
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->type != TA_DYNAMIC) return ta_ir_refine_type(entry->type);
    if (entry->kind != TA_IR_LOCAL_GET) return ta_ir_refine_all();
    uint32_t slot = ta_ir_refine_slot(state, entry->index);
    if (slot == UINT32_MAX) return ta_ir_refine_all();
    return state->types[(size_t)store * state->local_count + slot];
}

typedef struct {
    const ta_ir_node *entry;
    uint32_t count;
    uint32_t facts[3];
} ta_ir_refine_call;

static uint32_t ta_ir_refine_call_fact(const ta_ir *ir, const ta_ir_refine_call *call)
{
    const ta_ir_node *entry = call->entry;
    uint32_t left = call->count > 0 ? call->facts[0] : 0;
    uint32_t right = call->count > 1 ? call->facts[1] : 0;
    uint32_t number = ta_ir_refine_type(TA_NUMBER), boolean = ta_ir_refine_type(TA_BOOLEAN);
    uint32_t string = ta_ir_refine_type(TA_STRING);
    if (entry->index == TA_INTRINSIC_VALUE_ADD) {
        if (call->count != 2) return ta_ir_refine_all();
        if (left == string || right == string) return string;
        if (left == number && right == number) return number;
        return left == 0 || right == 0 ? 0 : ta_ir_refine_all();
    }
    if (entry->index == TA_INTRINSIC_VALUE_EQUAL || entry->index == TA_INTRINSIC_VALUE_LOOSE_EQUAL) {
        if (call->count != 2) return ta_ir_refine_all();
        if ((left == number && right == number) || (left == string && right == string)) return boolean;
        return left == 0 || right == 0 ? 0 : ta_ir_refine_all();
    }
    if (entry->index == TA_INTRINSIC_VALUE_NUMERIC_PLUS || entry->index == TA_INTRINSIC_VALUE_TO_NUMBER ||
        entry->index == TA_INTRINSIC_VALUE_TRUTH) {
        if (call->count != 1) return ta_ir_refine_all();
        uint32_t want = entry->index == TA_INTRINSIC_VALUE_TRUTH ? boolean : number;
        if (left == want) return want;
        return left == 0 ? 0 : ta_ir_refine_all();
    }
    if (entry->index == TA_INTRINSIC_STRING_PART_DEFAULT || entry->index == TA_INTRINSIC_STRING_PART_TEXT) {
        if (call->count != 1) return ta_ir_refine_all();
        if (left == 0) return 0;
        if (left == ta_ir_refine_type(TA_STRING) || left == ta_ir_refine_type(TA_NUMBER) ||
            left == ta_ir_refine_type(TA_BOOLEAN) || left == ta_ir_refine_type(TA_VOID) ||
            left == ta_ir_refine_type(TA_BIGINT)) return left;
        return ta_ir_refine_all();
    }
    if (entry->index == TA_INTRINSIC_VALUE_ARITHMETIC || entry->index == TA_INTRINSIC_VALUE_RELATIONAL) {
        if (call->count != 3) return ta_ir_refine_all();
        uint32_t first = entry->first, second = first ? ir->nodes[first].next : 0;
        uint32_t operation = second ? ir->nodes[second].next : 0;
        if (operation == 0 || ir->nodes[operation].kind != TA_IR_I32_CONST || ir->nodes[operation].next != 0)
            return ta_ir_refine_all();
        for (unsigned at = 0; at < sizeof ta_ir_scalar_operations / sizeof ta_ir_scalar_operations[0]; ++at)
            if (entry->index == ta_ir_scalar_operations[at].intrinsic &&
                ir->nodes[operation].bits == ta_ir_scalar_operations[at].operation) {
                if (left == number && right == number)
                    return ta_ir_refine_type(ta_ir_opcodes[ta_ir_scalar_operations[at].scalar].result);
                return left == 0 || right == 0 ? 0 : ta_ir_refine_all();
            }
        return ta_ir_refine_all();
    }
    return ta_ir_refine_all();
}

/* An assignment's RHS may derive a fact only from a pure subtree with direct operands. A write
 * inside the RHS could kill a read's fact before the assignment is reprocessed. */
static bool ta_ir_refine_pure(const ta_ir *ir, uint32_t root)
{
    uint32_t node = root;
    for (;;) {
        const ta_ir_node *entry = &ir->nodes[node];
        if (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE ||
            entry->kind == TA_IR_CALL_MULTI) return false;
        if (entry->first != 0) { node = entry->first; continue; }
        while (node != root && ir->nodes[node].next == 0) node = ir->nodes[node].parent;
        if (node == root) return true;
        node = ir->nodes[node].next;
    }
}

typedef struct { uint32_t taken, other; } ta_ir_arm_values;

/* A branch to the if label can supply a third value besides the two arm exits. */
static ta_ir_arm_values ta_ir_if_values(const ta_ir *ir, uint32_t node)
{
    uint32_t condition = ir->nodes[node].first;
    uint32_t consequent = condition ? ir->nodes[condition].next : 0;
    uint32_t alternative = consequent ? ir->nodes[consequent].next : 0;
    if (!alternative || ir->nodes[consequent].kind != TA_IR_THEN || ir->nodes[alternative].kind != TA_IR_ELSE ||
        ta_ir_has_target(ir, node, node)) return (ta_ir_arm_values){0};
    return (ta_ir_arm_values){ir->nodes[consequent].last, ir->nodes[alternative].last};
}

static uint32_t ta_ir_refine_value(const ta_ir_refinement *state, uint32_t root)
{
    const ta_ir *ir = state->flow->ir;
    if (root == 0 || root >= ir->count || !ta_ir_refine_pure(ir, root)) return ta_ir_refine_all();
    const ta_ir_node *entry = &ir->nodes[root];
    uint32_t store = state->flow->continuation[root];
    if (entry->type != TA_DYNAMIC || entry->kind == TA_IR_LOCAL_GET) return ta_ir_refine_operand_fact(state, root, store);
    if (entry->kind == TA_IR_IF) {
        ta_ir_arm_values arms = ta_ir_if_values(ir, root);
        return ta_ir_refine_operand_fact(state, arms.taken, store) | ta_ir_refine_operand_fact(state, arms.other, store);
    }
    if (entry->kind != TA_IR_CALL_INTRINSIC) return ta_ir_refine_all();
    ta_ir_refine_call call = {.entry = entry};
    for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
        if (call.count == 3) return ta_ir_refine_all();
        call.facts[call.count++] = ta_ir_refine_operand_fact(state, child, store);
    }
    return ta_ir_refine_call_fact(ir, &call);
}

/* Propagate to a fixed point without rewriting. Children have already executed at operation
 * points, so writes kill only after the RHS and exception paths retain precisely earlier writes. */
static bool ta_ir_refine_flow(ta_ir_refinement *state, uint32_t root, uint32_t *budget)
{
    ta_ir_flow *flow = state->flow;
    const ta_ir *ir = flow->ir;
    uint32_t locals = state->local_count, tested = state->tested_count;
    size_t points = flow->point_count;
    ta_zero(state->types, points * locals * sizeof *state->types);
    ta_zero(state->seen, points * sizeof *state->seen);
    if (tested != 0) ta_zero(state->aliases, points * tested * sizeof *state->aliases);
    for (uint32_t point = 0; point < flow->point_count; ++point) flow->points[point].live = 0;
    uint32_t count = 1;
    flow->work[0] = 3 * root;
    for (uint32_t slot = 0; slot < locals; ++slot)
        state->types[(size_t)(3 * root) * locals + slot] = ta_ir_refine_all();
    state->seen[3 * root] = 1;
    flow->points[3 * root].live = 1;
    while (count != 0) {
        if (*budget == 0) return false;
        --*budget;
        uint32_t point = flow->work[--count];
        flow->points[point].live = 0;
        const ta_ir_node *entry = &ir->nodes[point / 3];
        bool operation = point % 3 == 1;
        uint32_t base[TA_IR_REFINE_LOCALS];
        uint64_t alias_base[TA_IR_REFINE_LOCALS];
        for (uint32_t slot = 0; slot < locals; ++slot)
            base[slot] = state->types[(size_t)point * locals + slot];
        for (uint32_t alias = 0; alias < tested; ++alias)
            alias_base[alias] = state->aliases[(size_t)point * tested + alias];
        if (operation && (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE)) {
            uint32_t slot = ta_ir_refine_slot(state, entry->index);
            if (slot != UINT32_MAX) base[slot] = ta_ir_refine_value(state, entry->first);
            for (uint32_t alias = 0; alias < tested; ++alias) {
                uint32_t local = state->tested[alias];
                if (entry->index == local) alias_base[alias] = 0;
                else if (entry->index < TA_IR_REFINE_ALIASES) {
                    bool saved = entry->first != 0 && ta_ir_refine_typeof(ir, entry->first,
                        (ta_ir_refine_alias){.local = local, .bits = alias_base[alias]});
                    uint64_t bit = UINT64_C(1) << entry->index;
                    alias_base[alias] = saved ? alias_base[alias] | bit : alias_base[alias] & ~bit;
                }
            }
        }
        if (operation && entry->kind == TA_IR_CALL_MULTI) {
            for (uint32_t target = entry->first; target != 0; target = ir->nodes[target].next) {
                if (ir->nodes[target].kind != TA_IR_LOCAL_TARGET) continue;
                uint32_t local = ir->nodes[target].index;
                uint32_t slot = ta_ir_refine_slot(state, local);
                if (slot != UINT32_MAX) base[slot] = ta_ir_refine_all();
                for (uint32_t alias = 0; alias < tested; ++alias) {
                    if (state->tested[alias] == local) alias_base[alias] = 0;
                    else if (local < TA_IR_REFINE_ALIASES) alias_base[alias] &= ~(UINT64_C(1) << local);
                }
            }
        }
        bool branch = operation && (entry->kind == TA_IR_IF || entry->kind == TA_IR_BR_IF);
        uint32_t condition = branch ? (entry->kind == TA_IR_IF ? entry->first : entry->last) : 0;
        uint32_t taken = 0, other = 0;
        if (branch) {
            taken = entry->kind == TA_IR_IF ? 3 * ir->nodes[condition].next : ta_ir_flow_target(flow, entry->target);
            /* When both edges coincide neither outcome constrains the successor. */
            other = entry->kind == TA_IR_IF ?
                (ir->nodes[ir->nodes[condition].next].next ? 3 * ir->nodes[ir->nodes[condition].next].next : flow->continuation[point / 3]) :
                flow->continuation[point / 3];
        }
        for (uint32_t edge = flow->points[point].outgoing; edge != 0; edge = flow->edges[edge].outgoing) {
            uint32_t target = flow->edges[edge].target;
            bool first = !state->seen[target], changed = first;
            for (uint32_t slot = 0; slot < locals; ++slot) {
                uint32_t fact = base[slot];
                if (branch && taken != other && state->alias_slot[slot] != UINT8_MAX) {
                    uint32_t alias = state->alias_slot[slot];
                    fact &= ta_ir_refine_test(ir, (ta_ir_refine_condition){.node = condition,
                        .local = state->locals[slot], .aliases = alias_base[alias], .truth = target == taken});
                }
                uint32_t *cell = &state->types[(size_t)target * locals + slot];
                uint32_t joined = first ? fact : *cell | fact;
                if (joined != *cell) { *cell = joined; changed = true; }
            }
            for (uint32_t alias = 0; alias < tested; ++alias) {
                uint64_t *cell = &state->aliases[(size_t)target * tested + alias];
                uint64_t joined = first ? alias_base[alias] : *cell & alias_base[alias];
                if (joined != *cell) { *cell = joined; changed = true; }
            }
            if (first) { state->seen[target] = 1; changed = true; }
            if (changed && flow->points[target].live == 0) {
                flow->points[target].live = 1;
                flow->work[count++] = target;
            }
        }
    }
    return true;
}

static uint8_t ta_ir_refine_known(uint32_t types)
{
    if (types == (uint32_t)TA_IR_REFINE_ARRAY) return TA_ARRAY;
    if (types == (UINT32_C(1) << TA_NAME_NUMBER)) return TA_NUMBER;
    if (types == (UINT32_C(1) << TA_NAME_STRING)) return TA_STRING;
    if (types == (UINT32_C(1) << TA_NAME_BOOLEAN)) return TA_BOOLEAN;
    if (types == (UINT32_C(1) << TA_NAME_UNDEFINED)) return TA_VOID;
    if (types == (UINT32_C(1) << TA_NAME_BIGINT)) return TA_BIGINT;
    return TA_DYNAMIC;
}

/* Only operand proofs select scalar operations, never annotations or mutable property types.
 * Keep every value operand in order; only the constant runtime operation argument disappears.
 * Runtime TA_OP_* values are not IR opcode identities (nor the source operator enum). */
bool ta_ir_specialize_scalar(ta_ir *ir, uint32_t node, ta_ir_scalar_facts facts)
{
    ta_ir_node *entry = &ir->nodes[node];
    uint32_t left = entry->first;
    if (left == 0) return false;
    if (entry->kind == TA_IR_SEQUENCE) {
        uint8_t type = ir->nodes[entry->last].type;
        if (entry->type != TA_DYNAMIC || (type != TA_NUMBER && type != TA_BOOLEAN && type != TA_STRING)) return false;
        entry->type = type;
        return true;
    }
    uint32_t right = ir->nodes[left].next;
    if (entry->kind == TA_IR_UNARY && right == 0 && entry->type == ir->nodes[left].type &&
        ((entry->opcode == TA_IR_OP_F64_REINTERPRET_I64 && entry->type == TA_NUMBER) ||
         (entry->opcode == TA_IR_OP_I32_WRAP_I64 && ta_ir_representation(entry->type) == TA_BOOLEAN))) {
        entry->kind = TA_IR_SEQUENCE;
        return true;
    }
    if (entry->kind != TA_IR_CALL_INTRINSIC) return false;
    bool number = (entry->index == TA_INTRINSIC_VALUE_NUMERIC_PLUS || entry->index == TA_INTRINSIC_VALUE_TO_NUMBER) &&
        facts.left == TA_NUMBER;
    if (right == 0 && number) {
        entry->kind = TA_IR_SEQUENCE;
        entry->type = TA_NUMBER;
        return true;
    }
    if (right == 0) return false;
    if (ir->nodes[right].next == 0) {
        if (entry->index == TA_INTRINSIC_VALUE_ADD && facts.left == TA_STRING && facts.right == TA_STRING) {
            entry->index = TA_INTRINSIC_STRING_CONCAT;
            entry->type = TA_STRING;
            return true;
        }
        if ((entry->index == TA_INTRINSIC_VALUE_EQUAL || entry->index == TA_INTRINSIC_VALUE_LOOSE_EQUAL) &&
            facts.left == TA_STRING && facts.right == TA_STRING) {
            entry->index = TA_INTRINSIC_STRING_EQUAL;
            entry->type = TA_BOOLEAN;
            return true;
        }
        if ((entry->index == TA_INTRINSIC_VALUE_EQUAL || entry->index == TA_INTRINSIC_VALUE_LOOSE_EQUAL) &&
            facts.left == TA_BOOLEAN && facts.right == TA_BOOLEAN) {
            entry->kind = TA_IR_BINARY;
            entry->opcode = TA_IR_OP_I32_EQ;
            entry->type = TA_BOOLEAN;
            return true;
        }
    }
    if (facts.left != TA_NUMBER || facts.right != TA_NUMBER) return false;
    uint8_t opcode = 0;
    if (entry->index == TA_INTRINSIC_VALUE_ADD) opcode = TA_IR_OP_F64_ADD;
    else if (entry->index == TA_INTRINSIC_VALUE_EQUAL || entry->index == TA_INTRINSIC_VALUE_LOOSE_EQUAL) opcode = TA_IR_OP_F64_EQ;
    else if (entry->index == TA_INTRINSIC_VALUE_ARITHMETIC || entry->index == TA_INTRINSIC_VALUE_RELATIONAL) {
        uint32_t operation = ir->nodes[right].next;
        if (operation == 0 || ir->nodes[operation].kind != TA_IR_I32_CONST || ir->nodes[operation].next != 0) return false;
        for (unsigned at = 0; at < sizeof ta_ir_scalar_operations / sizeof ta_ir_scalar_operations[0]; ++at)
            if (entry->index == ta_ir_scalar_operations[at].intrinsic &&
                ir->nodes[operation].bits == ta_ir_scalar_operations[at].operation)
                opcode = ta_ir_scalar_operations[at].scalar;
        if (opcode == 0) return false;
        ir->nodes[right].next = 0;
        entry->last = right;
        ta_ir_clear_dead(ir, operation, 0);
    } else return false;
    if (ir->nodes[right].next != 0 || opcode == 0) return false;
    entry->kind = TA_IR_BINARY;
    entry->opcode = opcode;
    entry->type = ta_ir_opcodes[opcode].result;
    return true;
}

/* A marked scalar assertion whose value is already proven to have that scalar type is the scalar
 * itself: its check cannot fail, so the proven value (or its unboxed lane) replaces it. */
static bool ta_ir_refine_contract(ta_ir *ir, uint32_t node, const uint8_t *known)
{
    ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_SEQUENCE || entry->opcode != TA_IR_ASSERT_SCALAR_MARK || !entry->parent) return false;
    uint8_t want = entry->type;
    if (want != TA_NUMBER && want != TA_BOOLEAN && want != TA_STRING) return false;
    uint32_t first = entry->first;
    if (first == 0 || ir->nodes[first].kind != TA_IR_LOCAL_SET) return false;
    uint32_t value = ir->nodes[first].first;
    if (value == 0 || value >= ir->count || ir->nodes[value].next != 0) return false;
    uint8_t type = ir->nodes[value].type;
    if (type != TA_DYNAMIC) {
        if (type != want) return false;
        ta_ir_replace_link(ir, node, value);
        return true;
    }
    if (known[value] != want) return false;
    uint32_t unboxed = entry->last;
    if (unboxed == 0 || unboxed == value || unboxed == first) return false;
    const ta_ir_node *unbox = &ir->nodes[unboxed];
    uint8_t opcode = want == TA_NUMBER ? TA_IR_OP_F64_REINTERPRET_I64 : TA_IR_OP_I32_WRAP_I64;
    if (unbox->kind != TA_IR_UNARY || unbox->opcode != opcode || unbox->type != want) return false;
    uint32_t read = unbox->first;
    if (read == 0 || ir->nodes[read].next != 0 || ir->nodes[read].kind != TA_IR_LOCAL_GET ||
        ir->nodes[read].index != ir->nodes[first].index) return false;
    ta_ir_take_value(ir, first);
    ta_ir_replace_link(ir, read, value);
    ta_ir_replace_link(ir, node, unboxed);
    return true;
}

/* Only proven primitives bypass string_part: objects can execute guest code and symbols must
 * still throw for ToString. The value stays tagged; local declarations/reads never change lane. */
static bool ta_ir_refine_operation(ta_ir *ir, uint32_t node, uint8_t *known)
{
    ta_ir_node *entry = &ir->nodes[node];
    uint32_t left = entry->first, right = left ? ir->nodes[left].next : 0;
    /* A string's own length is a property of the primitive: no prototype lookup can replace it. */
    if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_VALUE_READ_FIELD &&
        known[left] == TA_STRING && right != 0 && ir->nodes[right].next == 0 &&
        ir->nodes[right].kind == TA_IR_I32_CONST && ir->nodes[right].type == TA_STRING &&
        (int32_t)(uint32_t)ir->nodes[right].bits == TA_FIELD_LENGTH) {
        ta_ir_node *key = &ir->nodes[right];
        ir->nodes[left].parent = right;
        ir->nodes[left].next = 0;
        *key = (ta_ir_node){.parent = node, .first = left, .last = left,
            .kind = TA_IR_CALL_INTRINSIC, .index = TA_INTRINSIC_STRING_LENGTH, .type = TA_BOOLEAN};
        *entry = (ta_ir_node){.parent = entry->parent, .next = entry->next, .first = right, .last = right,
            .kind = TA_IR_UNARY, .type = TA_NUMBER, .opcode = TA_IR_OP_F64_CONVERT_I32_U, .site = entry->site};
        known[right] = TA_BOOLEAN;
        known[node] = TA_NUMBER;
        return true;
    }
    bool changed = ta_ir_specialize_scalar(ir, node, (ta_ir_scalar_facts){known[left], known[right]});
    if (entry->type != TA_DYNAMIC) known[node] = entry->type;
    else if (entry->kind == TA_IR_CALL_INTRINSIC) {
        ta_ir_refine_call call = {.entry = entry};
        bool fits = true;
        for (uint32_t child = entry->first; child != 0; child = ir->nodes[child].next) {
            if (call.count == 3) { fits = false; break; }
            call.facts[call.count++] = known[child] ? ta_ir_refine_type(known[child]) : 0;
        }
        if (fits) known[node] = ta_ir_refine_known(ta_ir_refine_call_fact(ir, &call));
    } else if (entry->kind == TA_IR_IF) {
        ta_ir_arm_values arms = ta_ir_if_values(ir, node);
        if (arms.taken && arms.other) {
            uint8_t a = known[arms.taken], b = known[arms.other];
            if (a == b || a == TA_IR_NEVER) known[node] = b;
            else if (b == TA_IR_NEVER) known[node] = a;
        }
    }
    if (ta_ir_refine_contract(ir, node, known)) return true;
    if (entry->kind == TA_IR_SEQUENCE || entry->kind == TA_IR_LOCAL_TEE) {
        if (entry->type == TA_DYNAMIC && entry->last != 0) known[node] = known[entry->last];
        return changed;
    }
    if (entry->kind != TA_IR_CALL_INTRINSIC || left == 0) return changed;
    uint8_t type = known[left];
    if (right == 0 && (entry->index == TA_INTRINSIC_STRING_PART_DEFAULT || entry->index == TA_INTRINSIC_STRING_PART_TEXT) &&
        (type == TA_STRING || type == TA_NUMBER || type == TA_BOOLEAN || type == TA_VOID || type == TA_BIGINT || type == TA_NULL)) {
        entry->kind = TA_IR_SEQUENCE;
        known[node] = type;
        return true;
    }
    return changed;
}

static void ta_ir_refine_add_local(uint32_t *locals, uint32_t *count, uint32_t local)
{
    if (*count >= TA_IR_REFINE_LOCALS) return;
    for (uint32_t at = 0; at < *count; ++at)
        if (locals[at] == local) return;
    locals[(*count)++] = local;
}

static void ta_ir_refine_local_type(ta_function *function, uint32_t local, uint8_t type)
{
    uint32_t index = local - function->parameter_count;
    if (index < TA_INLINE_LOCAL_TYPES) function->local_types[index] = type;
    else if (function->more_local_types != NULL) function->more_local_types[index - TA_INLINE_LOCAL_TYPES] = type;
}

typedef struct {
    uint32_t node;
    uint8_t type;
} ta_ir_refine_truth;

/* Refinement changes node kinds and types and retypes locals after computing its flow facts.
 * Those changes can feed the same analysis (a sequence's last operation, or a retyped local
 * read by another sequence), so repeat while it changes, bounded by the caller's budget. */
static bool ta_ir_refine(ta_ir *ir, uint32_t root, uint32_t *budget)
{
    bool changed = false, converged = false;
    while (*budget != 0 && !ir->failed) {
        --*budget;
        uint32_t tested[TA_IR_REFINE_LOCALS], tested_count = 0;
        uint32_t dynamic[TA_IR_REFINE_LOCALS], dynamic_count = 0;
        uint32_t locals[TA_IR_REFINE_LOCALS], local_count = 0;
        uint8_t alias_slot[TA_IR_REFINE_LOCALS];
        bool applicable = false, publish = ir->deferred != NULL;
        for (uint32_t node = root; node != 0;) {
            const ta_ir_node *entry = &ir->nodes[node];
            uint32_t value = entry->first;
            if (entry->kind == TA_IR_CALL_INTRINSIC &&
                (entry->index == TA_INTRINSIC_VALUE_ADD || entry->index == TA_INTRINSIC_VALUE_ARITHMETIC ||
                    entry->index == TA_INTRINSIC_VALUE_RELATIONAL || entry->index == TA_INTRINSIC_VALUE_EQUAL ||
                    entry->index == TA_INTRINSIC_VALUE_LOOSE_EQUAL || entry->index == TA_INTRINSIC_VALUE_NUMERIC_PLUS ||
                    entry->index == TA_INTRINSIC_VALUE_TO_NUMBER || entry->index == TA_INTRINSIC_VALUE_TRUTH ||
                    entry->index == TA_INTRINSIC_VALUE_TYPEOF ||
                    entry->index == TA_INTRINSIC_STRING_PART_DEFAULT || entry->index == TA_INTRINSIC_STRING_PART_TEXT ||
                    entry->index == TA_INTRINSIC_STRING_CONCAT ||
                    (entry->index >= TA_INTRINSIC_STRING_JOIN_2 && entry->index <= TA_INTRINSIC_STRING_JOIN_8))) applicable = true;
            if (entry->kind == TA_IR_SEQUENCE && entry->opcode == TA_IR_ASSERT_SCALAR_MARK) applicable = true;
            if (ir->function != NULL && (entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) &&
                entry->variable == TA_DYNAMIC && (entry->index < ir->function->parameter_count ||
                    entry->index - ir->function->parameter_count < ir->function->local_count) &&
                entry->first != 0 && (ir->nodes[entry->first].type == TA_NUMBER ||
                    ir->nodes[entry->first].type == TA_STRING || ir->nodes[entry->first].type == TA_BOOLEAN)) applicable = true;
            uint32_t tested_node = entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_VALUE_TYPEOF ?
                value : ta_ir_refine_numeric_test(ir, node);
            if (tested_node != 0 && ir->nodes[tested_node].kind == TA_IR_LOCAL_GET && ir->nodes[tested_node].type == TA_DYNAMIC)
                ta_ir_refine_add_local(tested, &tested_count, ir->nodes[tested_node].index);
            if ((entry->kind == TA_IR_LOCAL_GET && entry->type == TA_DYNAMIC) ||
                ((entry->kind == TA_IR_LOCAL_SET || entry->kind == TA_IR_LOCAL_TEE) && entry->variable == TA_DYNAMIC))
                ta_ir_refine_add_local(dynamic, &dynamic_count, entry->index);
            if (value != 0) { node = value; continue; }
            while (node != root && ir->nodes[node].next == 0) node = ir->nodes[node].parent;
            node = node == root ? 0 : ir->nodes[node].next;
        }
        if (!applicable && !publish) {
            converged = true;
            break;
        }
        for (uint32_t at = 0; at < tested_count; ++at) ta_ir_refine_add_local(locals, &local_count, tested[at]);
        for (uint32_t at = 0; at < dynamic_count; ++at) ta_ir_refine_add_local(locals, &local_count, dynamic[at]);
        if (local_count == 0) {
            if (publish) ir->value_facts_count = 0;
            converged = true;
            break;
        }
        for (uint32_t slot = 0; slot < local_count; ++slot) {
            alias_slot[slot] = UINT8_MAX;
            for (uint32_t at = 0; at < tested_count; ++at)
                if (locals[slot] == tested[at]) alias_slot[slot] = (uint8_t)at;
        }
        bool storing = publish;
        if (publish && ir->value_facts_capacity < ir->count) {
            uint8_t *facts = ta_allocate(ir->arena, ir->count, _Alignof(uint8_t));
            if (facts == NULL) {
                storing = false;
                ir->value_facts_count = 0;
            } else {
                ir->value_facts = facts;
                ir->value_facts_capacity = ir->count;
            }
        }
        ta_ir_flow flow;
        if (!ta_ir_flow_begin(&flow, ir, root)) {
            if (publish) ir->value_facts_count = 0;
            converged = true;
            break;
        }
        ta_arena scratch = *ir->arena;
        scratch.spill = NULL;
        uint8_t *known = ta_ir_flow_array(&scratch, ir->count, sizeof *known);
        ta_ir_refinement state = {.flow = &flow, .locals = locals, .tested = tested, .alias_slot = alias_slot,
            .local_count = local_count, .tested_count = tested_count};
        bool fits = known != NULL && flow.point_count <= UINT32_MAX / local_count;
        if (fits && tested_count != 0) fits = flow.point_count <= UINT32_MAX / tested_count;
        if (fits) {
            state.types = ta_ir_flow_array(&scratch, flow.point_count * local_count, sizeof *state.types);
            if (tested_count != 0)
                state.aliases = ta_ir_flow_array(&scratch, flow.point_count * tested_count, sizeof *state.aliases);
            state.seen = ta_ir_flow_array(&scratch, flow.point_count, sizeof *state.seen);
        }
        if (!fits || state.types == NULL || state.seen == NULL || (tested_count != 0 && state.aliases == NULL)) {
            if (publish) ir->value_facts_count = 0;
            ta_ir_flow_end(&flow);
            converged = true;
            break;
        }
        uint32_t work = TA_IR_REFINE_WORK;
        if (!ta_ir_refine_flow(&state, root, &work)) {
            if (publish) ir->value_facts_count = 0;
            ta_ir_flow_end(&flow);
            converged = true;
            break;
        }
        uint8_t retype[TA_IR_REFINE_LOCALS] = {0};
        for (uint32_t slot = 0; slot < local_count; ++slot) {
            uint32_t local = locals[slot];
            if (local >= flow.local_count) continue;
            bool candidate = ir->function != NULL && local >= ir->function->parameter_count &&
                local - ir->function->parameter_count < ir->function->local_count &&
                ta_local_type(ir->function, local - ir->function->parameter_count) == TA_DYNAMIC &&
                !flow.unreachable[local] && flow.reads[local] && flow.stores[local] &&
                (flow.target_head == NULL || flow.target_head[local] == 0);
            uint8_t scalar = 0;
            for (uint32_t point = flow.reads[local]; point != 0; point = flow.points[point].next_use) {
                uint32_t types = state.types[(size_t)point * local_count + slot];
                known[point / 3] = ta_ir_refine_known(types);
                if (!candidate) continue;
                uint8_t value = known[point / 3];
                if ((value != TA_NUMBER && value != TA_STRING && value != TA_BOOLEAN) ||
                    (scalar != 0 && scalar != value)) candidate = false;
                else scalar = value;
            }
            if (candidate && scalar != 0) {
                uint32_t want = ta_ir_refine_type(scalar);
                for (uint32_t point = flow.stores[local]; point != 0; point = flow.points[point].next_use)
                    if (ta_ir_refine_value(&state, ir->nodes[point / 3].first) != want) { candidate = false; break; }
                if (candidate) retype[slot] = scalar;
            }
        }
        /* Reverse breadth-first order is bottom-up; children provide facts for their consumers.
         * No allocation is allowed while the graph and known array borrow the arena gap. */
        bool round_changed = false;
        for (uint32_t at = flow.count; at-- > 0;) round_changed |= ta_ir_refine_operation(ir, flow.order[at], known);
        if (storing) {
            ta_copy(ir->value_facts, known, ir->count);
            ir->value_facts_count = ir->count;
        }
        /* A private local whose every reachable write and read holds one scalar keeps that scalar's
         * representation. The representation pass inserts the box at any dynamic use. Parameters keep
         * the calling convention callers were lowered with; their reads still carry the flow facts. */
        if (ir->function != NULL) {
            for (uint32_t slot = 0; slot < local_count; ++slot) {
                uint8_t type = retype[slot];
                if (type == 0) continue;
                round_changed = true;
                uint32_t local = locals[slot];
                ta_ir_refine_local_type(ir->function, local, type);
                for (uint32_t point = flow.reads[local]; point != 0; point = flow.points[point].next_use)
                    ir->nodes[point / 3].type = type;
                for (uint32_t point = flow.stores[local]; point != 0; point = flow.points[point].next_use) {
                    ta_ir_node *entry = &ir->nodes[point / 3];
                    entry->variable = type;
                    if (entry->kind == TA_IR_LOCAL_TEE) entry->type = type;
                }
            }
        }
        /* Carry proven operand types to the existing truth consumer after the graph releases its
         * scratch. The fact is per operand, not per storage lane, so guarded parameters and field
         * temporaries keep their dynamic representation while their truth test becomes scalar. */
        ta_ir_refine_truth truths[TA_IR_REFINE_TRUTH];
        uint32_t truth_count = 0;
        for (uint32_t at = 0; at < flow.count; ++at) {
            uint32_t node = flow.order[at];
            const ta_ir_node *entry = &ir->nodes[node];
            if (entry->kind != TA_IR_CALL_INTRINSIC || entry->index != TA_INTRINSIC_VALUE_TRUTH) continue;
            uint32_t operand = entry->first;
            if (operand == 0 || ir->nodes[operand].next != 0) continue;
            uint8_t type = known[operand];
            if (type != TA_NUMBER && type != TA_STRING && type != TA_BOOLEAN && type != TA_VOID && type != TA_BIGINT) continue;
            if (truth_count < TA_IR_REFINE_TRUTH)
                truths[truth_count++] = (ta_ir_refine_truth){.node = node, .type = type};
        }
        ta_ir_flow_end(&flow);
        for (uint32_t at = 0; at < truth_count && !ir->failed; ++at) {
            uint32_t node = truths[at].node;
            if (node >= ir->count) continue;
            const ta_ir_node *entry = &ir->nodes[node];
            if (entry->kind != TA_IR_CALL_INTRINSIC || entry->index != TA_INTRINSIC_VALUE_TRUTH) continue;
            if (ta_ir_truth_simplify(ir, node, truths[at].type) != 0) round_changed = true;
        }
        if (!round_changed) {
            converged = true;
            break;
        }
        changed = true;
    }
    if (!converged && ir->deferred != NULL) ir->value_facts_count = 0;
    return changed;
}

/* ---- Truth tests decided inside their operand. ToBoolean (value_truth) of an if is the if with
 * the test in each arm, of a sequence the sequence with the test on its last value, and of a boxed
 * boolean or number the scalar's own test. In the tree a node's value has one consumer, its
 * parent, so the test is the only use of the value it consumes; an if that a branch leaves with
 * a value is left alone. ToBoolean calls nothing, so moving it changes no order and no effect. */

/* The types whose ToBoolean is exact without a runtime call (a never value has none to test). */
static bool ta_ir_truth_exact(uint8_t type)
{
    return type == TA_DYNAMIC || type == TA_BOOLEAN || type == TA_NUMBER || type == TA_STRING ||
        type == TA_BIGINT || type == TA_VOID || type == TA_IR_NEVER;
}

typedef struct {
    uint32_t node;
    uint8_t type;
} ta_ir_truth_operand;

/* ToBoolean of a detached value of an exact type, as a boolean; a boolean or a never value is itself. */
static uint32_t ta_ir_truth_of(ta_ir *ir, ta_ir_truth_operand value, uint32_t site)
{
    uint32_t node = value.node;
    switch (value.type) {
        case TA_DYNAMIC:
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TRUTH, .type = TA_BOOLEAN,
                .site = site, .arguments = {&node, 1}});
        case TA_NUMBER: /* abs(x) > 0 is false for NaN and for both zeros. */
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GT, .type = TA_BOOLEAN, .site = site,
                .left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_ABS, .type = TA_NUMBER, .site = site, .operand = node}),
                .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0, .site = site})});
        case TA_STRING:
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_LENGTH, .type = TA_BOOLEAN,
                .site = site, .arguments = {&node, 1}});
        case TA_BIGINT:
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BIGINT_NONZERO, .type = TA_BOOLEAN,
                .site = site, .arguments = {&node, 1}});
        case TA_VOID: {
            uint32_t falsity = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN, .site = site});
            return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .site = site, .body = {(uint32_t[]){node, falsity}, 2}});
        }
        default: return node;
    }
}

/* A container's last child, its value, replaced by the value's truth. */
static void ta_ir_truth_last(ta_ir *ir, uint32_t container, uint32_t site)
{
    uint32_t value = ir->nodes[container].last, previous = 0;
    if (ir->nodes[value].type == TA_BOOLEAN || ir->nodes[value].type == TA_IR_NEVER) return;
    for (uint32_t child = ir->nodes[container].first; child != value; child = ir->nodes[child].next) previous = child;
    if (previous != 0) ir->nodes[previous].next = 0;
    else ir->nodes[container].first = 0;
    ir->nodes[container].last = previous;
    ir->nodes[value].parent = 0;
    ta_ir_attach(ir, container, ta_ir_truth_of(ir, (ta_ir_truth_operand){value, ir->nodes[value].type}, site));
}

/* The scalar a box holds when its truth is the scalar's own: box_handle's i64.or of a boolean's
 * extended word and the boolean tag, or box_number's value_number. 0 for anything else. */
static uint32_t ta_ir_truth_payload(const ta_ir *ir, uint32_t box)
{
    const ta_ir_node *entry = &ir->nodes[box];
    uint32_t first = entry->first, second = first != 0 ? ir->nodes[first].next : 0;
    if (entry->kind == TA_IR_CALL_INTRINSIC && entry->index == TA_INTRINSIC_VALUE_NUMBER && first != 0 && second == 0 &&
        ir->nodes[first].type == TA_NUMBER) return first;
    if (entry->kind != TA_IR_BINARY || entry->opcode != TA_IR_OP_I64_OR || second == 0 || ir->nodes[second].next != 0) return 0;
    const ta_ir_node *word = &ir->nodes[first], *tag = &ir->nodes[second];
    if (word->kind != TA_IR_UNARY || word->opcode != TA_IR_OP_I64_EXTEND_I32_U || word->first == 0 || ir->nodes[word->first].next != 0 ||
        tag->kind != TA_IR_I64_CONST || tag->bits != ta_tag_prefix(TA_BOOLEAN) || ir->nodes[word->first].type != TA_BOOLEAN) return 0;
    return word->first;
}

/* ToBoolean of a tagged constant, 0 or 1; -1 for a handle, which only the runtime reads. */
static int32_t ta_ir_truth_constant(uint64_t bits)
{
    uint8_t kind = ta_tag_kind(bits);
    uint32_t payload = (uint32_t)bits;
    if (kind == TA_NUMBER) {
        double number = ((ta_binary64){.bits = bits}).number;
        return number != 0 && number == number;
    }
    if (kind == TA_BOOLEAN && payload <= 1u) return (int32_t)payload;
    if ((kind == TA_VOID || kind == TA_NULL) && payload == 0u) return 0;
    return -1;
}

/* An if of a value whose arms both end in a value of an exact type, and that no branch leaves. */
static bool ta_ir_truth_if(const ta_ir *ir, uint32_t node)
{
    ta_ir_arm_values arms = ta_ir_if_values(ir, node);
    return arms.taken && arms.other && ta_ir_truth_exact(ir->nodes[arms.taken].type) && ta_ir_truth_exact(ir->nodes[arms.other].type);
}

/* The test's simpler form, linked in its place, or 0 when it has none. known carries a flow
 * type for an operand whose storage stays dynamic; 0 uses the node's own type. */
static uint32_t ta_ir_truth_simplify(ta_ir *ir, uint32_t test, uint8_t known)
{
    uint32_t value = ir->nodes[test].first, site = ir->nodes[test].site;
    if (ir->nodes[test].parent == 0 || value == 0 || ir->nodes[value].next != 0) return 0;
    uint8_t type = known != 0 ? known : ir->nodes[value].type;
    uint8_t kind = ir->nodes[value].kind;
    uint32_t result = value;
    bool structural = false;
    if (type == TA_DYNAMIC) {
        if (kind == TA_IR_SEQUENCE) {
            uint32_t last = ir->nodes[value].last;
            if (last == 0 || !ta_ir_truth_exact(ir->nodes[last].type)) return 0;
            structural = true;
        } else if (kind == TA_IR_IF) {
            if (!ta_ir_truth_if(ir, value)) return 0;
            structural = true;
        } else if (kind == TA_IR_I64_CONST) {
            int32_t truth = ta_ir_truth_constant(ir->nodes[value].bits);
            if (truth < 0) return 0;
            result = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = truth, .type = TA_BOOLEAN, .site = site});
        } else {
            uint32_t payload = ta_ir_truth_payload(ir, value);
            if (payload == 0) return 0;
            uint32_t holder = ir->nodes[payload].parent;
            ir->nodes[holder].first = ir->nodes[holder].last = 0;
            ir->nodes[payload].parent = 0;
            result = ta_ir_truth_of(ir, (ta_ir_truth_operand){payload, ir->nodes[payload].type}, site);
        }
    } else if (ta_ir_truth_exact(type)) {
        if (type == TA_BOOLEAN || type == TA_IR_NEVER) result = value;
        else {
            ir->nodes[test].first = ir->nodes[test].last = 0;
            ir->nodes[value].parent = 0;
            result = ta_ir_truth_of(ir, (ta_ir_truth_operand){value, type}, site);
        }
    } else return 0;
    if (ir->failed || result == 0) return 0;
    if (result == value) {
        ir->nodes[test].first = ir->nodes[test].last = 0;
        ir->nodes[value].parent = 0;
    }
    ta_ir_replace_link(ir, test, result);
    if (result != value) return result;
    if (structural) {
        if (kind == TA_IR_IF) {
            uint32_t consequent = ir->nodes[ir->nodes[value].first].next, alternative = ir->nodes[consequent].next;
            ta_ir_truth_last(ir, consequent, site);
            ta_ir_truth_last(ir, alternative, site);
            ir->nodes[consequent].type = ir->nodes[alternative].type = TA_BOOLEAN;
        } else ta_ir_truth_last(ir, value, site);
        ir->nodes[value].type = TA_BOOLEAN;
    }
    return ir->failed ? 0 : value;
}

/* Walks the tree once in document order; a simplified test is visited again in its new form, and
 * the tests it pushed into arms and sequences are reached below it. */
static bool ta_ir_truth_tests(ta_ir *ir, uint32_t root)
{
    bool changed = false;
    for (uint32_t at = root; at != 0 && !ir->failed;) {
        if (ir->nodes[at].kind == TA_IR_CALL_INTRINSIC && ir->nodes[at].index == TA_INTRINSIC_VALUE_TRUTH) {
            uint32_t simpler = ta_ir_truth_simplify(ir, at, 0);
            if (simpler != 0) {
                changed = true;
                at = simpler;
                continue;
            }
        }
        if (ir->nodes[at].first != 0) {
            at = ir->nodes[at].first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    return changed;
}

/* A local set whose value can move to the single read in the immediately following statement
 * of the same sequence: the read is the first evaluated operand, or a later operand whose
 * preceding operands are pure, non-trapping trees that the value cannot observe or change. */
enum { TA_IR_LOCAL_USE_LIMIT = 2 };

typedef struct {
    uint8_t *reads, *writes;
    uint32_t *stores, *gets;
    uint32_t count;
} ta_ir_local_uses;

static void ta_ir_count_locals(const ta_ir *ir, uint32_t root, ta_ir_local_uses uses)
{
    for (uint32_t at = root; at != 0;) {
        const ta_ir_node *node = &ir->nodes[at];
        if (node->index < uses.count) {
            if (node->kind == TA_IR_LOCAL_GET) {
                if (uses.reads[node->index] == 0) uses.gets[node->index] = at;
                if (uses.reads[node->index] < TA_IR_LOCAL_USE_LIMIT) ++uses.reads[node->index];
            } else if (node->kind == TA_IR_LOCAL_SET || node->kind == TA_IR_LOCAL_TEE) {
                if (uses.writes[node->index] < TA_IR_LOCAL_USE_LIMIT) ++uses.writes[node->index];
                if (uses.stores[node->index] == 0) uses.stores[node->index] = at;
            } else if (node->kind == TA_IR_LOCAL_TARGET) {
                if (uses.writes[node->index] < TA_IR_LOCAL_USE_LIMIT) ++uses.writes[node->index];
            }
        }
        if (node->first != 0) { at = node->first; continue; }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
}

/* Kinds whose children are operands, evaluated in order before the operation or transfer.
 * An if's arms and a br_table's cases are control flow, not operands. */
static bool ta_ir_operand_kind(uint8_t kind)
{
    switch (kind) {
    case TA_IR_RETURN: case TA_IR_RETURN_MULTI: case TA_IR_THROW: case TA_IR_LOCAL_SET: case TA_IR_LOCAL_TEE:
    case TA_IR_GLOBAL_SET: case TA_IR_DROP: case TA_IR_BR: case TA_IR_BR_IF:
    case TA_IR_BR_TABLE: case TA_IR_IF: case TA_IR_CALL_INTRINSIC:
    case TA_IR_CALL_DEFINITION: case TA_IR_CALL_INDIRECT: case TA_IR_UNARY:
    case TA_IR_BINARY: case TA_IR_LOAD:
        return true;
    default:
        return false;
    }
}

static bool ta_ir_operand_child(const ta_ir *ir, uint32_t node, uint32_t child)
{
    uint8_t kind = ir->nodes[node].kind;
    if (!ta_ir_operand_kind(kind)) return false;
    return (kind != TA_IR_IF && kind != TA_IR_BR_TABLE) || ir->nodes[node].first == child;
}

static uint32_t ta_ir_next_sequence_statement(const ta_ir *ir, uint32_t set)
{
    uint32_t current = set;
    for (;;) {
        uint32_t parent = ir->nodes[current].parent;
        if (parent == 0 || ir->nodes[parent].kind != TA_IR_SEQUENCE) return 0;
        if (ir->nodes[parent].type != TA_VOID && ir->nodes[parent].type != TA_IR_NEVER) return 0;
        if (ir->nodes[current].next != 0) return ir->nodes[current].next;
        current = parent;
    }
}

/* Moving into the first operand preserves order. Otherwise both sides of the exchange must
 * be pure: in particular the moved value cannot write a local an earlier operand reads. */
static bool ta_ir_can_forward(const ta_ir *ir, uint32_t set, uint32_t get)
{
    uint32_t statement = ta_ir_next_sequence_statement(ir, set);
    if (statement == 0) return false;
    bool crossed = false;
    for (uint32_t at = get; at != statement; at = ir->nodes[at].parent) {
        uint32_t parent = ir->nodes[at].parent;
        if (parent == 0 || !ta_ir_operand_child(ir, parent, at)) return false;
        for (uint32_t sibling = ir->nodes[parent].first; sibling != at; sibling = ir->nodes[sibling].next) {
            if (!ta_ir_is_pure_tree(ir, sibling)) return false;
            crossed = true;
        }
    }
    return !crossed || ta_ir_is_pure_tree(ir, ir->nodes[set].first);
}

static void ta_ir_stack_locals(ta_ir *ir, uint32_t root)
{
    if (!ir->function || !ir->function->local_count) return;
    uint32_t count = ir->function->parameter_count + ir->function->local_count;
    ta_arena scratch = *ir->arena;
    scratch.spill = NULL;
    ta_ir_local_uses uses = {.count = count};
    uses.reads = ta_ir_flow_array(&scratch, count, sizeof *uses.reads);
    uses.writes = ta_ir_flow_array(&scratch, count, sizeof *uses.writes);
    uses.stores = ta_ir_flow_array(&scratch, count, sizeof *uses.stores);
    uses.gets = ta_ir_flow_array(&scratch, count, sizeof *uses.gets);
    if (uses.reads == NULL || uses.writes == NULL || uses.stores == NULL || uses.gets == NULL) return;
    ta_ir_count_locals(ir, root, uses);
    for (uint32_t slot = ir->function->parameter_count; slot < count; ++slot) {
        uint32_t set = uses.stores[slot];
        if (uses.reads[slot] != 1 || uses.writes[slot] != 1 || set == 0) continue;
        const ta_ir_node *store = &ir->nodes[set];
        if (store->kind != TA_IR_LOCAL_SET || store->index != slot || store->site != 0) continue;
        uint32_t value = store->first;
        if (value == 0 || ir->nodes[value].next != 0) continue;
        uint32_t get = uses.gets[slot];
        if (get == 0 || ir->nodes[get].site != 0 || !ta_ir_can_forward(ir, set, get)) continue;
        uint8_t type = ir->nodes[value].type;
        if (type == TA_VOID || type == TA_IR_NEVER || type != ir->nodes[get].type) continue;
        value = ta_ir_take_value(ir, set);
        ta_ir_replace_link(ir, get, value);
        ir->nodes[set].kind = TA_IR_SEQUENCE;
        ir->nodes[set].type = TA_VOID;
    }
}

/* ---- Synchronous for-of expansion after fact convergence. Lowering keeps the generic protocol
 * and records the nodes it built. After calls, aliases and field facts settle, a proven array
 * source gets the checked contract and, on WebAssembly where the native step avoids the general
 * protocol, the array fast path; bytecode keeps its compact iter_step operation. Unknown sources
 * stay entirely generic. The expansion runs once, before representation and emission. */

typedef struct {
    ta_ir *ir;
    const ta_ir_deferred *loop;
} ta_ir_for_of;

static uint32_t ta_ir_for_of_source_store(const ta_ir *ir, const ta_ir_deferred *loop)
{
    if (loop->source_store != 0 && loop->source_store < ir->count &&
        ir->nodes[loop->source_store].kind == TA_IR_LOCAL_SET) return loop->source_store;
    if (loop->start == 0 || loop->start >= ir->count || ir->nodes[loop->start].kind != TA_IR_SEQUENCE) return 0;
    for (uint32_t child = ir->nodes[loop->start].first; child != 0; child = ir->nodes[child].next)
        if (ir->nodes[child].kind == TA_IR_LOCAL_SET && ir->nodes[child].index == loop->source) return child;
    return 0;
}

static uint32_t ta_ir_for_of_get(ta_ir_for_of *state, uint32_t slot, uint8_t type)
{
    return ta_ir_local_get(state->ir, (ta_ir_local_get_fields){.local = slot, .type = type});
}

static uint32_t ta_ir_for_of_set(ta_ir_for_of *state, uint32_t slot, uint32_t value)
{
    ta_ir *ir = state->ir;
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = ir->nodes[value].type, .value = value});
}

static uint32_t ta_ir_for_of_integer(ta_ir *ir, int32_t value, uint8_t type)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = type});
}

static uint32_t ta_ir_for_of_guard(ta_ir_for_of *state)
{
    ta_ir *ir = state->ir;
    uint32_t arguments[] = {ta_ir_for_of_get(state, state->loop->source, TA_DYNAMIC),
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_ITER_ARRAY_CHECK, .type = TA_BOOLEAN})};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ITER_MAKE,
        .type = TA_BOOLEAN, .arguments = {arguments, 2}});
}

/* Bytecode's compact path opens its built-in iterator with iter_make(TA_ITER_FOR_OF), which already
 * checks the native array iterator. Its contract check is the existing tag guard and trap, so a
 * violated annotation traps without an intrinsic call or a repeated identity lookup. */
static uint32_t ta_ir_for_of_array_check(ta_ir_for_of *state)
{
    ta_ir *ir = state->ir;
    uint32_t source = ta_ir_for_of_get(state, state->loop->source, TA_DYNAMIC);
    uint32_t guard = ta_ir_tag_guard(ir, source, TA_ARRAY);
    uint32_t wrong = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = guard});
    uint32_t trap = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = wrong,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&trap, 1}})});
}

static uint32_t ta_ir_for_of_start_choose(ta_ir_for_of *state, uint32_t guard)
{
    ta_ir *ir = state->ir;
    const ta_ir_deferred *loop = state->loop;
    uint32_t fast_setup[] = {
        ta_ir_for_of_set(state, loop->index, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->cursor, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, 0, TA_ITERATOR)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->builtin, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, 0, TA_ITERATOR)})};
    /* The guard's false arm follows the user protocol; open it here so the shared step never has to. */
    uint32_t method_read = ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = loop->source,
        .kind = TA_SYMBOL, .key = TA_WELL_KNOWN_ITERATOR});
    uint32_t open_method = ta_ir_for_of_set(state, loop->method, method_read);
    uint32_t source_iterator = ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){
        .receiver = loop->source, .method = loop->method});
    uint32_t require_arguments[] = {source_iterator};
    uint32_t required = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REQUIRE_OBJECT,
        .type = TA_DYNAMIC, .arguments = {require_arguments, 1}});
    uint32_t open_iterator = ta_ir_for_of_set(state, loop->iterator, required);
    uint32_t next_read = ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = loop->iterator,
        .kind = TA_STRING, .key = TA_FIELD_NEXT});
    uint32_t open_next = ta_ir_for_of_set(state, loop->method, next_read);
    uint32_t slow_setup[] = {
        ta_ir_for_of_set(state, loop->index, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = -1})),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->cursor, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, 0, TA_ITERATOR)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->builtin, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, 0, TA_ITERATOR)}),
        open_method,
        open_iterator,
        open_next};
    uint32_t consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {fast_setup, 3}});
    uint32_t alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {slow_setup, 6}});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = guard,
        .consequent = consequent, .alternative = alternative});
}

static uint32_t ta_ir_for_of_step_choose(ta_ir_for_of *state, uint32_t fallback)
{
    ta_ir *ir = state->ir;
    const ta_ir_deferred *loop = state->loop;
    uint32_t length_arguments[] = {ta_ir_for_of_get(state, loop->source, TA_DYNAMIC)};
    uint32_t length = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_LENGTH,
        .type = TA_NUMBER, .arguments = {length_arguments, 1}});
    uint32_t exhausted = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GE, .type = TA_BOOLEAN,
        .left = ta_ir_for_of_get(state, loop->index, TA_NUMBER), .right = length});
    uint32_t done_steps[] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->cursor, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, 0, TA_ITERATOR)}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = loop->exit})};
    uint32_t read_arguments[] = {ta_ir_for_of_get(state, loop->source, TA_DYNAMIC),
        ta_ir_for_of_get(state, loop->index, TA_NUMBER)};
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_READ,
        .type = TA_DYNAMIC, .arguments = {read_arguments, 2}});
    uint32_t next = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD, .type = TA_NUMBER,
        .left = ta_ir_for_of_get(state, loop->index, TA_NUMBER),
        .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})});
    uint32_t fast_steps[] = {
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = exhausted,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {done_steps, 2}})}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->cursor, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, TA_TREE_OF_STEPPING, TA_ITERATOR)}),
        ta_ir_for_of_set(state, loop->value, read),
        ta_ir_for_of_set(state, loop->index, next),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->cursor, .variable = TA_ITERATOR,
            .value = ta_ir_for_of_integer(ir, TA_TREE_OF_INSIDE, TA_ITERATOR)})};
    uint32_t fast = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GE, .type = TA_BOOLEAN,
        .left = ta_ir_for_of_get(state, loop->index, TA_NUMBER),
        .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})});
    uint32_t consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {fast_steps, 5}});
    uint32_t alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&fallback, 1}});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = fast,
        .consequent = consequent, .alternative = alternative});
}

static uint32_t ta_ir_for_of_close_prepare(ta_ir_for_of *state)
{
    ta_ir *ir = state->ir;
    const ta_ir_deferred *loop = state->loop;
    uint32_t arguments[] = {ta_ir_for_of_get(state, loop->source, TA_DYNAMIC),
        ta_ir_for_of_get(state, loop->index, TA_NUMBER)};
    uint32_t made = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_ITERATOR_AT,
        .type = TA_ITERATOR, .arguments = {arguments, 2}});
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->iterator, .variable = TA_DYNAMIC,
        .value = ta_ir_box(ir, made, 0)});
    uint32_t fast = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GE, .type = TA_BOOLEAN,
        .left = ta_ir_for_of_get(state, loop->index, TA_NUMBER),
        .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = fast,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&set, 1}})});
}

/* The wasm fast path sets builtin to zero, so its close preparation builds the iterator itself. */
static void ta_ir_for_of_close_drop_iterator(ta_ir *ir, uint32_t prepare)
{
    if (prepare == 0 || prepare >= ir->count) return;
    uint32_t parent = ir->nodes[prepare].parent, next = ir->nodes[prepare].next;
    if (parent == 0 || parent >= ir->count || ir->nodes[parent].kind != TA_IR_SEQUENCE ||
        ir->nodes[parent].first != prepare || next == 0) return;
    ir->nodes[parent].first = next;
    ir->nodes[next].parent = parent;
    ir->nodes[prepare].parent = ir->nodes[prepare].next = 0;
    ta_ir_clear_dead(ir, prepare, 0);
}

static bool ta_ir_for_of_close_prepend(ta_ir_for_of *state, uint32_t close)
{
    ta_ir *ir = state->ir;
    if (close == 0 || close >= ir->count || ir->nodes[close].kind != TA_IR_SEQUENCE) return false;
    uint32_t prepare = ta_ir_for_of_close_prepare(state);
    if (prepare == 0) return false;
    uint32_t first = ir->nodes[close].first;
    ir->nodes[prepare].parent = close;
    ir->nodes[prepare].next = first;
    if (first != 0) ir->nodes[first].parent = close;
    else ir->nodes[close].last = prepare;
    ir->nodes[close].first = prepare;
    return !ir->failed;
}

static bool ta_ir_for_of_start_setup(ta_ir_for_of *state, uint32_t source_store, uint32_t setup)
{
    ta_ir *ir = state->ir;
    uint32_t start = state->loop->start;
    if (start == 0 || start >= ir->count || ir->nodes[start].kind != TA_IR_SEQUENCE ||
        ir->nodes[start].first != source_store) return false;
    uint32_t old = ir->nodes[source_store].next;
    if (old != 0) {
        ir->nodes[source_store].next = 0;
        ir->nodes[start].last = source_store;
        for (uint32_t at = old; at != 0;) {
            uint32_t next = ir->nodes[at].next;
            ta_ir_clear_dead(ir, at, 0);
            at = next;
        }
    }
    ta_ir_attach(ir, start, setup);
    return !ir->failed;
}

static bool ta_ir_for_of_step_expand(ta_ir_for_of *state, uint32_t fallback)
{
    ta_ir *ir = state->ir;
    uint32_t step = state->loop->step;
    if (step == 0 || step >= ir->count || ir->nodes[step].kind != TA_IR_SEQUENCE ||
        ir->nodes[step].first != fallback) return false;
    uint32_t binding = ir->nodes[fallback].next;
    ir->nodes[fallback].parent = 0;
    ir->nodes[fallback].next = 0;
    if (binding != 0) {
        ir->nodes[step].first = binding;
        ir->nodes[binding].parent = step;
    } else ir->nodes[step].first = ir->nodes[step].last = 0;
    uint32_t choose = ta_ir_for_of_step_choose(state, fallback);
    if (choose == 0 || ir->failed) return false;
    ir->nodes[choose].parent = step;
    ir->nodes[choose].next = binding;
    if (binding != 0) ir->nodes[binding].parent = step;
    else ir->nodes[step].last = choose;
    ir->nodes[step].first = choose;
    return true;
}

static uint8_t ta_ir_for_of_value_type(const ta_ir *ir, uint32_t node)
{
    if (node == 0 || node >= ir->count) return TA_DYNAMIC;
    if (ir->value_facts != NULL && node < ir->value_facts_count && ir->value_facts[node] != 0)
        return ir->value_facts[node];
    return ir->nodes[node].type;
}

static bool ta_ir_for_of_reads(const ta_ir *ir, uint32_t root, uint32_t local)
{
    for (uint32_t at = root; at != 0;) {
        if (ir->nodes[at].kind == TA_IR_LOCAL_GET && ir->nodes[at].index == local) return true;
        if (ir->nodes[at].first != 0) {
            at = ir->nodes[at].first;
            continue;
        }
        while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == root ? 0 : ir->nodes[at].next;
    }
    return false;
}

static uint32_t ta_ir_for_of_bounded_step(ta_ir *ir, const ta_ir_deferred *loop, uint32_t count)
{
    uint32_t index = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = loop->index, .type = TA_NUMBER});
    uint32_t limit = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)count});
    uint32_t exhausted = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_GE, .type = TA_BOOLEAN,
        .left = index, .right = limit});
    uint32_t leave = ta_ir_br(ir, (ta_ir_br_fields){.label = loop->exit});
    uint32_t leave_then = ta_ir_then(ir, (ta_ir_then_fields){.body = {&leave, 1}});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = exhausted, .consequent = leave_then});
}

static uint32_t ta_ir_for_of_index_start(ta_ir *ir, const ta_ir_deferred *loop)
{
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->index, .variable = TA_NUMBER,
        .value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})});
}

static uint32_t ta_ir_for_of_cursor_start(ta_ir *ir, const ta_ir_deferred *loop)
{
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->cursor, .variable = TA_ITERATOR,
        .value = ta_ir_for_of_integer(ir, 0, TA_ITERATOR)});
}

static uint32_t ta_ir_for_of_increment(ta_ir *ir, uint32_t index)
{
    uint32_t value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index, .type = TA_NUMBER});
    uint32_t next = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD, .type = TA_NUMBER,
        .left = value, .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})});
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = index, .variable = TA_NUMBER, .value = next});
}

typedef struct {
    ta_ir *ir;
    uint32_t *map;
    uint32_t count;
} ta_ir_for_of_clone;

/* Clones the sibling list starting at first into a detached void sequence. map holds the clone of
 * each original node in the list's subtrees; labels inside a cloned subtree follow the clone and
 * labels outside keep their original target. */
static uint32_t ta_ir_for_of_clone_list(ta_ir_for_of_clone *clone, uint32_t first)
{
    ta_ir *ir = clone->ir;
    uint32_t count = 0;
    for (uint32_t root = first; root != 0; root = ir->nodes[root].next) {
        for (uint32_t at = root; at != 0;) {
            if (count >= UINT32_MAX - 1) return 0;
            ++count;
            if (ir->nodes[at].first != 0) {
                at = ir->nodes[at].first;
                continue;
            }
            while (at != root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
            at = at == root ? 0 : ir->nodes[at].next;
        }
    }
    if (!ta_ir_reserve(ir, count + 1)) return 0;
    ta_arena scratch = *ir->arena;
    scratch.spill = NULL;
    uint32_t *order = count == 0 ? NULL :
        ta_allocate(&scratch, (size_t)count * sizeof *order, _Alignof(uint32_t));
    if (count != 0 && order == NULL) return 0;
    uint32_t filled = 0;
    for (uint32_t root = first; root != 0; root = ir->nodes[root].next) {
        for (uint32_t node = root; node != 0;) {
            order[filled++] = node;
            if (ir->nodes[node].first != 0) {
                node = ir->nodes[node].first;
                continue;
            }
            while (node != root && ir->nodes[node].next == 0) node = ir->nodes[node].parent;
            node = node == root ? 0 : ir->nodes[node].next;
        }
    }
    uint32_t list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (list == 0) return 0;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t original = order[index];
        ta_ir_node copy = ir->nodes[original];
        copy.parent = copy.first = copy.last = copy.next = 0;
        uint32_t made = ta_ir_add(ir, copy);
        if (made == 0) return 0;
        ir->nodes[made].type = copy.type;
        clone->map[original] = made;
    }
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t original = order[index], made = clone->map[original];
        uint8_t kind = ir->nodes[made].kind;
        if (kind == TA_IR_BR || kind == TA_IR_BR_IF || kind == TA_IR_CASE || kind == TA_IR_TRY_TABLE) {
            uint32_t target = ir->nodes[made].target;
            if (target != 0 && target < clone->count && clone->map[target] != 0)
                ir->nodes[made].target = clone->map[target];
        }
        for (uint32_t child = ir->nodes[original].first; child != 0; child = ir->nodes[child].next) {
            uint32_t mapped = child < clone->count ? clone->map[child] : 0;
            if (mapped == 0) return 0;
            ta_ir_attach(ir, made, mapped);
            if (ir->failed) return 0;
        }
    }
    for (uint32_t root = first; root != 0; root = ir->nodes[root].next) {
        uint32_t mapped = root < clone->count ? clone->map[root] : 0;
        if (mapped == 0) return 0;
        ta_ir_attach(ir, list, mapped);
        if (ir->failed) return 0;
    }
    return list;
}

typedef struct {
    uint32_t slot, fast, slow;
} ta_ir_for_of_choice;

static uint32_t ta_ir_for_of_choose(ta_ir *ir, const ta_ir_for_of_choice *choose)
{
    uint32_t fast = choose->fast, slow = choose->slow;
    uint32_t get = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = choose->slot, .type = TA_BOOLEAN});
    uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){.body = {&fast, 1}});
    uint32_t otherwise = ta_ir_else(ir, (ta_ir_else_fields){.body = {&slow, 1}});
    return get == 0 || then == 0 || otherwise == 0 ? 0 :
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = get, .consequent = then, .alternative = otherwise});
}

typedef struct {
    ta_ir *ir;
    uint32_t root, from, to;
} ta_ir_for_of_retarget;

/* A cloned slow body's continue branches still name the original loop's continue block; point
 * them at the slow loop's own continue block. Other labels stay where they were. */
static void ta_ir_for_of_retarget_links(ta_ir_for_of_retarget request)
{
    ta_ir *ir = request.ir;
    for (uint32_t at = request.root; at != 0;) {
        ta_ir_node *entry = &ir->nodes[at];
        if ((entry->kind == TA_IR_BR || entry->kind == TA_IR_BR_IF ||
             entry->kind == TA_IR_CASE || entry->kind == TA_IR_TRY_TABLE) &&
            entry->target == request.from) entry->target = request.to;
        if (entry->first != 0) {
            at = entry->first;
            continue;
        }
        while (at != request.root && ir->nodes[at].next == 0) at = ir->nodes[at].parent;
        at = at == request.root ? 0 : ir->nodes[at].next;
    }
}

static bool ta_ir_for_of_local_has(const ta_function *function, uint32_t local, uint8_t type)
{
    return function != NULL && local >= function->parameter_count &&
        local < function->parameter_count + function->local_count &&
        ta_local_type(function, local - function->parameter_count) == type;
}

static bool ta_ir_for_of_descriptor_ready(const ta_ir *ir, const ta_ir_deferred *loop)
{
    if (loop->claimed || loop->loop == 0 || loop->body == 0 || loop->start == 0 || loop->step == 0 ||
        loop->fallback == 0 || loop->source_store == 0 || loop->exit == 0) return false;
    if (loop->loop >= ir->count || loop->body >= ir->count || loop->start >= ir->count ||
        loop->step >= ir->count || loop->fallback >= ir->count || loop->source_store >= ir->count ||
        loop->exit >= ir->count) return false;
    if (ir->nodes[loop->loop].kind != TA_IR_LOOP || ir->nodes[loop->body].kind != TA_IR_BLOCK ||
        ir->nodes[loop->start].kind != TA_IR_SEQUENCE || ir->nodes[loop->step].kind != TA_IR_SEQUENCE ||
        ir->nodes[loop->fallback].kind != TA_IR_SEQUENCE || ir->nodes[loop->source_store].kind != TA_IR_LOCAL_SET ||
        ir->nodes[loop->exit].kind != TA_IR_BLOCK) return false;
    if (ir->nodes[loop->body].parent != loop->loop || ir->nodes[loop->step].parent != loop->loop) return false;
    if (ir->nodes[loop->loop].parent == 0) return false;
    if (ir->nodes[loop->step].first != loop->fallback || ir->nodes[loop->start].first != loop->source_store) return false;
    return loop->binding == 0 || (loop->binding < ir->count && loop->binding == ir->nodes[loop->fallback].next);
}

/* Rewrites a deferred synchronous for-of to bounded private iteration over count rows behind one
 * guard decision. The guard local holds the pre-loop snapshot: true runs the bounded loop with
 * the projected binding and body, false stores fallback in the loop source and runs the original
 * protocol loop through the unprojected slow_body and slow_binding copies. The slow loop's cloned
 * continue branches are retargeted to its own continue block. The caller must have removed every
 * read of the loop value from the fast body and binding; guard, fallback, slow_body and
 * slow_binding are detached. */
bool ta_ir_for_of_expand_elements(ta_ir *ir, ta_ir_deferred *loop, const ta_ir_for_of_elements *elements)
{
    if (ir == NULL || ir->failed || loop == NULL || elements == NULL) return false;
    if (!ta_ir_for_of_descriptor_ready(ir, loop) ||
        elements->count == 0 || elements->count > (uint32_t)TA_IR_SCALAR_SELECTION_ROWS) return false;
    if (elements->guard_ready) {
        if (elements->guard != 0 || !ta_ir_for_of_local_has(ir->function, elements->guard_local, TA_BOOLEAN)) return false;
    } else {
        if (elements->guard == 0 || elements->guard >= ir->count ||
            ir->nodes[elements->guard].type != TA_BOOLEAN ||
            ir->nodes[elements->guard].parent != 0 || ir->nodes[elements->guard].next != 0 ||
            ir->function == NULL || ir->function->parameter_count + ir->function->local_count >= (uint32_t)TA_MAX_LOCALS) return false;
    }
    if (elements->fallback == 0 || elements->fallback >= ir->count ||
        ir->nodes[elements->fallback].parent != 0 || ir->nodes[elements->fallback].next != 0) return false;
    if (elements->slow_body == 0 || elements->slow_binding == 0 ||
        elements->slow_body >= ir->count || elements->slow_binding >= ir->count ||
        elements->slow_body == elements->slow_binding ||
        ir->nodes[elements->slow_body].kind != TA_IR_SEQUENCE || ir->nodes[elements->slow_body].type != TA_VOID ||
        ir->nodes[elements->slow_body].parent != 0 || ir->nodes[elements->slow_body].next != 0 ||
        ir->nodes[elements->slow_binding].kind != TA_IR_SEQUENCE || ir->nodes[elements->slow_binding].type != TA_VOID ||
        ir->nodes[elements->slow_binding].parent != 0 || ir->nodes[elements->slow_binding].next != 0) return false;
    if (ta_ir_for_of_reads(ir, loop->body, loop->value)) return false;
    for (uint32_t at = loop->binding; at != 0; at = ir->nodes[at].next)
        if (ta_ir_for_of_reads(ir, at, loop->value)) return false;
    if (!ta_ir_reserve(ir, 192 + 16 * elements->count)) {
        ir->failed = ir->exhausted = true;
        return false;
    }
    uint32_t guard_slot = elements->guard_ready ? elements->guard_local :
        ir->function->parameter_count + ir->function->local_count;
    if (!elements->guard_ready && !ta_append_local_type(ir->arena, ir->function, TA_BOOLEAN)) return false;
    uint32_t guard_value = elements->guard_ready ? 0 : elements->guard;
    uint32_t fallback_value = ta_ir_box(ir, elements->fallback, 0);
    if (fallback_value == 0) return false;
    uint32_t bounded = ta_ir_for_of_bounded_step(ir, loop, elements->count);
    uint32_t increment = ta_ir_for_of_increment(ir, loop->index);
    uint32_t index_start = ta_ir_for_of_index_start(ir, loop);
    uint32_t cursor_start = ta_ir_for_of_cursor_start(ir, loop);
    if (bounded == 0 || increment == 0 || index_start == 0 || cursor_start == 0) return false;
    uint32_t fallback = loop->fallback;
    uint32_t binding = ir->nodes[fallback].next;
    uint32_t source_store = loop->source_store;
    uint32_t old = ir->nodes[source_store].next;
    ir->nodes[source_store].next = 0;
    uint32_t fast_arm = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    uint32_t slow_arm = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    uint32_t set_source = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = loop->source,
        .variable = TA_DYNAMIC, .value = fallback_value});
    uint32_t set_guard = elements->guard_ready ? 0 :
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = guard_slot, .variable = TA_BOOLEAN, .value = guard_value});
    if (fast_arm == 0 || slow_arm == 0 || set_source == 0 || (!elements->guard_ready && set_guard == 0)) return false;
    ta_ir_attach(ir, slow_arm, set_source);
    for (uint32_t at = old; at != 0;) {
        uint32_t next = ir->nodes[at].next;
        ir->nodes[at].parent = 0;
        ir->nodes[at].next = 0;
        ta_ir_attach(ir, slow_arm, at);
        at = next;
    }
    ir->nodes[loop->start].first = 0;
    ir->nodes[loop->start].last = 0;
    ir->nodes[source_store].parent = 0;
    ta_ir_clear_dead(ir, source_store, 0);
    if (set_guard != 0) ta_ir_attach(ir, loop->start, set_guard);
    loop->source_store = 0;
    uint32_t step = loop->step, body = loop->body;
    ir->nodes[fallback].parent = 0;
    ir->nodes[fallback].next = 0;
    ir->nodes[step].first = binding;
    if (binding != 0) ir->nodes[binding].parent = step;
    else ir->nodes[step].last = 0;
    ir->nodes[bounded].parent = step;
    ir->nodes[bounded].next = binding;
    if (binding != 0) ir->nodes[binding].parent = step;
    else ir->nodes[step].last = bounded;
    ir->nodes[step].first = bounded;
    uint32_t after = ir->nodes[body].next;
    ir->nodes[increment].parent = loop->loop;
    ir->nodes[increment].next = after;
    if (after != 0) ir->nodes[after].parent = loop->loop;
    else ir->nodes[loop->loop].last = increment;
    ir->nodes[body].next = increment;
    uint32_t slow_loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_IR_NEVER});
    uint32_t slow_step = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    uint32_t slow_body = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t slow_back = slow_loop == 0 ? 0 : ta_ir_br(ir, (ta_ir_br_fields){.label = slow_loop});
    if (slow_loop == 0 || slow_step == 0 || slow_body == 0 || slow_back == 0) return false;
    ta_ir_attach(ir, slow_step, fallback);
    ta_ir_attach(ir, slow_step, elements->slow_binding);
    ta_ir_attach(ir, slow_body, elements->slow_body);
    ta_ir_for_of_retarget_links((ta_ir_for_of_retarget){.ir = ir, .root = elements->slow_body, .from = body, .to = slow_body});
    ta_ir_for_of_retarget_links((ta_ir_for_of_retarget){.ir = ir, .root = elements->slow_binding, .from = body, .to = slow_body});
    ta_ir_attach(ir, slow_loop, slow_step);
    ta_ir_attach(ir, slow_loop, slow_body);
    ta_ir_attach(ir, slow_loop, slow_back);
    uint32_t parent = ir->nodes[loop->loop].parent;
    uint32_t next = ir->nodes[loop->loop].next;
    if (parent == 0) return false;
    ir->nodes[loop->loop].parent = 0;
    ir->nodes[loop->loop].next = 0;
    ta_ir_attach(ir, fast_arm, index_start);
    ta_ir_attach(ir, fast_arm, cursor_start);
    ta_ir_attach(ir, fast_arm, loop->loop);
    ta_ir_attach(ir, slow_arm, slow_loop);
    uint32_t loop_choose = ta_ir_for_of_choose(ir, &(ta_ir_for_of_choice){
        .slot = guard_slot, .fast = fast_arm, .slow = slow_arm});
    if (loop_choose == 0) return false;
    if (ir->nodes[parent].first == loop->loop) ir->nodes[parent].first = loop_choose;
    else {
        uint32_t previous = ir->nodes[parent].first;
        while (previous != 0 && ir->nodes[previous].next != loop->loop) previous = ir->nodes[previous].next;
        if (previous == 0) return false;
        ir->nodes[previous].next = loop_choose;
    }
    if (ir->nodes[parent].last == loop->loop) ir->nodes[parent].last = loop_choose;
    ir->nodes[loop_choose].parent = parent;
    ir->nodes[loop_choose].next = next;
    if (next != 0) ir->nodes[next].parent = parent;
    loop->claimed = true;
    return !ir->failed;
}

/* Projects each deferred loop whose source scalar_private proved private: rewrite field reads to
 * selections over the plan's temporaries, then expand to bounded iteration behind the
 * array_pristine guard. The false arm materializes the ordinary array and runs the original
 * protocol through unprojected copies of the binding and body, so a replaced iterator's values
 * reach the original code. A plan is attached only after scalar_private validated the loop shape;
 * a refusal leaves the loop for the ordinary expansion when it did not mutate anything. */
static bool ta_ir_for_of_project_private(ta_ir *ir)
{
    if (ir == NULL || ir->failed) return false;
    for (ta_ir_deferred *loop = ir->deferred; loop != NULL; loop = loop->next) {
        if (loop->private_plan == NULL || loop->claimed) continue;
        const ta_ir_scalar_plan *plan = ta_ir_scalar_plan_for(loop);
        if (plan == NULL || ir->function == NULL) continue;
        ta_function *function = ir->function;
        bool shared = plan->guard_local != UINT32_MAX;
        if (shared) {
            if (plan->array_local == UINT32_MAX ||
                !ta_ir_for_of_local_has(function, plan->guard_local, TA_BOOLEAN) ||
                !ta_ir_for_of_local_has(function, plan->array_local, TA_ARRAY)) return false;
        } else if (function->parameter_count + function->local_count >= (uint32_t)TA_MAX_LOCALS) {
            continue;
        }
        uint32_t old_count = ir->count;
        uint32_t *map = ta_allocate(ir->arena, (size_t)old_count * sizeof *map, _Alignof(uint32_t));
        if (map == NULL) continue;
        ta_zero(map, (size_t)old_count * sizeof *map);
        ta_ir_for_of_clone clone = {.ir = ir, .map = map, .count = old_count};
        uint32_t slow_body = ta_ir_for_of_clone_list(&clone, ir->nodes[loop->body].first);
        uint32_t slow_binding = slow_body == 0 ? 0 : ta_ir_for_of_clone_list(&clone, loop->binding);
        if (ir->failed) return false;
        if (slow_body == 0 || slow_binding == 0) continue;
        uint32_t guard = 0, fallback = 0;
        if (shared) {
            fallback = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = plan->array_local, .type = TA_ARRAY});
        } else {
            guard = ta_ir_scalar_plan_guard(ir);
            fallback = ta_ir_scalar_plan_materialize(ir, plan, plan->site);
        }
        if ((!shared && guard == 0) || fallback == 0) return !ir->failed;
        if (!ta_ir_scalar_plan_project(ir, loop, plan)) return !ir->failed;
        ta_ir_for_of_elements elements = {.guard = guard, .count = plan->rows, .fallback = fallback,
            .slow_body = slow_body, .slow_binding = slow_binding,
            .guard_local = plan->guard_local, .guard_ready = shared};
        if (!ta_ir_for_of_expand_elements(ir, loop, &elements)) return false;
    }
    return !ir->failed;
}

/* Expands one deferred loop. A proven array always gets the contract check (trapping a violated
 * annotation on either target); only WebAssembly gets the native array step and close position,
 * because bytecode's iter_step already handles the native iterator compactly. WebAssembly needs
 * the guard's boolean to choose that fast step; bytecode only needs the array contract, so it
 * uses the tag guard and trap without a second native-iterator identity lookup. */
static bool ta_ir_for_of_expand_one(ta_ir *ir, const ta_ir_deferred *loop)
{
    if (loop->claimed) return true;
    if (ta_ir_for_of_value_type(ir, loop->source_node) != TA_ARRAY) return true;
    uint32_t source_store = ta_ir_for_of_source_store(ir, loop);
    if (source_store == 0 || ir->nodes[source_store].first == 0) return true;
    if (!ta_ir_reserve(ir, 128)) {
        ir->failed = ir->exhausted = true;
        return false;
    }
    ta_ir_for_of state = {.ir = ir, .loop = loop};
    bool wasm = ir->program != NULL && ir->program->target == TA_TINYSCRIPT_TARGET_WASM;
    bool fast = wasm && loop->step != 0 && loop->step < ir->count && loop->fallback != 0 && loop->fallback < ir->count &&
        loop->close_quiet != 0 && loop->close_quiet < ir->count && loop->close_loud != 0 && loop->close_loud < ir->count &&
        ir->nodes[loop->step].kind == TA_IR_SEQUENCE && ir->nodes[loop->step].first == loop->fallback &&
        ir->nodes[loop->fallback].kind == TA_IR_SEQUENCE &&
        ir->nodes[loop->close_quiet].kind == TA_IR_SEQUENCE && ir->nodes[loop->close_loud].kind == TA_IR_SEQUENCE &&
        ir->nodes[loop->start].first == source_store;
    if (!fast) {
        uint32_t start = loop->start;
        if (start == 0 || start >= ir->count || ir->nodes[start].kind != TA_IR_SEQUENCE ||
            ir->nodes[start].first != source_store) return true;
        uint32_t check = ta_ir_for_of_array_check(&state);
        if (check == 0 || ir->failed) return false;
        uint32_t following = ir->nodes[source_store].next;
        ir->nodes[check].parent = start;
        ir->nodes[check].next = following;
        ir->nodes[source_store].next = check;
        if (following == 0) ir->nodes[start].last = check;
        return !ir->failed;
    }
    uint32_t guard = ta_ir_for_of_guard(&state);
    if (guard == 0 || ir->failed) return false;
    uint32_t choose = ta_ir_for_of_start_choose(&state, guard);
    if (choose == 0 || ir->failed || !ta_ir_for_of_start_setup(&state, source_store, choose)) return !ir->failed;
    if (!ta_ir_for_of_step_expand(&state, loop->fallback)) return !ir->failed;
    ta_ir_for_of_close_drop_iterator(ir, loop->close_iterator);
    if (!ta_ir_for_of_close_prepend(&state, loop->close_quiet)) return !ir->failed;
    if (!ta_ir_for_of_close_prepend(&state, loop->close_loud)) return !ir->failed;
    return !ir->failed;
}

static bool ta_ir_expand_for_of(ta_ir *ir)
{
    for (const ta_ir_deferred *loop = ir->deferred; loop != NULL; loop = loop->next)
        if (!ta_ir_for_of_expand_one(ir, loop)) return false;
    return !ir->failed;
}

bool ta_ir_optimize(ta_ir *ir, uint32_t *root)
{
    if (ir->failed || root == NULL || *root == 0 || *root >= ir->count) return !ir->failed;
    (void)ta_ir_truth_tests(ir, *root);
    if (!ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_fuse_captures(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_sink_captures(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    if (ta_ir_const_prop(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    /* An inlined body's fresh locals have default stores before their real definitions. Remove
     * dead defaults first, so a private literal alias can prove its one observable definition.
     * The second cleanup is only needed when scalar replacement introduces temporaries. */
    if (ir->function && ta_ir_dead_stores(ir, *root) && !ta_ir_rewrite(ir, root)) return false;
    bool replaced = ta_ir_scalar_private(ir, root);
    if (!ta_ir_for_of_project_private(ir)) return false;
    if (replaced) ta_ir_const_prop(ir, *root);
    /* Select calls before checking their consumers, including annotated returns. Field and call
     * selection, refinement, truth tests and constant propagation exchange facts: a pass runs
     * only after a change that it consumes, and refinement repeats until its own node-type and
     * local-type changes stop feeding it. The caps decline further rounds, never correctness, and
     * the structural passes below run once. */
    bool dirty_fields = true, dirty_refine = true, dirty_truth = true, dirty_const = true;
    bool converged = false;
    /* Refinement iterations share the outer round cap, so a self-feeding chain stays bounded. */
    uint32_t refine_budget = TA_IR_OPT_CONVERGE;
    for (uint32_t round = 0; round < TA_IR_OPT_CONVERGE && !ir->failed; ++round) {
        if (dirty_fields) {
            dirty_fields = false;
            ta_ir_rewrite_request request = {.stage = TA_REWRITE_FIELDS};
            if (!ta_ir_rewrite_tree(ir, root, &request)) return false;
            if (request.changed) {
                dirty_refine = true;
                dirty_truth = true;
                dirty_const = true;
            }
        }
        if (round == 0 && replaced && ir->function && ta_ir_dead_stores(ir, *root)) {
            if (!ta_ir_rewrite(ir, root)) return false;
            dirty_fields = true;
            dirty_refine = true;
            dirty_truth = true;
            dirty_const = true;
        }
        /* Private writable fields and array elements are now ordinary locals. Include them in the
         * same flow analysis as source locals, before lowering typeof predicates to tag tests. */
        if (dirty_refine) {
            dirty_refine = false;
            if (ta_ir_refine(ir, *root, &refine_budget)) {
                dirty_fields = true;
                dirty_truth = true;
                dirty_const = true;
            }
        }
        if (dirty_truth) {
            dirty_truth = false;
            if (ta_ir_truth_tests(ir, *root)) {
                dirty_fields = true;
                dirty_refine = true;
                dirty_const = true;
            }
        }
        if (dirty_const) {
            dirty_const = false;
            if (ta_ir_const_prop(ir, *root)) {
                dirty_fields = true;
                dirty_refine = true;
                dirty_truth = true;
            }
        }
        if (!dirty_fields && !dirty_refine && !dirty_truth && !dirty_const) {
            converged = true;
            break;
        }
    }
    if (!converged) ir->value_facts_count = 0;
    if (!ta_ir_expand_for_of(ir)) return false;
    ta_ir_eliminate_tdz(ir, *root);
    ta_ir_trim_dead(ir, *root);
    ta_ir_fall_through(ir, *root);
    ta_ir_rotate_loops(ir, *root);
    ta_ir_stack_locals(ir, *root);
    ta_ir_rewrite_request final = {.stage = TA_REWRITE_FINAL};
    return ta_ir_rewrite_tree(ir, root, &final);
}
