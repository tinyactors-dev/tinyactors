/* The patterns the lowering from the tree covers (lower-tree.h): a binding target, a name or a
 * destructuring pattern, in a declaration, an assignment, a parameter, a catch clause or a for head
 * (ECMA-262 8.6.2, 14.3.3, 13.15.5). The statement and function families call ta_tree_bind with the
 * target's node and the value's IR node; the walk does not enter a pattern, so its rows here are
 * coverage only.
 *
 * Nested patterns are kept on an explicit stack of frames. An object pattern reads each property
 * with Get; an array pattern drives the iterator protocol in guest code, its record in locals, and
 * closes the iterator when the pattern ends before it does, or when a default, a nested pattern or
 * a target throws (IteratorClose, 7.4.11: the throw wins over whatever the close does). */
#include "lower-tree.h"

enum { TA_PATTERN_INITIAL_DEPTH = 32, TA_PATTERN_INITIAL_KEYS = 64 };

typedef struct {
    tinyparse_tree_cursor_storage child; /* The next of the pattern's children. */
    uint32_t source; /* The local of the value destructured. */
    uint32_t iterator, next, done, step; /* An array pattern's iterator record; done is boolean. */
    uint32_t cursor; /* Its built-in iterator (TA_ITER_PROTOCOL), or 0 when it follows the protocol. */
    uint32_t list; /* The sequence its elements append to. */
    uint32_t first_key, key_count; /* An object pattern's keys, kept for its rest. */
    bool array, has_child, filled; /* filled: an array slot since the last comma. */
    bool rest_keys; /* An object pattern with a rest keeps its keys. */
    uint32_t cleanup; /* An array pattern's cleanup entry (ta_tree_open_cleanup) once an expression in it yields, or 0. */
    const ta_tree_multi_result *multi; /* A multi-result call's lanes for the root object pattern. */
    uint32_t multi_index; /* Next consumed lane of multi. */
} ta_pattern_frame;

typedef struct {
    ta_tree_lowering *lowering;
    ta_ir *ir;
    uint8_t kind; /* ta_tree_binding_kind */
    uint32_t site;
    ta_pattern_frame *frames;
    uint32_t *keys;
    uint32_t depth, frame_capacity, key_count, key_capacity;
    ta_pattern_frame inline_frames[TA_PATTERN_INITIAL_DEPTH];
    uint32_t inline_keys[TA_PATTERN_INITIAL_KEYS];
    ta_tree_slots taken; /* The temporaries it took, given back when it is done. */
    bool shared;          /* A collection's construction: its locals are the function's collection slots. */
    uint32_t shared_used; /* Those it took, by index. */
    bool non_nullish;     /* The root pattern's source value has a type that is never null or undefined. */
} ta_pattern_walk;

/* An element: its target, where the value goes, and its initializer when it has one. */
typedef struct {
    tinyparse_tree_cursor_storage target, initializer;
    uint32_t key; /* An object pattern's member: its key's value. */
    bool has_initializer, rest;
} ta_pattern_element;

/* A member an assignment writes: its object and key evaluated before the value is read. A name no
 * declaration binds: whether the realm had it then, in the local present - 1 (0 for any other). */
typedef struct {
    uint32_t object, key, present;
    bool member;
    bool super; /* super.name or super[key]: this, its key and its base kept in place's locals. */
    ta_tree_super_place place;
    ta_tree_field_contract field;
} ta_pattern_reference;

static ta_grammar_symbol ta_pattern_symbol(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    return ta_symbol(walk->lowering->syntax, (const tinyparse_tree_cursor *)node);
}

/* The node's first child past comments, which the parser can put first in an element. */
static bool ta_pattern_first_child(const ta_pattern_walk *walk, tinyparse_tree_cursor_storage *node)
{
    return ta_tree_first_token_child(walk->lowering->syntax, (tinyparse_tree_cursor *)node);
}

/* A new frame local of the type: its slot, or UINT32_MAX when the frame is full. */
/* A temporary of the walk: one an earlier pattern gave back when its type fits, else a new local.
 * A pattern's temporaries live only while its statements run, which ends before the next
 * pattern's begin, so the next one may take them. */
static uint32_t ta_pattern_local(ta_pattern_walk *walk, uint8_t type)
{
    ta_tree_lowering *lowering = walk->lowering;
    ta_function *function = lowering->body->function;
    uint32_t slot = UINT32_MAX;
    if (walk->shared) {
        for (uint32_t i = 0; i < lowering->collection_slot_count; ++i) {
            uint32_t shared = lowering->collection_slots[i];
            if (!(walk->shared_used & (1u << i)) && ta_local_type(function, shared - function->parameter_count) == type) {
                walk->shared_used |= 1u << i;
                return shared;
            }
        }
        if (lowering->collection_slot_count >= TA_TREE_COLLECTION_SLOTS) return ta_tree_frame_full(lowering);
        if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
        slot = function->parameter_count + function->local_count;
        if (!ta_append_local_type(lowering->program->scratch, function, type)) return ta_tree_frame_full(lowering);
        walk->shared_used |= 1u << lowering->collection_slot_count;
        lowering->collection_slots[lowering->collection_slot_count++] = slot;
        return slot;
    }
    slot = ta_tree_slot(lowering, type);
    if (slot != UINT32_MAX && !ta_tree_keep_slot(lowering, &walk->taken, slot)) return UINT32_MAX;
    return slot;
}

/* The walk's temporaries given back, once its statements are built. */
static bool ta_pattern_done(ta_pattern_walk *walk, bool built)
{
    ta_tree_lowering *lowering = walk->lowering;
    for (uint32_t i = 0; built && i < walk->taken.count; ++i) ta_tree_keep_slot(lowering, &lowering->spare, walk->taken.slots[i]);
    return built;
}

static uint32_t ta_pattern_get(ta_pattern_walk *walk, uint32_t slot, uint8_t type)
{
    return ta_ir_local_get(walk->ir, (ta_ir_local_get_fields){.local = slot, .type = type});
}

/* A store of a value into a local of the type. */
typedef struct {
    uint32_t slot;
    uint8_t type;
    uint32_t value;
} ta_pattern_store;

static uint32_t ta_pattern_set(ta_pattern_walk *walk, ta_pattern_store store)
{
    return ta_ir_local_set(walk->ir, (ta_ir_local_set_fields){.local = store.slot, .variable = store.type, .value = store.value});
}

static uint32_t ta_pattern_undefined(ta_pattern_walk *walk)
{
    return ta_ir_i64_const(walk->ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

static uint32_t ta_pattern_boolean(ta_pattern_walk *walk, int32_t value)
{
    return ta_ir_i32_const(walk->ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

/* An intrinsic's call: the intrinsic, its result's type, its arguments. */
typedef struct {
    uint32_t intrinsic;
    uint8_t type;
    ta_ir_children arguments;
} ta_pattern_call_fields;

static uint32_t ta_pattern_intrinsic(ta_pattern_walk *walk, ta_pattern_call_fields call)
{
    return ta_ir_call_intrinsic(walk->ir, (ta_ir_call_intrinsic_fields){.intrinsic = call.intrinsic, .type = call.type,
        .site = walk->site, .arguments = call.arguments});
}

static uint32_t ta_pattern_read(ta_pattern_walk *walk, uint32_t receiver, int32_t field)
{
    return ta_ir_protocol_read(walk->ir, (ta_ir_protocol_read_parameters){.receiver = receiver, .kind = TA_STRING,
        .key = field, .site = walk->site});
}

static uint32_t ta_pattern_call(ta_pattern_walk *walk, uint32_t receiver, uint32_t method)
{
    uint32_t call = ta_ir_dispatch_none(walk->ir, (ta_ir_dispatch_none_parameters){ .receiver = receiver, .method = method, .site = walk->site });
    return ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_REQUIRE_OBJECT, TA_DYNAMIC, (ta_ir_children){&call, 1}});
}

/* if (condition) { statements } */
static uint32_t ta_pattern_when(ta_pattern_walk *walk, uint32_t condition, ta_ir_children statements)
{
    ta_ir *ir = walk->ir;
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = statements})});
}

static uint32_t ta_pattern_not(ta_pattern_walk *walk, uint32_t condition)
{
    return ta_ir_unary(walk->ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = condition});
}

static uint32_t ta_pattern_is(ta_pattern_walk *walk, uint32_t slot, uint8_t tag)
{
    return ta_ir_binary(walk->ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_pattern_get(walk, slot, TA_DYNAMIC),
        .right = ta_ir_i64_const(walk->ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(tag), .type = TA_DYNAMIC})});
}

/* An interned string's constant, typed string. */
static uint32_t ta_pattern_string(ta_pattern_walk *walk, ta_literal token)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){walk->lowering->place, walk->lowering->body}, (ta_string_request){.literal = token}, &offset)) return 0;
    return ta_ir_i32_const(walk->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
}

/* Whether a yield in node's subtree runs as part of it: nested functions' own are not. */
static bool ta_pattern_yields(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage at = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at;
    uint32_t end = tinyparse_tree_cursor_end_byte(cursor);
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(walk->lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_yield_expression) return true;
        bool nested = symbol == TA_GRAMMAR_function_expression || symbol == TA_GRAMMAR_function_declaration ||
            symbol == TA_GRAMMAR_arrow_function;
        if (!nested && tinyparse_tree_cursor_goto_first_child(cursor)) continue;
        while (!tinyparse_tree_cursor_goto_next_sibling(cursor) || tinyparse_tree_cursor_start_byte(cursor) >= end)
            if (!tinyparse_tree_cursor_goto_parent(cursor) || tinyparse_tree_cursor_end_byte(cursor) >= end) return false;
    }
}

