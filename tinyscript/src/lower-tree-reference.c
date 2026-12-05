/* Names and member references for whatever writes to them (lower-tree.h): an assignment, a
 * destructuring pattern's target, an update. A name is compared and interned with its escapes
 * decoded (ECMA-262 12.7.1: \u escapes in an identifier name are its code points); a member target
 * is evaluated to its object and its key, the last property not read (13.15.2, 13.3.2.1). */
#include "lower-tree.h"

bool ta_tree_name_is(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_bytes name)
{
    return ta_resolve_same_name(ta_tree_text(lowering, node), name);
}

uint32_t ta_tree_name_string(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_token token = {.kind = TA_WORD, .text = ta_tree_text(lowering, node)};
    uint32_t offset;
    if (token.text.length == 0 || !ta_intern_string((ta_emitter){lowering->reader, lowering->body}, (ta_string_request){.literal = token}, &offset)) return 0;
    return ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
}

/* The one value of an expression's subtree, or 0. */
static uint32_t ta_tree_reference_value(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, node) || lowering->value_count != height + 1) return 0;
    return lowering->values[--lowering->value_count];
}

/* A tail's key: a dot's name as a string constant, or an index's value; 0 for a call, an optional
 * tail or a private name. */
static uint32_t ta_tree_tail_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage first = *tail, field = *tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) return 0;
    ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
    if (opening == TA_GRAMMAR_TOKEN_DOT) {
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &field) ||
            ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&field) != TA_GRAMMAR_identifier_name) return 0;
        return ta_tree_name_string(lowering, &field);
    }
    if (opening != TA_GRAMMAR_TOKEN_LEFT_BRACKET || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &field)) return 0;
    return ta_tree_reference_value(lowering, &field);
}

/* The slot the receiver's shape predicts for a tail's `.name` (the resolve pass's members table), or -1. */
static int32_t ta_tree_tail_slot(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail)
{
    tinyparse_tree_cursor_storage property = *tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return -1;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t member = ta_resolve_find((ta_resolve_table){resolved->members, resolved->member_count, sizeof *resolved->members},
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&property));
    return member == TA_RESOLVE_NONE ? -1 : (int32_t)resolved->members[member].ordinal;
}

bool ta_tree_member_reference(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *target,
                              ta_tree_reference *reference)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)target) != TA_GRAMMAR_member_or_call) return false;
    tinyparse_tree_cursor_storage head = *target, tail = *target;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    uint32_t object = ta_tree_reference_value(lowering, &head), key = 0;
    int32_t slot = -1;
    if (object == 0 || !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    uint32_t site = ta_tree_site(lowering, target);
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        /* Every tail before the last is read: o.a.b reads o.a, then b is the key; o.a by its slot when
         * o's shape lists a. */
        if (key != 0 && slot >= 0) {
            uint32_t read[] = {object, key, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_BOOLEAN})};
            object = ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_READ,
                .type = TA_DYNAMIC, .site = site, .arguments = {read, 3}});
        } else if (key != 0) {
            uint32_t read[] = {object, key};
            object = ta_ir_call_intrinsic(&lowering->ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
                .type = TA_DYNAMIC, .site = site, .arguments = {read, 2}});
        }
        key = ta_tree_tail_key(lowering, &tail);
        slot = key != 0 && lowering->ir.nodes[key].type == TA_STRING && lowering->ir.nodes[key].kind == TA_IR_I32_CONST ?
            ta_tree_tail_slot(lowering, &tail) : -1;
        if (key == 0 || object == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    if (key == 0) return false;
    *reference = (ta_tree_reference){.object = object, .key = key};
    return true;
}
