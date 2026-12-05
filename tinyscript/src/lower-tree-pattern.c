/* The patterns the lowering from the tree covers (lower-tree.h): a binding target that is a single
 * name. Its declaration binds it (ta_tree_declare); destructuring is not covered yet. */
#include "lower-tree.h"

static const ta_tree_case ta_tree_pattern_rows[] = {
    {TA_GRAMMAR_binding_target, TA_TREE_WALKED, NULL, NULL},
};
const ta_tree_cases ta_tree_pattern_cases = {ta_tree_pattern_rows, sizeof ta_tree_pattern_rows / sizeof ta_tree_pattern_rows[0]};