/* Before an expression that yields inside open array patterns: a cleanup for each (made once) and
 * a marker frame for each, the outermost first, so that a generator's return at the yield closes
 * their iterators, the innermost first (ta_tree_jump, ta_pattern_cleanup). *pushed: the markers. */
static bool ta_pattern_mark(ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node, uint32_t *pushed)
{
    *pushed = 0;
    if (!ta_pattern_yields(walk, node)) return true;
    ta_tree_lowering *lowering = walk->lowering;
    for (uint32_t i = 0; i < walk->depth; ++i) {
        ta_pattern_frame *frame = &walk->frames[i];
        if (!frame->array) continue;
        if (frame->cleanup == 0 && (frame->cleanup = ta_tree_open_cleanup(lowering)) == 0) return false;
        if (!ta_tree_frame_room(lowering)) return false;
        (*ta_tree_frame_at(lowering, lowering->frame_count++)) = (ta_tree_frame){.node = *node, .values = lowering->value_count,
            .state = {0, 0, frame->cleanup}, .symbol = TA_GRAMMAR_array_pattern, .leaving = true};
        ++*pushed;
    }
    return true;
}

/* Lowers an expression's subtree: its one value, or 0. */
static uint32_t ta_pattern_expression(ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_lowering *lowering = walk->lowering;
    uint32_t pushed;
    if (!ta_pattern_mark(walk, node, &pushed)) return 0;
    uint32_t height = lowering->value_count;
    bool lowered = ta_tree_lower(lowering, node) && lowering->value_count == height + 1;
    lowering->frame_count -= pushed;
    return lowered ? lowering->values[--lowering->value_count] : 0;
}

/* The binding the identifier at node declares or refers to, or TA_RESOLVE_NONE. */
static uint32_t ta_pattern_binding(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node, bool declaring)
{
    const ta_resolved_source *resolved = walk->lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    if (declaring)
        return ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count, sizeof *resolved->bindings}, start);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    return reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
}

static const ta_tree_local *ta_pattern_find_local(const ta_pattern_walk *walk, uint32_t binding)
{
    const ta_tree_lowering *lowering = walk->lowering;
    for (uint32_t index = 0; index < lowering->local_count; ++index)
        if (lowering->locals[index].binding == binding) return &lowering->locals[index];
    return NULL;
}

/* The statement that binds the name at node to value: a declaration's new local (of the value's
 * type when typed is set, else dynamic), a var's local, or an assignment to an existing local. */
typedef struct {
    tinyparse_tree_cursor_storage name;
    uint32_t value;
    uint32_t present; /* An undeclared name's reference (ta_pattern_reference), or 0. */
    bool typed;
    bool uninitialized; /* A declaration without an initializer keeps JavaScript's undefined. */
} ta_pattern_name_binding;

/* An assignment to a const: value evaluated and dropped, then a TypeError thrown. One statement, or 0. */
static uint32_t ta_pattern_const_write(ta_pattern_walk *walk, uint32_t value)
{
    ta_ir *ir = walk->ir;
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){walk->lowering->place, walk->lowering->body},
                          (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text("Assignment to constant variable.")}},
                          &offset))
        return 0;
    walk->lowering->program->exception_tag = true;
    uint32_t statements[] = {
        ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}),
        ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)offset, .site = walk->site}),
    };
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 2}});
}

/* An assignment to a name no declaration binds: a session variable, or the realm's binding, whose
 * write throws a ReferenceError when the realm lacks it (lower-tree-module.c). One statement, or 0. */
static uint32_t ta_pattern_undeclared_write(ta_pattern_walk *walk, const ta_pattern_name_binding *bind)
{
    ta_tree_name name = ta_tree_session_name(walk->lowering, ta_tree_text(walk->lowering, &bind->name));
    if (name.kind == TA_TREE_NAME_SESSION) return ta_tree_name_write(walk->lowering, &name, bind->value);
    name = ta_tree_global_name(walk->lowering, &bind->name);
    if (name.kind != TA_TREE_NAME_GLOBAL) return 0;
    return ta_tree_global_write(walk->lowering, &(ta_tree_global_put){&name, bind->value, bind->present});
}

static uint32_t ta_pattern_bind_name(ta_pattern_walk *walk, const ta_pattern_name_binding *bind)
{
    ta_ir *ir = walk->ir;
    /* Strict code: eval and arguments are never bound (13.1.1, 13.15.1). */
    if (ta_tree_name_is(walk->lowering, &bind->name, ta_text("eval")) ||
        ta_tree_name_is(walk->lowering, &bind->name, ta_text("arguments")))
        return (void)ta_tree_early_error(walk->lowering, &bind->name, "Unexpected eval or arguments in strict mode"), 0;
    /* A reserved word, or one strict code reserves (12.7.2), is never a name a pattern binds or assigns. */
    static const char *const strict_reserved[] = {
        "implements", "interface", "package", "private", "protected", "public", "static",
    };
    ta_bytes text = ta_tree_text(walk->lowering, &bind->name);
    bool reserved = ta_reserved_binding(text);
    for (size_t i = 0; !reserved && i < sizeof strict_reserved / sizeof strict_reserved[0]; ++i)
        reserved = ta_equal(text, ta_text(strict_reserved[i]));
    if (reserved) return (void)ta_tree_early_error(walk->lowering, &bind->name, "Unexpected reserved word in strict mode"), 0;
    /* A var a catch parameter of its name shadows writes the parameter (Annex B.3.4; the resolve
     * pass gives its identifier a reference to it). */
    bool assigning = walk->kind == TA_TREE_BIND_ASSIGN;
    if (walk->kind == TA_TREE_BIND_VAR) {
        uint32_t caught = ta_pattern_binding(walk, &bind->name, false);
        assigning = caught != TA_RESOLVE_NONE && walk->lowering->resolved->bindings[caught].kind == TA_BIND_CATCH;
    }
    /* A module binding is a global (lower-tree-module.c): a declaration initializes it. */
    uint32_t global = ta_pattern_binding(walk, &bind->name, !assigning);
    ta_pattern_name_binding checked = *bind;
    bool immutable = assigning && global != TA_RESOLVE_NONE &&
        (walk->lowering->resolved->bindings[global].kind == TA_BIND_CONST ||
         walk->lowering->resolved->bindings[global].kind == TA_BIND_IMPORT ||
         walk->lowering->resolved->bindings[global].kind == TA_BIND_SELF);
    if (!bind->uninitialized && !immutable && (!assigning || !ta_tree_dead_name(walk->lowering, &bind->name))) {
        checked.value = ta_tree_assert_binding(walk->lowering, global, bind->value);
        if (checked.value == 0) return 0;
    }
    bind = &checked;
    uint8_t type = ir->nodes[bind->value].type;
    if (type == TA_VOID || type == TA_IR_NEVER) return 0;
    if (ta_tree_module_binding(walk->lowering, global)) {
        if (assigning) {
            uint8_t kind = walk->lowering->resolved->bindings[global].kind;
            /* A module's const: the value, then the const read (a ReferenceError in its dead zone, as
             * PutValue's), then the TypeError. A script's const is the realm's, whose write throws the
             * TypeError itself. */
            if (kind == TA_BIND_CONST && !ta_tree_script_binding(walk->lowering, global)) {
                uint32_t read = ta_tree_read(walk->lowering, &bind->name);
                return read == 0 ? 0 : ta_pattern_const_write(walk, ta_ir_sequence(ir, (ta_ir_sequence_fields){
                    .type = ir->nodes[read].type, .body = {(uint32_t[]){ta_ir_drop(ir, (ta_ir_drop_fields){.value = bind->value}),
                    read}, 2}}));
            }
        }
        return ta_tree_module_write(walk->lowering, &(ta_tree_module_store){global, bind->value,
            ta_tree_site(walk->lowering, &bind->name), !assigning});
    }
    if (assigning) {
        uint32_t binding = ta_pattern_binding(walk, &bind->name, false);
        if (binding == TA_RESOLVE_NONE || ta_tree_session_var(walk->lowering, binding)) return ta_pattern_undeclared_write(walk, bind);
        uint8_t kind = walk->lowering->resolved->bindings[binding].kind;
        const ta_tree_local *local = ta_pattern_find_local(walk, binding);
        /* A name in its dead zone ([y] = [] in let y = ...): the value is computed, then the write
         * throws a ReferenceError (9.1.1.1.5, SetMutableBinding of an uninitialized binding). */
        if (ta_tree_dead_name(walk->lowering, &bind->name)) {
            uint32_t thrown = ta_tree_dead_zone_throw(walk->lowering, &bind->name);
            return thrown == 0 ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
                ta_ir_drop(ir, (ta_ir_drop_fields){.value = bind->value}), ta_ir_drop(ir, (ta_ir_drop_fields){.value = thrown})}, 2}});
        }
        /* A const already initialized in this function (its local exists, as a read's does): the
         * value is computed, then the write throws (13.15.5.3, SetMutableBinding). */
        if (kind == TA_BIND_CONST && local != NULL) return ta_pattern_const_write(walk, bind->value);
        /* An import is an immutable binding, always initialized (16.2.1.6.3, CreateImportBinding). */
        if (kind == TA_BIND_IMPORT) return ta_pattern_const_write(walk, bind->value);
        if (kind == TA_BIND_CONST || kind == TA_BIND_SELF) return 0;
        /* Resolve assignments as ordinary writes do, including an enclosing function's captured
         * cell. A function declaration is mutable, unlike a named function expression's SELF. */
        ta_tree_name name = ta_tree_resolve(walk->lowering, &bind->name);
        if (name.kind == TA_TREE_NAME_CELL) return ta_tree_name_write(walk->lowering, &name, bind->value);
        if (name.kind != TA_TREE_NAME_LOCAL) return 0;
        /* A value of another type than the local's: the function again, the binding dynamic. */
        if (name.type != TA_DYNAMIC && name.type != type) return (void)ta_tree_widen(walk->lowering, binding), 0;
        return ta_tree_name_write(walk->lowering, &name, bind->value);
    }
    if (walk->kind == TA_TREE_BIND_VAR) {
        uint32_t binding = ta_pattern_binding(walk, &bind->name, true);
        if (binding == TA_RESOLVE_NONE) return 0;
        if (ta_tree_session_var(walk->lowering, binding)) {
            ta_tree_name session = ta_tree_session_name(walk->lowering, ta_tree_text(walk->lowering, &bind->name));
            return session.kind == TA_TREE_NAME_SESSION ? ta_tree_name_write(walk->lowering, &session, bind->value) : 0;
        }
        const ta_tree_local *local = ta_pattern_find_local(walk, binding);
        if (local != NULL && local->cell)
            return ta_tree_name_write(walk->lowering, &(ta_tree_name){TA_TREE_NAME_CELL, TA_DYNAMIC, local->slot, 0}, bind->value);
        /* A var its declarator initializes before anything names it (ta_tree_hoist) is declared here,
         * of its value's type: a write of another type widens it. */
        bool definite = walk->lowering->resolved->bindings[binding].definite_end != 0;
        uint32_t slot = local != NULL ? local->slot : ta_tree_declare(walk->lowering, &bind->name, definite && type != TA_NULL ? type : TA_DYNAMIC);
        if (slot == UINT32_MAX) return 0;
        if (local != NULL && local->type != TA_DYNAMIC && local->type != type) return (void)ta_tree_widen(walk->lowering, binding), 0;
        uint8_t variable = local != NULL ? local->type : walk->lowering->locals[walk->lowering->local_count - 1].type;
        return ta_pattern_set(walk, (ta_pattern_store){slot, variable, bind->value});
    }
    /* A name a nested function captures is a cell (lower-tree-function.c). */
    uint32_t declared = ta_tree_declared(walk->lowering, &bind->name);
    if (declared != TA_RESOLVE_NONE && walk->lowering->resolved->bindings[declared].captured)
        return ta_tree_initialize(walk->lowering, &bind->name, bind->value);
    if (type == TA_NULL) type = TA_DYNAMIC;
    if (!bind->typed) type = TA_DYNAMIC;
    uint32_t slot = ta_tree_declare(walk->lowering, &bind->name, type);
    if (slot == UINT32_MAX) return 0;
    /* A widened binding is declared dynamic (ta_tree_widen): the value is stored as one. */
    uint8_t variable = walk->lowering->locals[walk->lowering->local_count - 1].type;
    return ta_pattern_set(walk, (ta_pattern_store){slot, variable, bind->value});
}

