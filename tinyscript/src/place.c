/* Places in a source: diagnostics at a byte, and reading a source's syntax tree node by node. */
#include "compiler-internal.h"

static bool ta_report(const ta_place *place, ta_tinyscript_status status, const char *message)
{
    ta_fail(place->compilation, status, (ta_tinyscript_diagnostic){message, place->source_index, place->offset, {0}});
    return false;
}

bool ta_error(const ta_place *place, const char *message)
{
    return ta_report(place, TA_TINYSCRIPT_UNSUPPORTED, message);
}

bool ta_early_error(const ta_place *place, const char *message)
{
    return ta_report(place, TA_TINYSCRIPT_INVALID, message);
}

bool ta_limit(const ta_place *place, const char *message)
{
    return ta_report(place, TA_TINYSCRIPT_LIMIT, message);
}

ta_place ta_tree_place(ta_compilation *compilation, const ta_source_tree *tree, uint32_t offset)
{
    return (ta_place){compilation, tree->facts, tree->source, offset};
}

uint32_t ta_node_start(const ta_syntax_node *node)
{
    return tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&node->storage);
}

uint32_t ta_node_end(const ta_syntax_node *node)
{
    return tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)&node->storage);
}

ta_grammar_symbol ta_node_symbol(const ta_syntax_node *node)
{
    return ta_symbol(node->syntax, (const tinyparse_tree_cursor *)&node->storage);
}

ta_bytes ta_node_text(const ta_source_tree *tree, const ta_syntax_node *node)
{
    uint32_t start = ta_node_start(node), end = ta_node_end(node);
    if (end > tree->text.length || start > end) return (ta_bytes){0};
    return (ta_bytes){tree->text.data + start, end - start};
}

bool ta_trivia_symbol(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment ||
        symbol == TA_GRAMMAR_html_comment || symbol == TA_GRAMMAR_hash_bang;
}

bool ta_node_field(ta_syntax_node *node, ta_grammar_field field)
{
    ta_syntax_node child = *node;
    if (!ta_goto_field(node->syntax, (tinyparse_tree_cursor *)&child.storage, field)) return false;
    *node = child;
    return true;
}

/* Whether the node under the cursor is skipped by ta_node_first and ta_node_next: trivia. */
static bool ta_node_skipped(const ta_syntax_node *node)
{
    return ta_trivia_symbol(ta_node_symbol(node));
}

bool ta_node_first(ta_syntax_node *node)
{
    ta_syntax_node child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child.storage;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_node_skipped(&child))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    *node = child;
    return true;
}

bool ta_node_next(ta_syntax_node *node)
{
    ta_syntax_node sibling = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&sibling.storage;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    } while (ta_node_skipped(&sibling));
    *node = sibling;
    return true;
}

bool ta_node_at(const ta_syntax *syntax, ta_node_sought sought, ta_syntax_node *node)
{
    uint32_t offset = sought.offset;
    ta_grammar_symbol symbol = sought.symbol;
    ta_syntax_node at = {syntax, {0}};
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at.storage;
    if (sought.near) {
        /* A node that starts at offset and is not in this subtree is an ancestor of it, so starts where
         * it does: up to one that starts before offset (or the root), whose subtree holds them all. */
        at = *sought.near;
        while ((ta_node_start(&at) >= offset || ta_node_end(&at) <= offset) && tinyparse_tree_cursor_goto_parent(cursor)) {}
    } else tinyparse_tree_cursor_init(&at.storage, syntax->tree);
    bool found = false;
    for (;;) {
        if (ta_node_start(&at) == offset && ta_node_symbol(&at) == symbol) {
            *node = at;
            found = true;
        }
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return found;
        /* The child that holds offset. */
        ta_syntax_node holder = at;
        bool held = false;
        do {
            if (ta_node_start(&at) > offset) break;
            if (ta_node_end(&at) > offset) {
                holder = at;
                held = true;
                break;
            }
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        if (!held) return found;
        at = holder;
    }
}

/* await is not here: it is reserved in module code alone, which the resolve pass checks. */
bool ta_reserved_binding(ta_bytes name)
{
    static const char *const reserved[] = {
        "if", "else", "return", "while", "function", "import", "export", "let", "const",
        "true", "false", "var", "break", "continue", "class", "new", "this", "super",
        "yield", "null", "throw", "try", "for", "switch", "with", "debugger", "enum",
    };
    /* The first byte first: most names differ there, and the word is not measured. */
    for (size_t index = 0; index < sizeof reserved / sizeof reserved[0]; ++index)
        if (name.length != 0 && name.data[0] == (uint8_t)reserved[index][0] && ta_equal(name, ta_text(reserved[index])))
            return true;
    return false;
}

const ta_ts_declaration *ta_type_name_lookup(const ta_source_facts *source, ta_bytes name, uint32_t offset)
{
    const ta_ts_declaration *best = NULL;
    for (const ta_ts_declaration *decl = source->type_names; decl; decl = decl->next) {
        if (decl->kind != TA_TYPE_NAME_DECLARATION || !ta_equal(decl->name, name) ||
            (decl->scope_end && (offset < decl->scope_begin || offset >= decl->scope_end))) continue;
        if (!best || (decl->scope_end && (!best->scope_end || decl->scope_begin > best->scope_begin))) best = decl;
    }
    return best;
}

const ta_ts_summary *ta_imported_type_summary(const ta_source_facts *source, ta_bytes name)
{
    const ta_ts_summary *found = NULL;
    for (const ta_ts_declaration *decl = source->type_names; decl; decl = decl->next) {
        if (decl->kind != TA_TYPE_NAME_IMPORT || !ta_equal(decl->name, name) || decl->import == NULL) continue;
        if (found != NULL && found != decl->import->summary) return NULL;
        found = decl->import->summary;
    }
    return found;
}

void ta_walk_begin(ta_node_walk *walk, const ta_syntax_node *root)
{
    walk->node = *root;
    walk->root_depth = tinyparse_tree_cursor_depth((const tinyparse_tree_cursor *)&root->storage);
    walk->started = false;
}

bool ta_walk_next(ta_node_walk *walk, bool skip)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&walk->node.storage;
    if (!walk->started) {
        walk->started = true;
        return true;
    }
    if (!skip && tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    for (;;) {
        if (tinyparse_tree_cursor_depth(cursor) <= walk->root_depth) return false;
        if (tinyparse_tree_cursor_goto_next_sibling(cursor)) return true;
        if (!tinyparse_tree_cursor_goto_parent(cursor)) return false;
    }
}
