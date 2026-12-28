/* Shape and field-type queries from TypeScript annotations and literals across call, local,
 * array-index, for-of, and assertion boundaries (src/hints.c). */
#ifndef TA_TINYSCRIPT_HINTS_H
#define TA_TINYSCRIPT_HINTS_H

#include "resolve.h"

/* Result of a member shape query: slot ordinal in 0..TA_LITERAL_FIELDS-1 (UINT32_MAX when unknown),
 * and the field's primitive representation when annotated (TA_NUMBER, TA_BOOLEAN, TA_STRING, or 0). */
typedef struct {
    uint32_t slot;
    uint8_t value_type;
    bool optional; /* Undefined is allowed; the checked value remains dynamically represented. */
    bool uninitialized; /* A class field without an initializer permits undefined on reads only. */
} ta_hint_field;

/* Member access in a member_or_call chain: the source's tree, resolve tables and text, plus the
 * chain node, the call_tail node of this member access, and its property identifier_name node
 * or computed index expression. The same query serves read and assignment targets. */
typedef struct {
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    const ta_source_facts *facts;
    ta_bytes text;
    const tinyparse_tree_cursor_storage *chain;
    const tinyparse_tree_cursor_storage *tail;
    const tinyparse_tree_cursor_storage *property;
    bool numeric_index; /* The lowering already knows the computed key has number representation. */
    bool written; /* An assignment target: super.name written lands on this, so this's class answers. */
} ta_hint_member_query;

/* Node query for TypeScript annotations (e.g. a variable_declarator). */
typedef struct {
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    const ta_source_facts *facts;
    ta_bytes text;
    const tinyparse_tree_cursor_storage *node;
} ta_hint_node_query;

/* A declaration read while its tree is alive: its interface fields or alias target, copied into
 * source-owned bytes; no syntax node or other live tree pointer survives. */
typedef struct {
    const ta_source_tree *tree;
    const tinyparse_tree_cursor_storage *node;
    ta_arena *arena;
} ta_hint_summary_request;
bool ta_hint_type_summary(const ta_hint_summary_request *request, ta_ts_summary *summary);

/* A plain formal parameter's explicit record field summary (an inline object type, a local
 * interface/alias, or a linked imported type), and whether the formal is optional. NULL when
 * the parameter has no readable record annotation or is a pattern/rest/default. */
const ta_ts_summary *ta_hint_parameter_record_summary(const ta_hint_node_query *query, ta_arena *arena, bool *optional);

/* Predicts the shaped record slot of a member access, propagating object shapes across function
 * return types, local/const initializers, typed array/tuple/Record indexing, for-of iterables,
 * method return types, classes, and `satisfies`/`as const`. Unchecked `as T` supplies no contract.
 * value_type is an explicit scalar contract independent of slot: UINT32_MAX does not clear it,
 * and a known slot never establishes it. No guest value is read by this query. */
ta_hint_field ta_hint_member_field(const ta_hint_member_query *query);

/* The scalar contract of the explicit annotation on a declarator, formal parameter, class field
 * (its type) or function (its result): value_type TA_NUMBER, TA_BOOLEAN, TA_STRING or 0, through
 * aliases, enums whose members share a scalar, literal types of one tag and unions of them;
 * optional when the union also admits undefined. The same reading as a field's contract. Never
 * infers from an initializer; slot is UINT32_MAX. */
ta_hint_field ta_hint_annotation_scalar(const ta_hint_node_query *query);

/* A class field's explicit scalar annotation, as ta_hint_annotation_scalar reads it, optional
 * also when the field is marked `?`. No annotation or a non-scalar annotation gives value_type 0. */
ta_hint_field ta_hint_field_annotation(const ta_hint_node_query *query);
/* The explicit scalar element contract of a collection annotation on a declarator, parameter,
 * field or function return: number, boolean or string, through T[], Array<T>, ReadonlyArray<T>,
 * readonly T[] and local or imported aliases; optional admits undefined. Predictions give none. */
ta_hint_field ta_hint_annotation_element(const ta_hint_node_query *query);
/* The explicit scalar element contract of an expression's collection type (identifier, alias,
 * call, field): the same contract and no predictions. */
ta_hint_field ta_hint_expression_element(const ta_hint_node_query *query);
/* An object pattern_property: its source's predicted slot and explicit scalar field contract. */
ta_hint_field ta_hint_pattern_field(const ta_hint_node_query *query);

#endif