/* An assignment target that is a member (ta_tree_member_reference): its object and key into
 * locals, before the value is read (13.15.5.5). Anything else: not a member. */
static bool ta_pattern_prepare(ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *target, ta_pattern_reference *reference)
{
    *reference = (ta_pattern_reference){0};
    if (walk->kind == TA_TREE_BIND_ASSIGN && ta_pattern_symbol(walk, target) == TA_GRAMMAR_identifier &&
        ta_pattern_binding(walk, target, false) == TA_RESOLVE_NONE) {
        /* An undeclared name: whether the realm has it, asked as its reference is evaluated. */
        ta_tree_name name = ta_tree_session_name(walk->lowering, ta_tree_text(walk->lowering, target));
        if (name.kind == TA_TREE_NAME_SESSION) return true;
        name = ta_tree_global_name(walk->lowering, target);
        if (name.kind != TA_TREE_NAME_GLOBAL) return true;
        uint32_t present = ta_pattern_local(walk, TA_DYNAMIC);
        if (present == UINT32_MAX) return false;
        ta_ir_attach(walk->ir, walk->frames[walk->depth - 1].list,
                     ta_pattern_set(walk, (ta_pattern_store){present, TA_DYNAMIC, ta_tree_global_present(walk->lowering, &name)}));
        reference->present = present + 1;
        return true;
    }
    if (walk->kind != TA_TREE_BIND_ASSIGN || ta_pattern_symbol(walk, target) != TA_GRAMMAR_member_or_call) return true;
    reference->field = ta_tree_target_field(walk->lowering, target);
    ta_tree_reference member;
    uint32_t pushed;
    if (!ta_pattern_mark(walk, target, &pushed)) return false;
    /* [super.x] = v and for (super[k] of e): this, the key and the base, as super's reference has them
     * (13.3.7.3 MakeSuperPropertyReference), written with this as the receiver. */
    tinyparse_tree_cursor_storage head = *target;
    if (ta_tree_child(walk->lowering, TA_GRAMMAR_FIELD_head, &head) && ta_pattern_symbol(walk, &head) == TA_GRAMMAR_kw_super) {
        reference->place = (ta_tree_super_place){.read = false};
        uint32_t setup = ta_tree_super_place_setup(walk->lowering, target, &reference->place);
        walk->lowering->frame_count -= pushed;
        if (setup == 0) return false;
        ta_ir_attach(walk->ir, walk->frames[walk->depth - 1].list, setup);
        reference->super = true;
        return true;
    }
    bool referenced = ta_tree_member_reference(walk->lowering, target, &member);
    walk->lowering->frame_count -= pushed;
    if (!referenced) return false;
    reference->object = ta_pattern_local(walk, TA_DYNAMIC);
    reference->key = ta_pattern_local(walk, TA_DYNAMIC);
    if (reference->object == UINT32_MAX || reference->key == UINT32_MAX) return false;
    uint32_t list = walk->frames[walk->depth - 1].list;
    ta_ir_attach(walk->ir, list, ta_pattern_set(walk, (ta_pattern_store){reference->object, TA_DYNAMIC, member.object}));
    ta_ir_attach(walk->ir, list, ta_pattern_set(walk, (ta_pattern_store){reference->key, TA_DYNAMIC, member.key}));
    reference->member = true;
    return true;
}

/* A target's node with what wraps it taken off: a binding target's name or pattern, and in an
 * assignment the parentheses around a name or a member. */
/* A TypeScript assertion, x as T or x satisfies T (an expression whose last child past trivia is its
 * assertion_suffix): node moves to x, and true. */
static bool ta_pattern_asserted_expression(const ta_pattern_walk *walk, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage last = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&last;
    if (!tinyparse_tree_cursor_goto_last_child(cursor)) return false;
    while (ta_trivia_symbol(ta_pattern_symbol(walk, &last)))
        if (!tinyparse_tree_cursor_goto_previous_sibling(cursor)) return false;
    if (ta_pattern_symbol(walk, &last) != TA_GRAMMAR_assertion_suffix) return false;
    tinyparse_tree_cursor_storage first = *node;
    if (!ta_pattern_first_child(walk, &first)) return false;
    *node = first;
    return true;
}

static void ta_pattern_unwrap(const ta_pattern_walk *walk, tinyparse_tree_cursor_storage *target)
{
    for (;;) {
        ta_grammar_symbol symbol = ta_pattern_symbol(walk, target);
        if (symbol == TA_GRAMMAR_binding_target) {
            ta_pattern_first_child(walk, target);
            continue;
        }
        /* x! in an assignment pattern ([x!] = v): the assertion erases. */
        if (walk->kind == TA_TREE_BIND_ASSIGN && ta_tree_bang_only(walk->lowering->syntax, target, target)) continue;
        if (symbol != TA_GRAMMAR_parenthesized_expression || walk->kind != TA_TREE_BIND_ASSIGN) return;
        tinyparse_tree_cursor_storage inner = *target;
        if (!ta_pattern_first_child(walk, &inner)) return;
        while (ta_pattern_symbol(walk, &inner) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&inner)) return;
        /* TypeScript's (x as T) and (x satisfies T) erase to x. */
        while (ta_pattern_asserted_expression(walk, &inner)) {}
        ta_grammar_symbol within = ta_pattern_symbol(walk, &inner);
        /* ([a]) = v is not a pattern: only a name or a member may be parenthesized. */
        if (within != TA_GRAMMAR_identifier && within != TA_GRAMMAR_member_or_call && within != TA_GRAMMAR_parenthesized_expression) return;
        *target = inner;
    }
}

static bool ta_pattern_is_pattern(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *target)
{
    ta_grammar_symbol symbol = ta_pattern_symbol(walk, target);
    if (symbol == TA_GRAMMAR_array_pattern || symbol == TA_GRAMMAR_object_pattern) return true;
    return walk->kind == TA_TREE_BIND_ASSIGN && (symbol == TA_GRAMMAR_array || symbol == TA_GRAMMAR_object);
}

