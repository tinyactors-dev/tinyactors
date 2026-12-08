/* Shape and field-type queries from TypeScript annotations and literals across call, local,
 * array-index, for-of, and assertion boundaries (src/hints.c). */
#ifndef TA_TINYSCRIPT_HINTS_H
#define TA_TINYSCRIPT_HINTS_H

#include "compiler-internal.h"

/* Result of a member shape query: slot ordinal in 0..TA_LITERAL_FIELDS-1 (UINT32_MAX when unknown),
 * and the field's primitive representation when annotated (TA_NUMBER, TA_BOOLEAN, TA_STRING, or 0). */
typedef struct {
    uint32_t slot;
    uint8_t value_type;
} ta_hint_field;

/* Member access in a member_or_call chain: the source's tree, resolve tables and text, plus the
 * chain node, the call_tail node of this member access, and its property identifier_name node. */
typedef struct {
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    ta_bytes text;
    const tinyparse_tree_cursor_storage *chain;
    const tinyparse_tree_cursor_storage *tail;
    const tinyparse_tree_cursor_storage *property;
} ta_hint_member_query;

/* Node query for TypeScript annotations (e.g. a variable_declarator). */
typedef struct {
    const ta_syntax *syntax;
    const ta_resolved_source *resolved;
    ta_bytes text;
    const tinyparse_tree_cursor_storage *node;
} ta_hint_node_query;

/* Predicts the shaped record slot of a member access, propagating object shapes across function
 * return types, local/const initializers, typed array/tuple/Record indexing, for-of iterables,
 * method return types, and `satisfies`/`as const`. Never predicts shapes for classes or `as T`. */
ta_hint_field ta_hint_member_field(const ta_hint_member_query *query);

/* Returns TA_NUMBER or TA_BOOLEAN when a variable_declarator carries an explicit TypeScript type
 * annotation resolving to number or boolean (including through type aliases); 0 otherwise. */
uint8_t ta_hint_declarator_primitive(const ta_hint_node_query *query);

#endif
