/* The functions the lowering from the tree covers (lower-tree.h): a top-level function declaration
 * with plain parameters, whose summary (parameters, their types, the result) the token compiler's
 * scan made. ta_tree_build lowers its body; these rows are its coverage. Type annotations are the
 * summary's, so the walk does not enter them. */
#include "lower-tree.h"

static const ta_tree_case ta_tree_function_rows[] = {
    {TA_GRAMMAR_function_declaration, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_formal_parameters, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_formal_parameter, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_function, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_type_annotation, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_return_type_annotation, TA_TREE_OPAQUE, NULL, NULL},
};
const ta_tree_cases ta_tree_function_cases = {ta_tree_function_rows, sizeof ta_tree_function_rows / sizeof ta_tree_function_rows[0]};