/* An element node's target and initializer: pattern_element, formal_parameter, rest_pattern, and in
 * an assignment array_element, spread_element, or an assignment expression with "=". */
static bool ta_pattern_read_element(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node, ta_pattern_element *element)
{
    const ta_tree_lowering *lowering = walk->lowering;
    *element = (ta_pattern_element){.target = *node};
    ta_grammar_symbol symbol = ta_pattern_symbol(walk, node);
    if (symbol == TA_GRAMMAR_array_element) {
        if (!ta_pattern_first_child(walk, &element->target)) return false;
        symbol = ta_pattern_symbol(walk, &element->target);
    }
    if (symbol == TA_GRAMMAR_pattern_element || symbol == TA_GRAMMAR_formal_parameter) {
        tinyparse_tree_cursor_storage first = *node;
        if (!ta_pattern_first_child(walk, &first)) return false;
        ta_grammar_symbol head = ta_pattern_symbol(walk, &first);
        if (head == TA_GRAMMAR_rest_pattern || head == TA_GRAMMAR_rest_parameter) return ta_pattern_read_element(walk, &first, element);
        /* TypeScript's parameter puts decorators and modifiers before its pattern field. */
        tinyparse_tree_cursor_storage field = *node;
        if (symbol == TA_GRAMMAR_formal_parameter && ta_tree_child(lowering, TA_GRAMMAR_FIELD_pattern, &field)) first = field;
        element->target = first;
        element->initializer = *node;
        element->has_initializer = ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &element->initializer);
    } else if (symbol == TA_GRAMMAR_rest_pattern || symbol == TA_GRAMMAR_rest_parameter) {
        element->rest = true;
        tinyparse_tree_cursor_storage child = *node;
        if (!ta_pattern_first_child(walk, &child)) return false;
        while (ta_pattern_symbol(walk, &child) != TA_GRAMMAR_binding_target)
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child)) return false;
        element->target = child;
    } else if (symbol == TA_GRAMMAR_spread_element && walk->kind == TA_TREE_BIND_ASSIGN) {
        element->rest = true;
        tinyparse_tree_cursor_storage value = element->target;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return false;
        element->target = value;
    } else if (symbol == TA_GRAMMAR_assignment_expression && walk->kind == TA_TREE_BIND_ASSIGN) {
        tinyparse_tree_cursor_storage operator = element->target, left = element->target, right = element->target;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator) ||
            ta_pattern_symbol(walk, &operator) != TA_GRAMMAR_TOKEN_EQUALS ||
            !ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_right, &right))
            return false;
        element->target = left;
        element->initializer = right;
        element->has_initializer = true;
    }
    ta_pattern_unwrap(walk, &element->target);
    /* A rest binds a name or, in an array, a pattern; never with a default. */
    if (element->rest && element->has_initializer)
        return ta_tree_early_error(walk->lowering, node, "Rest element may not have a default initializer");
    return true;
}

/* Whether a member chain has an optional link (a?.b): never an assignment target (13.15.1). */
static bool ta_pattern_optional_chain(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *target)
{
    tinyparse_tree_cursor_storage link = *target;
    for (bool more = ta_pattern_first_child(walk, &link); more; more = tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&link)) {
        if (ta_pattern_symbol(walk, &link) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage token = link;
        if (ta_pattern_first_child(walk, &token) && ta_pattern_symbol(walk, &token) == TA_GRAMMAR_TOKEN_QUESTION_DOT) return true;
    }
    return false;
}

/* Whether a member chain ends in a call (f(), a.b(), a.b``): a value, never an assignment target. */
static bool ta_pattern_call_chain(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *target)
{
    tinyparse_tree_cursor_storage link = *target;
    bool call = false;
    for (bool more = ta_pattern_first_child(walk, &link); more; more = tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&link)) {
        if (ta_pattern_symbol(walk, &link) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage token = link;
        ta_grammar_symbol first = ta_pattern_first_child(walk, &token) ? ta_pattern_symbol(walk, &token) : TA_GRAMMAR_call_tail;
        /* TypeScript's a! and a<T> are erased: they leave the chain what it was. */
        if (first == TA_GRAMMAR_non_null_bang || first == TA_GRAMMAR_type_arguments_instantiation) continue;
        call = first != TA_GRAMMAR_TOKEN_DOT && first != TA_GRAMMAR_TOKEN_LEFT_BRACKET && first != TA_GRAMMAR_TOKEN_QUESTION_DOT;
    }
    return call;
}

/* Whether a target is TypeScript's assertion of one (a!, a as T, a satisfies T, <T>a), which this
 * compiler does not take as a target: refused, not an early error. */
static bool ta_pattern_asserted(const ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *target)
{
    tinyparse_tree_cursor_storage child = *target;
    ta_grammar_symbol symbol = ta_pattern_symbol(walk, target);
    for (bool more = ta_pattern_first_child(walk, &child); more; more = tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child))
        symbol = ta_pattern_symbol(walk, &child);
    ta_grammar_symbol own = ta_pattern_symbol(walk, target);
    return own == TA_GRAMMAR_type_assertion || symbol == TA_GRAMMAR_non_null_bang || symbol == TA_GRAMMAR_assertion_suffix ||
        symbol == TA_GRAMMAR_as || symbol == TA_GRAMMAR_satisfies || own == TA_GRAMMAR_as || own == TA_GRAMMAR_satisfies;
}

/* An element's target that is not a name, a pattern or (in an assignment) a member: in an
 * assignment an early error (13.15.1: AssignmentTargetType of anything else is invalid: a call,
 * import.meta, an operator, a literal, a parenthesized pattern, an optional chain, a rest with an
 * initializer), but TypeScript's assertions, which are refused; in a binding a refusal (the grammar
 * takes only names and patterns there). False either way. */
static bool ta_pattern_bad_target(ta_pattern_walk *walk, const ta_pattern_element *element)
{
    bool invalid = walk->kind == TA_TREE_BIND_ASSIGN && !ta_pattern_asserted(walk, &element->target);
    return invalid ? ta_tree_early_error(walk->lowering, &element->target, "Invalid destructuring assignment target") : false;
}

/* The value in slot replaced by the initializer's when it is undefined. */
static bool ta_pattern_default(ta_pattern_walk *walk, uint32_t slot, const ta_pattern_element *element)
{
    if (!element->has_initializer) return true;
    uint32_t value = ta_pattern_expression(walk, &element->initializer);
    if (value == 0) return false;
    uint8_t type = walk->ir->nodes[value].type;
    if (type == TA_IR_NEVER) return false;
    if (type == TA_VOID) value = ta_ir_box(walk->ir, value, walk->site);
    uint32_t set = ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, value});
    ta_ir_attach(walk->ir, walk->frames[walk->depth - 1].list,
                 ta_pattern_when(walk, ta_pattern_is(walk, slot, TA_VOID), (ta_ir_children){&set, 1}));
    return true;
}

/* Starts destructuring the value in source by the pattern at node: a frame of the stack, and the
 * code that opens it (RequireObjectCoercible, GetIterator). */
/* The frame's iterator follows the protocol: no built-in iterator stands for it. */
static uint32_t ta_pattern_protocol(ta_pattern_walk *walk, const ta_pattern_frame *frame)
{
    return ta_pattern_not(walk, ta_pattern_get(walk, frame->cursor, TA_BOOLEAN));
}

/* GetIterator(source) and its next method into the frame's iterator record, done cleared: one
 * statement, or 0 (7.4.2, 7.4.3). A string, an array whose @@iterator is the built-in one, a
 * collection or an iterator steps its built-in iterator in the cursor instead, as a for-of does. */
static uint32_t ta_pattern_open(ta_pattern_walk *walk, ta_pattern_frame *frame)
{
    ta_ir *ir = walk->ir;
    frame->iterator = ta_pattern_local(walk, TA_DYNAMIC);
    frame->next = ta_pattern_local(walk, TA_DYNAMIC);
    frame->step = ta_pattern_local(walk, TA_DYNAMIC);
    frame->done = ta_pattern_local(walk, TA_BOOLEAN);
    frame->cursor = ta_pattern_local(walk, TA_ITERATOR);
    if (frame->iterator == UINT32_MAX || frame->next == UINT32_MAX || frame->step == UINT32_MAX || frame->done == UINT32_MAX ||
        frame->cursor == UINT32_MAX)
        return 0;
    uint32_t method = ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = frame->source, .kind = TA_SYMBOL,
        .key = TA_WELL_KNOWN_ITERATOR, .site = walk->site});
    uint32_t opening[] = {
        ta_pattern_set(walk, (ta_pattern_store){frame->next, TA_DYNAMIC, method}),
        ta_pattern_set(walk, (ta_pattern_store){frame->iterator, TA_DYNAMIC, ta_pattern_call(walk, frame->source, frame->next)}),
        ta_pattern_set(walk, (ta_pattern_store){frame->next, TA_DYNAMIC, ta_pattern_read(walk, frame->iterator, TA_FIELD_NEXT)}),
    };
    uint32_t made[] = {ta_pattern_get(walk, frame->source, TA_DYNAMIC), ta_pattern_boolean(walk, TA_ITER_PROTOCOL)};
    uint32_t statements[] = {
        ta_pattern_set(walk, (ta_pattern_store){frame->cursor, TA_ITERATOR,
            ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_ITER_MAKE, TA_ITERATOR, (ta_ir_children){made, 2}})}),
        ta_pattern_when(walk, ta_pattern_protocol(walk, frame), (ta_ir_children){opening, 3}),
        /* A pattern in a loop opens a new iterator each time. */
        ta_pattern_set(walk, (ta_pattern_store){frame->done, TA_BOOLEAN, ta_pattern_boolean(walk, 0)}),
    };
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 3}});
}

/* The built-in iterator's next value into the frame's step: the end marker, distinct from a
 * yielded undefined, when it is done. */
static uint32_t ta_pattern_built_in_step(ta_pattern_walk *walk, const ta_pattern_frame *frame)
{
    uint32_t cursor = ta_pattern_get(walk, frame->cursor, TA_ITERATOR);
    return ta_pattern_set(walk, (ta_pattern_store){frame->step, TA_DYNAMIC,
        ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_ITER_STEP, TA_DYNAMIC, (ta_ir_children){&cursor, 1}})});
}

/* Where each value of a drained iterator goes: appended to an array, or added to a collection of
 * the kind (a Map's or a WeakMap's value an entry, its [0] and [1] the key and the value). */
typedef struct {
    uint32_t local;
    uint8_t kind; /* TA_ARRAY, TA_SET, TA_MAP, TA_WEAK_SET or TA_WEAK_MAP */
} ta_pattern_sink;

/* One value, in the frame's step, put into the sink: a statement. */
static uint32_t ta_pattern_put(ta_pattern_walk *walk, const ta_pattern_frame *frame, const ta_pattern_sink *sink)
{
    ta_ir *ir = walk->ir;
    uint32_t target = ta_pattern_get(walk, sink->local, sink->kind);
    if (sink->kind == TA_ARRAY || sink->kind == TA_SET || sink->kind == TA_WEAK_SET) {
        uint32_t value = ta_pattern_get(walk, frame->step, TA_DYNAMIC);
        uint16_t intrinsic = sink->kind == TA_ARRAY ? TA_INTRINSIC_ARRAY_APPEND : sink->kind == TA_SET ? TA_INTRINSIC_SET_ADD_VALUE :
            TA_INTRINSIC_WEAK_SET_ADD;
        uint8_t result = sink->kind == TA_ARRAY ? TA_BOOLEAN : sink->kind;
        return ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){intrinsic, result,
            (ta_ir_children){(uint32_t[]){target, value}, 2}})});
    }
    /* An entry is an object (a TypeError otherwise), read at 0 and 1 (24.1.1.2 AddEntriesFromIterable). */
    uint32_t entry = ta_pattern_get(walk, frame->step, TA_DYNAMIC);
    uint32_t checked = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){
        TA_INTRINSIC_REQUIRE_OBJECT, TA_DYNAMIC, (ta_ir_children){&entry, 1}})});
    uint32_t keys[2];
    for (int32_t index = 0; index < 2; ++index) {
        uint32_t read[] = {ta_pattern_get(walk, frame->step, TA_DYNAMIC),
            ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)index}), walk->site)};
        keys[index] = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_PROPERTY_READ, TA_DYNAMIC, (ta_ir_children){read, 2}});
    }
    uint16_t intrinsic = sink->kind == TA_MAP ? TA_INTRINSIC_MAP_SET : TA_INTRINSIC_WEAK_MAP_SET;
    uint32_t set = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){intrinsic, sink->kind,
        (ta_ir_children){(uint32_t[]){target, keys[0], keys[1]}, 3}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){checked, set}, 2}});
}

/* Steps the frame's iterator to its end, putting each value into the sink: one statement. done is
 * set before each next, so a throw from the iterator leaves it done (7.4.6); it is cleared before a
 * value goes into a collection, so a throw there closes the iterator (the guard's). */
static uint32_t ta_pattern_drain(ta_pattern_walk *walk, const ta_pattern_frame *frame, const ta_pattern_sink *sink)
{
    ta_ir *ir = walk->ir;
    uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t again = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    uint32_t truth = ta_pattern_read(walk, frame->step, TA_FIELD_DONE);
    uint32_t protocol[] = {
        ta_pattern_set(walk, (ta_pattern_store){frame->step, TA_DYNAMIC, ta_pattern_call(walk, frame->iterator, frame->next)}),
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done,
            .condition = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_VALUE_TRUTH, TA_BOOLEAN, (ta_ir_children){&truth, 1}})}),
        ta_pattern_set(walk, (ta_pattern_store){frame->step, TA_DYNAMIC, ta_pattern_read(walk, frame->step, TA_FIELD_VALUE)}),
    };
    uint32_t built_in[] = {
        ta_pattern_built_in_step(walk, frame),
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done, .condition = ta_pattern_is(walk, frame->step, 0)}),
    };
    bool array = sink->kind == TA_ARRAY;
    uint32_t body[] = {
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done, .condition = ta_pattern_get(walk, frame->done, TA_BOOLEAN)}),
        ta_pattern_set(walk, (ta_pattern_store){frame->done, TA_BOOLEAN, ta_pattern_boolean(walk, 1)}),
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_pattern_protocol(walk, frame),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {protocol, 3}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {built_in, 2}})}),
        array ? ta_pattern_put(walk, frame, sink) : ta_pattern_set(walk, (ta_pattern_store){frame->done, TA_BOOLEAN, ta_pattern_boolean(walk, 0)}),
        array ? ta_pattern_set(walk, (ta_pattern_store){frame->done, TA_BOOLEAN, ta_pattern_boolean(walk, 0)}) : ta_pattern_put(walk, frame, sink),
        ta_ir_br(ir, (ta_ir_br_fields){.label = again}),
    };
    ta_ir_attach_all(ir, again, (ta_ir_children){body, sizeof body / sizeof body[0]});
    ta_ir_attach(ir, done, again);
    return done;
}

static bool ta_pattern_push(ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *node, uint32_t source)
{
    if (walk->depth == walk->frame_capacity) {
        ta_pattern_frame *grown = ta_tree_grow_table(walk->lowering,
            (ta_tree_growth){walk->frames, walk->depth, &walk->frame_capacity, sizeof *grown});
        if (grown == NULL) return false;
        walk->frames = grown;
    }
    ta_ir *ir = walk->ir;
    ta_grammar_symbol symbol = ta_pattern_symbol(walk, node);
    ta_pattern_frame *frame = &walk->frames[walk->depth++];
    *frame = (ta_pattern_frame){.child = *node, .source = source, .first_key = walk->key_count,
        .array = symbol == TA_GRAMMAR_array_pattern || symbol == TA_GRAMMAR_array};
    frame->has_child = ta_pattern_first_child(walk, &frame->child);
    frame->list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    if (!frame->array) {
        /* An object pattern with a rest keeps its keys for it. */
        tinyparse_tree_cursor_storage member = frame->child;
        bool more = frame->has_child;
        while (more) {
            tinyparse_tree_cursor_storage inner = member;
            ta_grammar_symbol kind = ta_pattern_symbol(walk, &member);
            if ((kind == TA_GRAMMAR_pattern_property || kind == TA_GRAMMAR_object_member) && ta_pattern_first_child(walk, &inner)) {
                ta_grammar_symbol first = ta_pattern_symbol(walk, &inner);
                if (first == TA_GRAMMAR_rest_pattern || first == TA_GRAMMAR_spread_element) frame->rest_keys = true;
            }
            more = tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&member);
        }
        if (walk->depth == 2 && walk->non_nullish) return true;
        ta_bytes text = ta_text("Cannot destructure undefined or null");
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){walk->lowering->place, walk->lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = text}}, &offset))
            return false;
        walk->lowering->program->exception_tag = true;
        uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR,
            .message = (int32_t)offset, .site = walk->site});
        ta_ir_attach(ir, frame->list, ta_pattern_when(walk, ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = source}),
                                                      (ta_ir_children){&thrown, 1}));
        return true;
    }
    uint32_t opened = ta_pattern_open(walk, frame);
    if (opened == 0) return false;
    /* Opened before the guarded elements, in the enclosing list: an iterator that fails to open is
     * not closed (8.6.2, IteratorBindingInitialization runs after GetIterator). */
    ta_ir_attach(ir, walk->frames[walk->depth - 2].list, opened);
    return true;
}

/* IteratorStep and IteratorValue into slot: undefined once the iterator is done. done is set
 * before next is called and cleared only when a value was read, so a throw in either leaves the
 * iterator done (7.4.6, 7.4.8). */
static uint32_t ta_pattern_step(ta_pattern_walk *walk, const ta_pattern_frame *frame, uint32_t slot)
{
    ta_ir *ir = walk->ir;
    uint32_t truth = ta_pattern_read(walk, frame->step, TA_FIELD_DONE);
    uint32_t value = ta_pattern_read(walk, frame->step, TA_FIELD_VALUE);
    uint32_t read = ta_pattern_set(walk, (ta_pattern_store){frame->step, TA_DYNAMIC, value});
    uint32_t protocol[] = {
        ta_pattern_set(walk, (ta_pattern_store){frame->step, TA_DYNAMIC, ta_pattern_call(walk, frame->iterator, frame->next)}),
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
            .condition = ta_pattern_not(walk, ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_VALUE_TRUTH, TA_BOOLEAN, (ta_ir_children){&truth, 1}})),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&read, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){
                ta_pattern_set(walk, (ta_pattern_store){frame->step, TA_DYNAMIC, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(0), .type = TA_DYNAMIC})})}, 1}})}),
    };
    uint32_t built_in = ta_pattern_built_in_step(walk, frame);
    uint32_t finished = ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, ta_pattern_undefined(walk)});
    uint32_t taken[] = {
        ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, ta_pattern_get(walk, frame->step, TA_DYNAMIC)}),
        ta_pattern_set(walk, (ta_pattern_store){frame->done, TA_BOOLEAN, ta_pattern_boolean(walk, 0)}),
    };
    /* step holds the value, or the end marker when the iterator is done. */
    uint32_t stepping[] = {
        ta_pattern_set(walk, (ta_pattern_store){frame->done, TA_BOOLEAN, ta_pattern_boolean(walk, 1)}),
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_pattern_protocol(walk, frame),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {protocol, 2}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&built_in, 1}})}),
        ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_pattern_is(walk, frame->step, 0),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&finished, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {taken, 2}})}),
    };
    uint32_t undefined = ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, ta_pattern_undefined(walk)});
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_pattern_get(walk, frame->done, TA_BOOLEAN),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&undefined, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {stepping, 3}})});
}

/* The iterator's remaining values in a new array, into slot. */
static bool ta_pattern_rest(ta_pattern_walk *walk, const ta_pattern_frame *frame, uint32_t slot)
{
    uint32_t list = ta_pattern_local(walk, TA_ARRAY);
    if (list == UINT32_MAX) return false;
    uint32_t steps[] = {
        ta_pattern_set(walk, (ta_pattern_store){list, TA_ARRAY, ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_ARRAY_NEW, TA_ARRAY, (ta_ir_children){0}})}),
        ta_pattern_drain(walk, frame, &(ta_pattern_sink){list, TA_ARRAY}),
        ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, ta_pattern_get(walk, list, TA_ARRAY)}),
    };
    ta_ir_attach_all(walk->ir, frame->list, (ta_ir_children){steps, 3});
    return true;
}

/* IteratorClose (7.4.11) of the frame's iterator when it is not done: its return method, when it
 * has one, called and its result required to be an object. */
static uint32_t ta_pattern_return(ta_pattern_walk *walk, const ta_pattern_frame *frame, uint32_t method)
{
    ta_ir *ir = walk->ir;
    uint32_t key = ta_pattern_string(walk, (ta_literal){.kind = TA_WORD, .text = ta_text("return")});
    if (key == 0) return 0;
    uint32_t read[] = {ta_pattern_get(walk, frame->iterator, TA_DYNAMIC), key};
    uint32_t call = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_pattern_call(walk, frame->iterator, method)});
    uint32_t closing[] = {
        ta_pattern_set(walk, (ta_pattern_store){method, TA_DYNAMIC, ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_PROPERTY_READ, TA_DYNAMIC, (ta_ir_children){read, 2}})}),
        ta_pattern_when(walk, ta_pattern_not(walk, ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = method})),
                        (ta_ir_children){&call, 1}),
    };
    /* A built-in iterator has no return method. */
    uint32_t open = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_AND, .type = TA_BOOLEAN,
        .left = ta_pattern_not(walk, ta_pattern_get(walk, frame->done, TA_BOOLEAN)), .right = ta_pattern_protocol(walk, frame)});
    return ta_pattern_when(walk, open, (ta_ir_children){closing, 2});
}

/* An array pattern's elements run inside a try: a throw closes the iterator, whatever the close
 * does, and is thrown again; the end closes it when it is not done. */
static uint32_t ta_pattern_guard(ta_pattern_walk *walk, const ta_pattern_frame *frame)
{
    ta_ir *ir = walk->ir;
    uint32_t thrown = ta_pattern_local(walk, TA_DYNAMIC), method = ta_pattern_local(walk, TA_DYNAMIC);
    if (thrown == UINT32_MAX || method == UINT32_MAX) return 0;
    walk->lowering->program->exception_tag = true;
    /* block normal { thrown = block caught { try (caught) { elements } br normal } ...throw path } */
    uint32_t normal = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    ta_ir_attach(ir, caught, ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID,
                                                                          .body = {&frame->list, 1}}));
    ta_ir_attach(ir, caught, ta_ir_br(ir, (ta_ir_br_fields){.label = normal}));
    ta_ir_attach(ir, normal, ta_pattern_set(walk, (ta_pattern_store){thrown, TA_DYNAMIC, caught}));
    /* What the close throws is dropped: block ignored { drop(block failed { try (failed) { close } br ignored }) } */
    uint32_t closing = ta_pattern_return(walk, frame, method);
    if (closing == 0) return 0;
    uint32_t ignored = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t failed = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    ta_ir_attach(ir, failed, ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = failed, .type = TA_VOID,
                                                                          .body = {&closing, 1}}));
    ta_ir_attach(ir, failed, ta_ir_br(ir, (ta_ir_br_fields){.label = ignored}));
    ta_ir_attach(ir, ignored, ta_ir_drop(ir, (ta_ir_drop_fields){.value = failed}));
    ta_ir_attach(ir, normal, ignored);
    uint32_t again = ta_pattern_get(walk, thrown, TA_DYNAMIC);
    ta_ir_attach(ir, normal, ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .site = walk->site, .values = {&again, 1}}));
    uint32_t ending = ta_pattern_return(walk, frame, method);
    if (ending == 0) return 0;
    uint32_t statements[] = {normal, ending};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 2}});
}

/* An array pattern a generator's return can leave from (ta_pattern_mark): its guarded code in the
 * cleanup's entry, the kind normal before it; after it, an exit closes the iterator when it is not
 * done (IteratorClose of a return completion: what the close throws, or a result that is not an
 * object, is thrown) and goes on through the dispatch. */
static uint32_t ta_pattern_cleanup(ta_pattern_walk *walk, const ta_pattern_frame *frame, uint32_t guarded)
{
    ta_ir *ir = walk->ir;
    uint32_t entry = frame->cleanup, kind = ir->nodes[entry].index;
    uint32_t method = ta_pattern_local(walk, TA_DYNAMIC);
    if (method == UINT32_MAX) return 0;
    uint32_t closing = ta_pattern_return(walk, frame, method);
    if (closing == 0) return 0;
    ta_ir_attach(ir, entry, guarded);
    uint32_t statements[] = {
        ta_pattern_set(walk, (ta_pattern_store){kind, TA_BOOLEAN, ta_pattern_boolean(walk, 0)}),
        entry,
        ta_pattern_when(walk, ta_pattern_get(walk, kind, TA_BOOLEAN), (ta_ir_children){&closing, 1}),
        entry + 1,
    };
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 4}});
}

/* An object pattern's property key: a constant, or a computed key's ToPropertyKey; kept in a
 * local when the pattern has a rest. */
static uint32_t ta_pattern_key(ta_pattern_walk *walk, ta_pattern_frame *frame, const tinyparse_tree_cursor_storage *key)
{
    ta_ir *ir = walk->ir;
    tinyparse_tree_cursor_storage inner = *key;
    if (ta_pattern_symbol(walk, &inner) == TA_GRAMMAR_property_key && !ta_pattern_first_child(walk, &inner)) return 0;
    ta_grammar_symbol symbol = ta_pattern_symbol(walk, &inner);
    uint32_t value;
    if (symbol == TA_GRAMMAR_identifier_name || symbol == TA_GRAMMAR_identifier) {
        value = ta_tree_name_string(walk->lowering, &inner);
    } else if (symbol == TA_GRAMMAR_string || symbol == TA_GRAMMAR_number) {
        value = ta_pattern_expression(walk, &inner);
    } else if (symbol == TA_GRAMMAR_computed_property_name) {
        tinyparse_tree_cursor_storage expression = inner;
        if (!ta_tree_child(walk->lowering, TA_GRAMMAR_FIELD_expression, &expression)) return 0;
        value = ta_pattern_expression(walk, &expression);
        if (value == 0) return 0;
        value = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_PROPERTY_NAME, TA_DYNAMIC, (ta_ir_children){&value, 1}});
        uint32_t slot = ta_pattern_local(walk, TA_DYNAMIC);
        if (slot == UINT32_MAX) return 0;
        ta_ir_attach(ir, frame->list, ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, value}));
        value = ta_pattern_get(walk, slot, TA_DYNAMIC);
    } else return 0;
    if (value == 0 || !frame->rest_keys) return value;
    if (walk->key_count == walk->key_capacity) {
        uint32_t *grown = ta_tree_grow_table(walk->lowering,
            (ta_tree_growth){walk->keys, walk->key_count, &walk->key_capacity, sizeof *grown});
        if (grown == NULL) return 0;
        walk->keys = grown;
    }
    uint32_t slot = ta_pattern_local(walk, TA_DYNAMIC);
    if (slot == UINT32_MAX) return 0;
    ta_ir_attach(ir, frame->list, ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, value}));
    walk->keys[walk->key_count++] = slot;
    ++frame->key_count;
    return ta_pattern_get(walk, slot, TA_DYNAMIC);
}

/* The object rest: a copy of the source's own enumerable properties without the keys the pattern
 * named before it (14.3.3.3, CopyDataProperties), made by the hidden native OBJECT_REST from the list
 * [source, excluded keys...], which skips those keys before it reads them. */
static bool ta_pattern_object_rest(ta_pattern_walk *walk, const ta_pattern_frame *frame, uint32_t slot)
{
    ta_ir *ir = walk->ir;
    uint32_t list = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_ARRAY_NEW, TA_ARRAY, (ta_ir_children){0}});
    for (uint32_t index = 0; index <= frame->key_count; ++index) {
        uint32_t appended[] = {list, index == 0 ? ta_pattern_get(walk, frame->source, TA_DYNAMIC) :
            ta_pattern_get(walk, walk->keys[frame->first_key + index - 1], TA_DYNAMIC)};
        list = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_ARRAY_APPEND, TA_ARRAY, (ta_ir_children){appended, 2}});
    }
    uint32_t boxed = ta_ir_box(ir, list, walk->site);
    uint32_t made = boxed ? ta_tree_native(walk->lowering, &(ta_tree_native_call){TA_NATIVE_OBJECT_REST, 1, walk->site, &boxed}) : 0;
    if (made == 0) return false;
    ta_ir_attach(ir, frame->list, ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, made}));
    return true;
}

/* An object pattern's member: its key and element. */
static bool ta_pattern_property(ta_pattern_walk *walk, const tinyparse_tree_cursor_storage *member, ta_pattern_element *element)
{
    const ta_tree_lowering *lowering = walk->lowering;
    ta_pattern_frame *frame = &walk->frames[walk->depth - 1];
    tinyparse_tree_cursor_storage inner = *member, key = *member, value = *member;
    if (!ta_pattern_first_child(walk, &inner)) return false;
    ta_grammar_symbol first = ta_pattern_symbol(walk, &inner);
    if (first == TA_GRAMMAR_rest_pattern || first == TA_GRAMMAR_spread_element) {
        if (!ta_pattern_read_element(walk, &inner, element)) return false;
        /* An object rest binds a name or, in an assignment, a member: never a pattern. */
        if (ta_pattern_is_pattern(walk, &element->target))
            return ta_tree_early_error(walk->lowering, &element->target, "Invalid destructuring assignment target");
        return true;
    }
    /* A method, getter or setter makes the object literal no pattern (13.15.1). */
    if (first == TA_GRAMMAR_method_definition) return ta_tree_early_error(walk->lowering, member, "Invalid destructuring assignment target");
    tinyparse_tree_cursor_storage holder = *member;
    if (first == TA_GRAMMAR_pair) {
        holder = inner;
        key = inner;
        value = inner;
    }
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_shorthand, &key)) {
        /* { name } or { name = initializer }: the name is the key and the target. */
        *element = (ta_pattern_element){.target = key, .initializer = holder};
        element->has_initializer = ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &element->initializer);
    } else {
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_key, &key) || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value) ||
            !ta_pattern_read_element(walk, &value, element) || element->rest) return false;
    }
    element->key = ta_pattern_key(walk, frame, &key);
    return element->key != 0;
}

/* Binds what the walk is at: the frame on top's next element, or its end. false refuses. */
static bool ta_pattern_advance(ta_pattern_walk *walk)
{
    ta_ir *ir = walk->ir;
    ta_pattern_frame *frame = &walk->frames[walk->depth - 1];
    if (!frame->has_child) {
        uint32_t finished = frame->list;
        if (frame->array) finished = ta_pattern_guard(walk, frame);
        if (finished != 0 && frame->array && frame->cleanup != 0) finished = ta_pattern_cleanup(walk, frame, finished);
        if (finished == 0) return false;
        walk->key_count = frame->first_key;
        --walk->depth;
        ta_ir_attach(ir, walk->frames[walk->depth - 1].list, finished);
        return true;
    }
    tinyparse_tree_cursor_storage node = frame->child;
    frame->has_child = tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&frame->child);
    ta_grammar_symbol symbol = ta_pattern_symbol(walk, &node);
    ta_pattern_element element;
    uint32_t key = 0;
    if (frame->array) {
        if (symbol == TA_GRAMMAR_TOKEN_COMMA) {
            /* An elision: a step whose value nobody reads. */
            if (!frame->filled) {
                uint32_t hole = ta_pattern_local(walk, TA_DYNAMIC);
                if (hole == UINT32_MAX) return false;
                ta_ir_attach(ir, frame->list, ta_pattern_step(walk, frame, hole));
            }
            frame->filled = false;
            return true;
        }
        if (symbol != TA_GRAMMAR_pattern_element && symbol != TA_GRAMMAR_array_element) return true;
        frame->filled = true;
        if (!ta_pattern_read_element(walk, &node, &element)) return false;
        /* A rest is the last element. */
        if (element.rest && frame->has_child) {
            tinyparse_tree_cursor_storage after = frame->child;
            do {
                ta_grammar_symbol next = ta_pattern_symbol(walk, &after);
                if (next == TA_GRAMMAR_TOKEN_COMMA || next == TA_GRAMMAR_pattern_element || next == TA_GRAMMAR_array_element)
                    return ta_tree_early_error(walk->lowering, &node, "Rest element must be last element");
            } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&after));
        }
    } else {
        if (symbol != TA_GRAMMAR_pattern_property && symbol != TA_GRAMMAR_object_member) return true;
        if (!ta_pattern_property(walk, &node, &element)) return false;
        frame = &walk->frames[walk->depth - 1];
        key = element.key;
        if (element.rest && frame->has_child) {
            tinyparse_tree_cursor_storage after = frame->child;
            do {
                ta_grammar_symbol next = ta_pattern_symbol(walk, &after);
                if (next == TA_GRAMMAR_pattern_property || next == TA_GRAMMAR_object_member || next == TA_GRAMMAR_TOKEN_COMMA)
                    return ta_tree_early_error(walk->lowering, &node, "Rest element must be last element");
            } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&after));
        }
    }
    bool nested = ta_pattern_is_pattern(walk, &element.target);
    ta_grammar_symbol target = ta_pattern_symbol(walk, &element.target);
    if (!nested && target != TA_GRAMMAR_identifier && !(walk->kind == TA_TREE_BIND_ASSIGN && target == TA_GRAMMAR_member_or_call))
        return ta_pattern_bad_target(walk, &element);
    if (!nested && target == TA_GRAMMAR_member_or_call &&
        (ta_pattern_optional_chain(walk, &element.target) || ta_pattern_call_chain(walk, &element.target)))
        return ta_pattern_bad_target(walk, &element);
    ta_pattern_reference reference;
    if (!nested && !ta_pattern_prepare(walk, &element.target, &reference)) return false;
    frame = &walk->frames[walk->depth - 1];
    uint32_t slot = ta_pattern_local(walk, TA_DYNAMIC);
    if (slot == UINT32_MAX) return false;
    ta_tree_field_contract field = {.slot = UINT32_MAX};
    if (!element.rest) field = ta_tree_pattern_field(walk->lowering, &node);
    if (frame->array && element.rest) {
        if (!ta_pattern_rest(walk, frame, slot)) return false;
    } else if (frame->array) {
        ta_ir_attach(ir, frame->list, ta_pattern_step(walk, frame, slot));
    } else if (element.rest) {
        if (!ta_pattern_object_rest(walk, frame, slot)) return false;
    } else if (frame->multi != NULL) {
        if (frame->multi_index >= frame->multi->consumed) return false;
        uint32_t ordinal = frame->multi->fields[frame->multi_index++];
        if (ordinal >= frame->multi->count) return false;
        uint32_t value = ta_tree_multi_result_lane(walk->lowering, frame->multi, ordinal);
        if (value == 0) return false;
        if (ir->nodes[value].type != TA_DYNAMIC) {
            value = ta_ir_box(ir, value, walk->site);
            if (value == 0) return false;
        }
        ta_ir_attach(ir, frame->list, ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, value}));
    } else {
        uint32_t read[] = {ta_pattern_get(walk, frame->source, TA_DYNAMIC), key, ta_pattern_boolean(walk, (int32_t)field.slot)};
        uint32_t value = ta_pattern_intrinsic(walk, (ta_pattern_call_fields){
            field.slot == UINT32_MAX ? TA_INTRINSIC_PROPERTY_READ : TA_INTRINSIC_SHAPE_READ,
            TA_DYNAMIC, (ta_ir_children){read, field.slot == UINT32_MAX ? 2u : 3u}});
        ta_ir_attach(ir, frame->list, ta_pattern_set(walk, (ta_pattern_store){slot, TA_DYNAMIC, value}));
    }
    if (!ta_pattern_default(walk, slot, &element)) return false;
    if (nested) return ta_pattern_push(walk, &element.target, slot);
    uint32_t value = ta_pattern_get(walk, slot, TA_DYNAMIC), statement;
    value = ta_tree_check_field(walk->lowering, value, field);
    if (reference.member || reference.super) value = ta_tree_check_field_write(walk->lowering, value, reference.field);
    if (value == 0) return false;
    if (reference.super) statement = ta_tree_super_set(walk->lowering, &reference.place, value);
    else if (reference.member) {
        uint32_t written[] = {ta_pattern_get(walk, reference.object, TA_DYNAMIC), ta_pattern_get(walk, reference.key, TA_DYNAMIC), value};
        statement = ta_ir_drop(ir, (ta_ir_drop_fields){.value =
            ta_pattern_intrinsic(walk, (ta_pattern_call_fields){TA_INTRINSIC_PROPERTY_WRITE, TA_DYNAMIC, (ta_ir_children){written, 3}})});
    } else {
        statement = ta_pattern_bind_name(walk, &(ta_pattern_name_binding){.name = element.target, .value = value,
            .present = reference.present, .typed = field.value_type != 0});
    }
    if (statement == 0) return false;
    ta_ir_attach(ir, walk->frames[walk->depth - 1].list, statement);
    return true;
}

static ta_tree_multi_result *ta_tree_multi_result_edit(ta_tree_lowering *lowering, uint32_t value)
{
    for (uint32_t at = lowering->multi_result_count; at-- > 0;)
        if (lowering->multi_results[at].value == value) return &lowering->multi_results[at];
    return NULL;
}

bool ta_tree_bind(ta_tree_lowering *lowering, const ta_tree_bind_request *binding)
{
    /* Not cleared: every declaration binds through here, and its arrays are written below depth,
     * key_count and taken before they are read. */
    ta_pattern_walk walk;
    walk.lowering = lowering;
    walk.ir = &lowering->ir;
    walk.kind = binding->kind;
    walk.site = ta_tree_site(lowering, &binding->target);
    walk.frames = walk.inline_frames;
    walk.frame_capacity = TA_PATTERN_INITIAL_DEPTH;
    walk.keys = walk.inline_keys;
    walk.key_capacity = TA_PATTERN_INITIAL_KEYS;
    walk.depth = walk.key_count = walk.shared_used = 0;
    walk.taken = (ta_tree_slots){0};
    walk.shared = false;
    walk.non_nullish = false;
    ta_ir *ir = &lowering->ir;
    ta_pattern_element element;
    if (!ta_pattern_read_element(&walk, &binding->target, &element)) return false;
    if (element.rest && binding->kind != TA_TREE_BIND_PARAMETER) return false;
    uint32_t value = binding->value ? binding->value : ta_pattern_undefined(&walk);
    if (value == 0) return false;
    bool nested = ta_pattern_is_pattern(&walk, &element.target);
    ta_grammar_symbol target = ta_pattern_symbol(&walk, &element.target);
    const ta_tree_multi_result *multi = ta_tree_multi_result_at(lowering, value);
    if (multi != NULL) {
        if (multi->consumer == TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ && !nested &&
            !element.has_initializer && target == TA_GRAMMAR_identifier) {
            uint32_t declared = ta_pattern_binding(&walk, &element.target, true);
            if (declared == TA_RESOLVE_NONE || declared >= lowering->resolved->binding_count) return false;
            const ta_resolved_binding *entry = &lowering->resolved->bindings[declared];
            if (entry->captured || entry->assigned || entry->redeclared || entry->exported) return false;
            uint32_t statement = ta_pattern_bind_name(&walk, &(ta_pattern_name_binding){
                .name = element.target, .value = ta_pattern_undefined(&walk),
                .typed = entry->kind == TA_BIND_LET || entry->kind == TA_BIND_CONST});
            if (statement == 0) return false;
            const ta_tree_local *local = ta_pattern_find_local(&walk, declared);
            ta_tree_multi_result *pending = ta_tree_multi_result_edit(lowering, value);
            if (local == NULL || pending == NULL) return false;
            pending->local = local->slot;
            uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
            if (root == 0) return false;
            ta_ir_attach(ir, root, multi->value);
            ta_ir_attach(ir, root, statement);
            return ta_tree_push(lowering, root);
        }
        if (multi->consumer != TA_SPECIALIZATION_CONSUMER_DESTRUCTURE || !nested ||
            target != TA_GRAMMAR_object_pattern || element.has_initializer) return false;
        walk.non_nullish = true;
        walk.frames[0] = (ta_pattern_frame){.list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID})};
        walk.depth = 1;
        uint32_t root = walk.frames[0].list;
        ta_ir_attach(ir, root, multi->value);
        if (!ta_pattern_push(&walk, &element.target, 0)) return false;
        walk.frames[1].multi = multi;
        walk.frames[1].multi_index = 0;
        while (walk.depth > 1)
            if (!ta_pattern_advance(&walk) || ir->failed) return false;
        return ta_pattern_done(&walk, ta_tree_push(lowering, root));
    }
    /* A name with no default: bound to the value as it is, a declaration's local of its type. */
    if (!nested && !element.has_initializer && target == TA_GRAMMAR_identifier)
        return ta_tree_push(lowering, ta_pattern_bind_name(&walk, &(ta_pattern_name_binding){.name = element.target,
            .value = value, .typed = binding->kind == TA_TREE_BIND_LET || binding->kind == TA_TREE_BIND_CONST,
            .uninitialized = binding->value == 0 && binding->kind == TA_TREE_BIND_LET}));
    bool member = walk.kind == TA_TREE_BIND_ASSIGN && target == TA_GRAMMAR_member_or_call;
    if (!nested && target != TA_GRAMMAR_identifier && !member) return false;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_IR_NEVER) return false;
    if (type == TA_VOID) value = ta_ir_box(ir, value, walk.site);
    /* A typed value that is neither dynamic nor null is never null or undefined: TA_VOID was boxed
     * above, TA_NULL and TA_DYNAMIC may hold either, TA_IR_NEVER does not complete, and every
     * other type is a proven value. */
    walk.non_nullish = ir->nodes[value].type != TA_DYNAMIC && ir->nodes[value].type != TA_NULL;
    /* The root frame: a sequence the pattern's statements go into; never popped. */
    walk.frames[0] = (ta_pattern_frame){.list = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID})};
    walk.depth = 1;
    uint32_t root = walk.frames[0].list;
    uint32_t slot = ta_pattern_local(&walk, TA_DYNAMIC);
    if (slot == UINT32_MAX) return false;
    ta_ir_attach(ir, root, ta_pattern_set(&walk, (ta_pattern_store){slot, TA_DYNAMIC, value}));
    if (!ta_pattern_default(&walk, slot, &element)) return false;
    if (!nested) {
        /* A member (for (o.k in e)): its object and key after the value (14.7.5.7 step 6.h.i). */
        ta_pattern_reference reference;
        if (!ta_pattern_prepare(&walk, &element.target, &reference)) return false;
        uint32_t statement;
        uint32_t assigned = ta_tree_check_field_write(lowering, ta_pattern_get(&walk, slot, TA_DYNAMIC), reference.field);
        if (assigned == 0) return false;
        if (reference.super) statement = ta_tree_super_set(lowering, &reference.place, assigned);
        else if (reference.member) {
            uint32_t written[] = {ta_pattern_get(&walk, reference.object, TA_DYNAMIC), ta_pattern_get(&walk, reference.key, TA_DYNAMIC),
                assigned};
            statement = ta_ir_drop(ir, (ta_ir_drop_fields){.value =
                ta_pattern_intrinsic(&walk, (ta_pattern_call_fields){TA_INTRINSIC_PROPERTY_WRITE, TA_DYNAMIC, (ta_ir_children){written, 3}})});
        } else
            statement = ta_pattern_bind_name(&walk, &(ta_pattern_name_binding){.name = element.target,
                .value = assigned, .present = reference.present});
        if (statement == 0) return false;
        ta_ir_attach(ir, root, statement);
        return ta_pattern_done(&walk, ta_tree_push(lowering, root));
    }
    if (!ta_pattern_push(&walk, &element.target, slot)) return false;
    while (walk.depth > 1)
        if (!ta_pattern_advance(&walk) || ir->failed) return false;
    return ta_pattern_done(&walk, ta_tree_push(lowering, root));
}

/* Coverage: the walk does not enter a pattern (its caller binds it with ta_tree_bind), but every
 * node of it needs a row for its function to move. */
static const ta_tree_case ta_tree_pattern_rows[] = {
    {TA_GRAMMAR_binding_target, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_array_pattern, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_object_pattern, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_pattern_element, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_pattern_property, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_rest_pattern, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_rest_parameter, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_property_key, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_computed_property_name, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_identifier_name, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LEFT_BRACKET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_RIGHT_BRACKET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_COLON, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_DOT_DOT_DOT, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_pattern_cases = {ta_tree_pattern_rows, sizeof ta_tree_pattern_rows / sizeof ta_tree_pattern_rows[0]};

/* A spread runs no expression of its frame once its value is evaluated, which may spread or build a
 * collection itself: it takes the function's collection slots, shared by every such site. */
uint32_t ta_tree_spread(ta_tree_lowering *lowering, const ta_tree_spread_request *request)
{
    ta_pattern_walk walk = {.lowering = lowering, .ir = &lowering->ir, .site = request->site, .shared = true};
    ta_ir *ir = walk.ir;
    uint32_t value = request->value;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_IR_NEVER) return 0;
    if (type == TA_VOID) value = ta_ir_box(ir, value, walk.site);
    ta_pattern_frame frame = {.source = ta_pattern_local(&walk, TA_DYNAMIC)};
    if (frame.source == UINT32_MAX) return 0;
    uint32_t kept = ta_pattern_set(&walk, (ta_pattern_store){frame.source, TA_DYNAMIC, value});
    uint32_t opened = ta_pattern_open(&walk, &frame);
    if (opened == 0) return 0;
    uint32_t statements[] = {kept, opened, ta_pattern_drain(&walk, &frame, &(ta_pattern_sink){request->array, TA_ARRAY})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {statements, 3}});
}
