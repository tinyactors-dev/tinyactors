/* The ESTree projection: a walk of tinyparse's tree that writes ESTree JSON, read from the tables
 * spec/estree.xq generates from the specification's <estree> (build/estree.inc).
 *
 * A symbol's rule is a list of variants, the first whose condition holds applies. A variant's kind
 * says how its node is written: as an object of its type with its properties (NODE), as one of its
 * children (PASS), as a left-associative chain of binary operations (FOLD), as a chain of member
 * accesses, calls and tagged templates (CHAIN), or as a template literal (TEMPLATE). A property's
 * source says where its value comes from: a child, the children, the node's text, a constant.
 *
 * The walk keeps no C recursion: it is a stack of tasks in the request's workspace, each a piece of
 * JSON or a node still to write, pushed in reverse so that they come off in document order. */
#include "estree.h"

typedef enum {
    TA_ESTREE_NONE,     /* no rule: a leaf is skipped, any other node has no ESTree form */
    TA_ESTREE_SKIP,     /* never written: trivia and punctuation */
    TA_ESTREE_NODE,     /* an object of the variant's type with its properties */
    TA_ESTREE_PASS,     /* its child under the variant's field, or its first significant child */
    TA_ESTREE_FOLD,     /* left (operator right)*: nested objects of the variant's type */
    TA_ESTREE_CHAIN,    /* head call_tail*: member accesses, calls, new and tagged templates */
    TA_ESTREE_TEMPLATE, /* a template literal: its quasis and its expressions */
    TA_ESTREE_SELF,     /* the node by its own symbol's rule (in a named rule) */
    TA_ESTREE_SPLICE,   /* in a list, its significant children in its place */
    TA_ESTREE_FOLLOW,   /* in a list, the node by the rule's other variants, then an object of the type */
} ta_estree_kind;

typedef enum {
    TA_ESTREE_SOURCE_NODE,     /* a child: under the field, of the symbol, or the first significant one */
    TA_ESTREE_SOURCE_NODES,    /* the children under the field or of the symbol, or all significant ones */
    TA_ESTREE_SOURCE_ELEMENTS, /* the children between commas, null for a hole */
    TA_ESTREE_SOURCE_SLOT,     /* the child after the index-th separator (the symbol), or null */
    TA_ESTREE_SOURCE_TEXT,     /* the text of the field's child or of the node, less from and to bytes */
    TA_ESTREE_SOURCE_NAME,     /* the same text, an identifier's: its \u escapes decoded */
    TA_ESTREE_SOURCE_HAS,      /* whether a child of the symbol exists */
    TA_ESTREE_SOURCE_STRING,   /* the value, as a string */
    TA_ESTREE_SOURCE_WORD,     /* the value: true, false or null */
    TA_ESTREE_SOURCE_SAME,     /* the node again, written by another rule */
    TA_ESTREE_SOURCE_SAMES,    /* an array of the node again, written by another rule */
    TA_ESTREE_SOURCE_GOAL,     /* "module" or "script" */
    TA_ESTREE_SOURCE_DIRECTIVE, /* a directive's text, the property left out for any other statement */
    TA_ESTREE_SOURCE_REGEX,    /* a regular expression literal's {pattern, flags} */
} ta_estree_source;

typedef enum { TA_ESTREE_ANY, TA_ESTREE_EXPRESSION, TA_ESTREE_PATTERN } ta_estree_mode;

/* When a variant or a property applies; an empty condition always holds. The tests run in this
 * order: on the node (mode, symbol, parent, lacks, last, without, scope_lacks), then in its child of the symbol in, then on the
 * child under field, which becomes the node has and text look at. */
typedef struct {
    uint8_t mode;     /* the mode the node is written in, or ANY */
    uint16_t symbol;  /* the node is of this symbol */
    uint16_t parent;  /* its parent is of this symbol */
    uint16_t lacks;   /* it has no child of this symbol */
    uint16_t last;    /* its last significant child is of this symbol */
    uint8_t without;  /* it has no child under this field */
    uint16_t scope_lacks; /* the nearest enclosing scope (a function) has no child of this symbol, nor
                             its head (a method's); none encloses it: holds */
    uint16_t in;      /* look in the first child of this symbol, which must exist */
    uint8_t first;    /* the first child under a field must be under this one */
    uint8_t field;    /* a child under this field must exist ... */
    uint16_t is;      /* ... and be of this symbol */
    uint16_t has;     /* a child of this symbol must exist */
    const char *text; /* the text must be this */
} ta_estree_condition;

typedef struct {
    ta_estree_condition when;
    uint8_t source;     /* ta_estree_source */
    uint8_t mode;       /* the mode a child is written in: EXPRESSION, PATTERN, or ANY for the node's own */
    uint16_t in;        /* look in the first child of this symbol first */
    uint8_t field;
    uint16_t symbol;
    uint16_t rule;      /* NODE, NODES, SAME: the rule the child is written by, 0 for its own */
    uint8_t from, to;   /* TEXT: bytes left out at the start and the end; SLOT: from is the index */
    const char *name;   /* the property's key */
    const char *value;  /* STRING, WORD */
} ta_estree_property;

typedef struct {
    ta_estree_condition when;
    uint8_t kind;      /* ta_estree_kind */
    uint8_t field;     /* PASS: the child's field */
    const char *type;  /* NODE, FOLD: the type; NULL writes an object without one */
    uint16_t first, count; /* its properties */
} ta_estree_variant;

typedef struct { uint16_t first, count; } ta_estree_rule;

#include "estree.inc"

typedef enum {
    TA_ESTREE_TASK_NODE,         /* write the node by its rule (or the task's rule) in the task's mode */
    TA_ESTREE_TASK_KEY,          /* a property's key */
    TA_ESTREE_TASK_SPAN,         /* the source's bytes [start, end) as a string */
    TA_ESTREE_TASK_NAME,         /* the same, an identifier's, its \u escapes decoded */
    TA_ESTREE_TASK_RAW,          /* the same, a template's raw text, CR LF and CR read as LF */
    TA_ESTREE_TASK_STRING,       /* text as a string */
    TA_ESTREE_TASK_WORD,         /* text as it is: true, false, null */
    TA_ESTREE_TASK_OPEN_OBJECT,  /* {, then "type": text unless text is NULL */
    TA_ESTREE_TASK_CLOSE_OBJECT,
    TA_ESTREE_TASK_OPEN_ARRAY,
    TA_ESTREE_TASK_CLOSE_ARRAY,
} ta_estree_task_kind;

typedef struct {
    uint8_t kind, mode;
    uint16_t rule;       /* NODE: a rule, or TA_GRAMMAR_NO_SYMBOL for the node's own symbol's */
    uint32_t start, end; /* SPAN, NAME */
    const char *text;
    tinyparse_tree_cursor_storage node;
} ta_estree_task;

/* A link of a CHAIN, innermost first. */
typedef enum { TA_ESTREE_MEMBER, TA_ESTREE_INDEX, TA_ESTREE_CALL, TA_ESTREE_TAGGED, TA_ESTREE_NEW } ta_estree_link_kind;
typedef struct {
    uint8_t kind;
    bool optional, arguments; /* NEW: whether a tail gives its arguments */
    tinyparse_tree_cursor_storage tail;
} ta_estree_link;

typedef struct {
    const tinyparse_tree *tree;
    const ta_grammar_table *grammar;
    ta_bytes source;
    bool module;
    ta_estree_task *tasks;
    size_t count, capacity; /* tasks grow up from the workspace's start; scratch is taken from its end */
    uint8_t *scratch_end;
    ta_writer writer;
    bool comma;  /* a value precedes in the open object or array */
    ta_tinyscript_status status;
    uint32_t offset; /* UNSUPPORTED: the node's */
} ta_estree;

typedef tinyparse_tree_cursor_storage ta_estree_node;

static tinyparse_tree_cursor *ta_estree_cursor(ta_estree_node *node) { return (tinyparse_tree_cursor *)node; }

static uint16_t ta_estree_symbol(const ta_estree *estree, ta_estree_node *node)
{
    uint32_t id = tinyparse_tree_cursor_kind(ta_estree_cursor(node)).id;
    return id < estree->grammar->count ? estree->grammar->symbols[id] : TA_GRAMMAR_NO_SYMBOL;
}

static uint8_t ta_estree_field(const ta_estree *estree, ta_estree_node *node)
{
    uint32_t id = tinyparse_tree_cursor_field(ta_estree_cursor(node)).id;
    return id < estree->grammar->count ? estree->grammar->fields[id] : TA_GRAMMAR_NO_FIELD;
}

static ta_bytes ta_estree_text(const ta_estree *estree, ta_estree_node *node)
{
    uint32_t start = tinyparse_tree_cursor_start_byte(ta_estree_cursor(node));
    uint32_t end = tinyparse_tree_cursor_end_byte(ta_estree_cursor(node));
    return (ta_bytes){estree->source.data + start, end - start};
}

static const ta_estree_variant *ta_estree_first_variant(uint16_t symbol)
{
    const ta_estree_rule *rule = &ta_estree_rules[symbol];
    return rule->count ? &ta_estree_variants[rule->first] : NULL;
}

/* A child the projection sees: not trivia, punctuation or a leaf the mapping does not name. */
static bool ta_estree_significant(const ta_estree *estree, ta_estree_node *node)
{
    const ta_estree_variant *variant = ta_estree_first_variant(ta_estree_symbol(estree, node));
    if (variant == NULL) return tinyparse_tree_cursor_child_count(ta_estree_cursor(node)) != 0;
    return variant->kind != TA_ESTREE_SKIP;
}

/* A node the projection never writes: trivia. */
static bool ta_estree_skipped(const ta_estree *estree, ta_estree_node *node)
{
    const ta_estree_variant *variant = ta_estree_first_variant(ta_estree_symbol(estree, node));
    return variant != NULL && variant->kind == TA_ESTREE_SKIP;
}

/* Move to the first child of the symbol; false, unmoved, when there is none. */
static bool ta_estree_child_of(const ta_estree *estree, ta_estree_node *node, uint16_t symbol)
{
    ta_estree_node child = *node;
    if (!tinyparse_tree_cursor_goto_first_child(ta_estree_cursor(&child))) return false;
    do {
        if (ta_estree_symbol(estree, &child) == symbol) {
            *node = child;
            return true;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child)));
    return false;
}

/* Move to the child under the field; false, unmoved, when there is none. A comment the tree gave the
 * field to stands for the significant sibling after it. */
static bool ta_estree_child_under(const ta_estree *estree, ta_estree_node *node, uint8_t field)
{
    uint32_t id = estree->grammar->field_ids[field];
    ta_estree_node child = *node;
    if (id == UINT32_MAX || !tinyparse_tree_cursor_goto_first_child_by_field_id(ta_estree_cursor(&child), (tinyparse_symbol){id}))
        return false;
    while (ta_estree_skipped(estree, &child))
        if (!tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child))) return false;
    *node = child;
    return true;
}

static bool ta_estree_first_significant(const ta_estree *estree, ta_estree_node *node)
{
    ta_estree_node child = *node;
    if (!tinyparse_tree_cursor_goto_first_child(ta_estree_cursor(&child))) return false;
    do {
        if (ta_estree_significant(estree, &child)) {
            *node = child;
            return true;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child)));
    return false;
}

/* Move to the last significant child; false, unmoved, when there is none. */
static bool ta_estree_last_significant(const ta_estree *estree, ta_estree_node *node)
{
    ta_estree_node child = *node;
    if (!tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&child))) return false;
    do {
        if (ta_estree_significant(estree, &child)) {
            *node = child;
            return true;
        }
    } while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&child)));
    return false;
}

/* Whether the nearest scope enclosing node lacks a child of the symbol, in itself and in its head. A
 * node under a method's key is in the scope around the method. */
static bool ta_estree_scope_lacks(const ta_estree *estree, ta_estree_node node, uint16_t symbol)
{
    bool key = false;
    do {
        key = key || ta_estree_field(estree, &node) == TA_ESTREE_SCOPE_KEY;
        if (!tinyparse_tree_cursor_goto_parent(ta_estree_cursor(&node))) break;
        if (!ta_estree_scopes[ta_estree_symbol(estree, &node)]) continue;
        if (key) {
            key = false;
            continue;
        }
        ta_estree_node child = node, head = node;
        if (ta_estree_child_of(estree, &child, symbol)) return false;
        return !(ta_estree_child_of(estree, &head, TA_ESTREE_SCOPE_HEAD) && ta_estree_child_of(estree, &head, symbol));
    } while (true);
    return true;
}

/* Move to the first child under a field; false, unmoved, when there is none. */
static bool ta_estree_first_field(const ta_estree *estree, ta_estree_node *node)
{
    ta_estree_node child = *node;
    if (!tinyparse_tree_cursor_goto_first_child(ta_estree_cursor(&child))) return false;
    do {
        if (ta_estree_field(estree, &child)) {
            *node = child;
            return true;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child)));
    return false;
}

/* A node to write: by its own rule, or by rule; in mode. */
typedef struct { ta_estree_node node; uint8_t mode; uint16_t rule; } ta_estree_write_node;

static bool ta_estree_holds(const ta_estree *estree, const ta_estree_condition *condition, const ta_estree_write_node *write)
{
    ta_estree_node node = write->node;
    uint8_t mode = write->mode;
    if (condition->mode != TA_ESTREE_ANY && condition->mode != mode) return false;
    if (condition->symbol && ta_estree_symbol(estree, &node) != condition->symbol) return false;
    if (condition->parent) {
        ta_estree_node parent = node;
        if (!tinyparse_tree_cursor_goto_parent(ta_estree_cursor(&parent)) || ta_estree_symbol(estree, &parent) != condition->parent)
            return false;
    }
    if (condition->lacks) {
        ta_estree_node child = node;
        if (ta_estree_child_of(estree, &child, condition->lacks)) return false;
    }
if (condition->last) {
    ta_estree_node child = node;
    if (!ta_estree_last_significant(estree, &child) || ta_estree_symbol(estree, &child) != condition->last) return false;
}
    if (condition->without) {
        ta_estree_node child = node;
        if (ta_estree_child_under(estree, &child, condition->without)) return false;
    }
    if (condition->scope_lacks && !ta_estree_scope_lacks(estree, node, condition->scope_lacks)) return false;
    if (condition->in && !ta_estree_child_of(estree, &node, condition->in)) return false;
    if (condition->first) {
        ta_estree_node child = node;
        if (!ta_estree_first_field(estree, &child) || ta_estree_field(estree, &child) != condition->first) return false;
    }
    if (condition->field && !ta_estree_child_under(estree, &node, condition->field)) return false;
    if (condition->is && ta_estree_symbol(estree, &node) != condition->is) return false;
    if (condition->has) {
        ta_estree_node child = node;
        if (!ta_estree_child_of(estree, &child, condition->has)) return false;
    }
    return condition->text == NULL || ta_equal(ta_estree_text(estree, &node), ta_text(condition->text));
}

/* --- The JSON writer. */

static void ta_estree_separate(ta_estree *estree)
{
    if (estree->comma) ta_write_byte(&estree->writer, ',');
    estree->comma = true;
}

/* Text inside a JSON string, escaped. */
static void ta_estree_escape(ta_estree *estree, ta_bytes text)
{
    static const char hex[] = "0123456789abcdef";
    size_t start = 0;
    for (size_t at = 0; at < text.length; ++at) {
        uint8_t byte = text.data[at];
        if (byte >= 0x20 && byte != '"' && byte != '\\') continue;
        ta_write(&estree->writer, (ta_bytes){text.data + start, at - start});
        uint8_t escape[6] = {'\\', byte, 0};
        size_t length = 2;
        if (byte < 0x20) {
            escape[1] = 'u';
            escape[2] = '0';
            escape[3] = '0';
            escape[4] = (uint8_t)hex[byte >> 4];
            escape[5] = (uint8_t)hex[byte & 15];
            length = 6;
        }
        ta_write(&estree->writer, (ta_bytes){escape, length});
        start = at + 1;
    }
    ta_write(&estree->writer, (ta_bytes){text.data + start, text.length - start});
}

static void ta_estree_quote(ta_estree *estree, ta_bytes text)
{
    ta_write_byte(&estree->writer, '"');
    ta_estree_escape(estree, text);
    ta_write_byte(&estree->writer, '"');
}

/* The hexadecimal digits at text[*at] up to a byte that is not one, as a number; *at moves past them. */
static uint32_t ta_estree_hex(ta_bytes text, size_t *at, size_t most)
{
    uint32_t value = 0;
    for (size_t count = 0; count < most && *at < text.length; ++count, ++*at) {
        uint8_t byte = text.data[*at];
        uint32_t digit = byte >= '0' && byte <= '9' ? byte - '0' : (byte | 0x20) >= 'a' && (byte | 0x20) <= 'f' ? (byte | 0x20) - 'a' + 10 : 16;
        if (digit == 16) break;
        value = value * 16 + digit;
    }
    return value;
}

/* An identifier's name as a string: its \uXXXX and \u{X} escapes decoded to UTF-8 (ECMA-262 12.7),
 * which the grammar has already checked. */
static void ta_estree_name(ta_estree *estree, ta_bytes text)
{
    ta_write_byte(&estree->writer, '"');
    size_t start = 0;
    for (size_t at = 0; at + 1 < text.length; ++at) {
        if (text.data[at] != '\\' || text.data[at + 1] != 'u') continue;
        ta_estree_escape(estree, (ta_bytes){text.data + start, at - start});
        at += 2;
        bool braced = at < text.length && text.data[at] == '{';
        at += braced;
        uint32_t point = ta_estree_hex(text, &at, braced ? text.length : 4);
        at += braced;
        uint8_t bytes[4];
        size_t length = point < 0x80 ? 1 : point < 0x800 ? 2 : point < 0x10000 ? 3 : 4;
        static const uint8_t leads[] = {0, 0, 0xC0, 0xE0, 0xF0};
        for (size_t index = length - 1; index > 0; --index, point >>= 6) bytes[index] = (uint8_t)(0x80 | (point & 0x3F));
        bytes[0] = (uint8_t)(leads[length] | point);
        ta_estree_escape(estree, (ta_bytes){bytes, length});
        start = at;
        --at;
    }
    ta_estree_escape(estree, (ta_bytes){text.data + start, text.length - start});
    ta_write_byte(&estree->writer, '"');
}

/* A template element's raw text as a string: CR LF and CR read as LF (ECMA-262 13.2.8.6, TRV). */
static void ta_estree_raw(ta_estree *estree, ta_bytes text)
{
    static const uint8_t feed = '\n';
    ta_write_byte(&estree->writer, '"');
    size_t start = 0;
    for (size_t at = 0; at < text.length; ++at) {
        if (text.data[at] != '\r') continue;
        ta_estree_escape(estree, (ta_bytes){text.data + start, at - start});
        ta_estree_escape(estree, (ta_bytes){&feed, 1});
        if (at + 1 < text.length && text.data[at + 1] == '\n') ++at;
        start = at + 1;
    }
    ta_estree_escape(estree, (ta_bytes){text.data + start, text.length - start});
    ta_write_byte(&estree->writer, '"');
}

static void ta_estree_key(ta_estree *estree, const char *name)
{
    ta_estree_separate(estree);
    ta_estree_quote(estree, ta_text(name));
    ta_write_byte(&estree->writer, ':');
    estree->comma = false;
}

/* --- The task stack. */

static ta_estree_task *ta_estree_push(ta_estree *estree, ta_estree_task_kind kind)
{
    if (estree->count == estree->capacity) {
        estree->status = TA_TINYSCRIPT_LIMIT;
        return NULL;
    }
    ta_estree_task *task = &estree->tasks[estree->count++];
    *task = (ta_estree_task){.kind = (uint8_t)kind};
    return task;
}

static void ta_estree_push_text(ta_estree *estree, ta_estree_task_kind kind, const char *text)
{
    ta_estree_task *task = ta_estree_push(estree, kind);
    if (task) task->text = text;
}

static void ta_estree_push_span(ta_estree *estree, uint32_t start, uint32_t end)
{
    ta_estree_task *task = ta_estree_push(estree, TA_ESTREE_TASK_SPAN);
    if (task) {
        task->start = start;
        task->end = end;
    }
}

static void ta_estree_push_node(ta_estree *estree, const ta_estree_write_node *write)
{
    ta_estree_task *task = ta_estree_push(estree, TA_ESTREE_TASK_NODE);
    if (task) {
        task->node = write->node;
        task->mode = write->mode;
        task->rule = write->rule;
    }
}

/* The mode a property's child is written in. */
static uint8_t ta_estree_child_mode(const ta_estree_property *property, uint8_t mode)
{
    return property->mode == TA_ESTREE_ANY ? mode : property->mode;
}

/* The variant of a rule that applies to a node, or NULL. */
static const ta_estree_variant *ta_estree_variant_for(const ta_estree *estree, uint16_t rule_index, const ta_estree_write_node *write)
{
    ta_estree_node self = write->node;
    if (rule_index == TA_GRAMMAR_NO_SYMBOL) rule_index = ta_estree_symbol(estree, &self);
    const ta_estree_rule *rule = &ta_estree_rules[rule_index];
    for (uint16_t at = 0; at < rule->count; ++at) {
        const ta_estree_variant *variant = &ta_estree_variants[rule->first + at];
        if (variant->kind != TA_ESTREE_FOLLOW && ta_estree_holds(estree, &variant->when, write))
            return variant;
    }
    return NULL;
}

/* The type of the object a FOLLOW variant writes after the node in a list, or NULL. */
static const char *ta_estree_follower(const ta_estree *estree, const ta_estree_write_node *write)
{
    ta_estree_node self = write->node;
    uint16_t rule_index = write->rule == TA_GRAMMAR_NO_SYMBOL ? ta_estree_symbol(estree, &self) : write->rule;
    const ta_estree_rule *rule = &ta_estree_rules[rule_index];
    for (uint16_t at = 0; at < rule->count; ++at) {
        const ta_estree_variant *variant = &ta_estree_variants[rule->first + at];
        if (variant->kind == TA_ESTREE_FOLLOW && ta_estree_holds(estree, &variant->when, write))
            return variant->type;
    }
    return NULL;
}

/* Whether a child belongs to the property's list: under its field, of its symbol, or else a
 * significant child under no field. */
static bool ta_estree_listed(const ta_estree *estree, const ta_estree_property *property, ta_estree_node *child)
{
    if (property->field) return ta_estree_field(estree, child) == property->field;
    if (property->symbol) return ta_estree_symbol(estree, child) == property->symbol;
    return ta_estree_field(estree, child) == TA_GRAMMAR_NO_FIELD && ta_estree_significant(estree, child);
}

/* The children of node the property names, pushed as an array (in reverse), each by the property's
 * rule; a child whose variant is SPLICE gives its own children in its place. */
static void ta_estree_push_list(ta_estree *estree, const ta_estree_property *property, const ta_estree_write_node *parent)
{
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
    ta_estree_node child = parent->node;
    if (tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&child))) {
        do {
            if (!ta_estree_listed(estree, property, &child)) continue;
            ta_estree_write_node write = {child, parent->mode, property->rule};
            const ta_estree_variant *variant = ta_estree_variant_for(estree, property->rule, &write);
            if (variant == NULL || variant->kind != TA_ESTREE_SPLICE) {
                const char *follower = ta_estree_follower(estree, &write);
                if (follower) {
                    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
                    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, follower);
                }
                ta_estree_push_node(estree, &write);
                continue;
            }
            ta_estree_node inner = child;
            if (!tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&inner))) continue;
            do {
                if (ta_estree_field(estree, &inner) == TA_GRAMMAR_NO_FIELD && ta_estree_significant(estree, &inner))
                    ta_estree_push_node(estree, &(ta_estree_write_node){inner, parent->mode, TA_GRAMMAR_NO_SYMBOL});
            } while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&inner)));
        } while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&child)));
    }
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
}

/* Elements between commas, a comma after a comma a hole (null); a final comma adds none. */
static void ta_estree_push_elements(ta_estree *estree, const ta_estree_write_node *parent)
{
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
    ta_estree_node child = parent->node;
    if (tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&child))) {
        /* Backwards: a comma closes the element after it; an element seen since the last comma fills it. */
        bool filled = true, after_comma = false;
        do {
            uint16_t symbol = ta_estree_symbol(estree, &child);
            if (symbol == TA_GRAMMAR_TOKEN_COMMA) {
                if (!filled) ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, "null");
                filled = false;
                after_comma = true;
            } else if (ta_estree_significant(estree, &child)) {
                ta_estree_push_node(estree, &(ta_estree_write_node){child, parent->mode, TA_GRAMMAR_NO_SYMBOL});
                filled = true;
            }
        } while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&child)));
        if (after_comma && !filled) ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, "null");
    }
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
}

/* The significant child after the index-th separator and before the next one; a child that ends with
 * the separator (a declaration with its semicolon) closes its slot. */
static bool ta_estree_slot(const ta_estree *estree, const ta_estree_property *property, ta_estree_node *node)
{
    ta_estree_node child = *node;
    if (!tinyparse_tree_cursor_goto_first_child(ta_estree_cursor(&child))) return false;
    unsigned separators = 0;
    do {
        if (ta_estree_symbol(estree, &child) == property->symbol) ++separators;
        else if (ta_estree_significant(estree, &child)) {
            if (separators == property->from) {
                *node = child;
                return true;
            }
            ta_estree_node last = child;
            if (tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&last)) &&
                ta_estree_symbol(estree, &last) == property->symbol)
                ++separators;
        }
    } while (separators <= property->from && tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child)));
    return false;
}

/* Whether an expression statement is a directive: a string alone, in a program's or a function
 * body's prologue (every statement before it a directive too). */
static bool ta_estree_directive(const ta_estree *estree, ta_estree_node statement, ta_estree_node *string)
{
    ta_estree_node expression = statement;
    if (!ta_estree_first_significant(estree, &expression) || ta_estree_symbol(estree, &expression) != TA_GRAMMAR_string)
        return false;
    ta_estree_node parent = statement;
    if (!tinyparse_tree_cursor_goto_parent(ta_estree_cursor(&parent))) return false;
    uint16_t container = ta_estree_symbol(estree, &parent);
    if (container == TA_GRAMMAR_statement_block) {
        if (ta_estree_field(estree, &parent) != TA_GRAMMAR_FIELD_body) return false;
        ta_estree_node owner = parent;
        if (!tinyparse_tree_cursor_goto_parent(ta_estree_cursor(&owner))) return false;
        uint16_t function = ta_estree_symbol(estree, &owner);
        if (function != TA_GRAMMAR_function_declaration && function != TA_GRAMMAR_function_expression &&
            function != TA_GRAMMAR_method_definition && function != TA_GRAMMAR_arrow_body) return false;
    } else if (container != TA_GRAMMAR_program) return false;
    ta_estree_node before = statement;
    while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&before))) {
        if (!ta_estree_significant(estree, &before)) continue;
        ta_estree_node inner = before;
        if (ta_estree_symbol(estree, &before) != TA_GRAMMAR_expression_statement ||
            !ta_estree_first_significant(estree, &inner) || ta_estree_symbol(estree, &inner) != TA_GRAMMAR_string) return false;
    }
    *string = expression;
    return true;
}

/* A property's value, pushed; false when the property is left out. */
static bool ta_estree_push_value(ta_estree *estree, const ta_estree_property *property, const ta_estree_write_node *parent)
{
    ta_estree_write_node target = {parent->node, ta_estree_child_mode(property, parent->mode), TA_GRAMMAR_NO_SYMBOL};
    bool found = property->in == TA_GRAMMAR_NO_SYMBOL || ta_estree_child_of(estree, &target.node, property->in);
    switch ((ta_estree_source)property->source) {
    case TA_ESTREE_SOURCE_NODE:
        found = found && (property->field ? ta_estree_child_under(estree, &target.node, property->field) :
                          property->symbol ? ta_estree_child_of(estree, &target.node, property->symbol) :
                          ta_estree_first_significant(estree, &target.node));
        target.rule = property->rule;
        if (found) ta_estree_push_node(estree, &target);
        else ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, "null");
        return true;
    case TA_ESTREE_SOURCE_NODES:
        if (!found) {
            ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
            ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
        } else ta_estree_push_list(estree, property, &target);
        return true;
    case TA_ESTREE_SOURCE_ELEMENTS:
        if (!found) {
            ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
            ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
        } else ta_estree_push_elements(estree, &target);
        return true;
    case TA_ESTREE_SOURCE_SLOT:
        if (found && ta_estree_slot(estree, property, &target.node)) ta_estree_push_node(estree, &target);
        else ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, "null");
        return true;
    case TA_ESTREE_SOURCE_TEXT:
    case TA_ESTREE_SOURCE_NAME: {
        if (found && property->field) found = ta_estree_child_under(estree, &target.node, property->field);
        if (!found) {
            ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, "null");
            return true;
        }
        uint32_t start = tinyparse_tree_cursor_start_byte(ta_estree_cursor(&target.node));
        uint32_t end = tinyparse_tree_cursor_end_byte(ta_estree_cursor(&target.node));
        if (end - start < (uint32_t)property->from + property->to) end = start = start + property->from;
        else start += property->from, end -= property->to;
        ta_estree_push_span(estree, start, end);
        if (property->source == TA_ESTREE_SOURCE_NAME && estree->status == TA_TINYSCRIPT_OK)
            estree->tasks[estree->count - 1].kind = TA_ESTREE_TASK_NAME;
        return true;
    }
    case TA_ESTREE_SOURCE_HAS:
        ta_estree_push_text(estree, TA_ESTREE_TASK_WORD,
                            found && ta_estree_child_of(estree, &target.node, property->symbol) ? "true" : "false");
        return true;
    case TA_ESTREE_SOURCE_STRING:
        ta_estree_push_text(estree, TA_ESTREE_TASK_STRING, property->value);
        return true;
    case TA_ESTREE_SOURCE_WORD:
        ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, property->value);
        return true;
    case TA_ESTREE_SOURCE_SAME:
        target.rule = property->rule;
        ta_estree_push_node(estree, &target);
        return true;
    case TA_ESTREE_SOURCE_SAMES:
        target.rule = property->rule;
        ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
        ta_estree_push_node(estree, &target);
        ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
        return true;
    case TA_ESTREE_SOURCE_GOAL:
        ta_estree_push_text(estree, TA_ESTREE_TASK_STRING, estree->module ? "module" : "script");
        return true;
    case TA_ESTREE_SOURCE_DIRECTIVE: {
        ta_estree_node string;
        if (!ta_estree_directive(estree, parent->node, &string)) return false;
        uint32_t start = tinyparse_tree_cursor_start_byte(ta_estree_cursor(&string));
        uint32_t end = tinyparse_tree_cursor_end_byte(ta_estree_cursor(&string));
        ta_estree_push_span(estree, start + 1, end - 1);
        return true;
    }
    case TA_ESTREE_SOURCE_REGEX: {
        ta_bytes text = ta_estree_text(estree, &target.node);
        uint32_t start = tinyparse_tree_cursor_start_byte(ta_estree_cursor(&target.node));
        uint32_t slash = (uint32_t)text.length;
        while (slash > 1 && text.data[slash - 1] != '/') --slash;
        ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
        ta_estree_push_span(estree, start + slash, start + (uint32_t)text.length);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "flags");
        ta_estree_push_span(estree, start + 1, start + slash - 1);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "pattern");
        ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, NULL);
        return true;
    }
    }
    return false;
}

/* An object of the type with the variant's properties, pushed in reverse. In a group of properties
 * of one name, the first whose condition holds is written. */
static void ta_estree_push_object(ta_estree *estree, const ta_estree_variant *variant, const ta_estree_write_node *write)
{
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
    const ta_estree_property *properties = &ta_estree_properties[variant->first];
    for (uint16_t index = variant->count; index-- > 0;) {
        /* Index is the group's last property; find the group's first that holds. */
        uint16_t first = index;
        while (first > 0 && ta_equal(ta_text(properties[first - 1].name), ta_text(properties[index].name))) --first;
        for (uint16_t at = first; at <= index; ++at) {
            const ta_estree_property *property = &properties[at];
            if (!ta_estree_holds(estree, &property->when, write)) continue;
            if (ta_estree_push_value(estree, property, write)) ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, property->name);
            break;
        }
        index = first;
    }
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, variant->type);
}

/* left (operator right)*: the outermost object first. */
static void ta_estree_push_fold(ta_estree *estree, const ta_estree_variant *variant, const ta_estree_write_node *write)
{
    ta_estree_node child = write->node, operator = write->node;
    if (!ta_estree_child_under(estree, &operator, TA_GRAMMAR_FIELD_operator)) {
        /* One operand and a comment the tree kept it with: the operand alone. */
        if (ta_estree_first_significant(estree, &child))
            ta_estree_push_node(estree, &(ta_estree_write_node){child, write->mode, TA_GRAMMAR_NO_SYMBOL});
        return;
    }
    if (!tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&child))) return;
    unsigned operations = 0;
    do {
        uint8_t field = ta_estree_field(estree, &child);
        if (field == TA_GRAMMAR_FIELD_right) {
            ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
            ta_estree_push_node(estree, &(ta_estree_write_node){child, TA_ESTREE_EXPRESSION, TA_GRAMMAR_NO_SYMBOL});
            ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "right");
            ++operations;
        } else if (field == TA_GRAMMAR_FIELD_operator) {
            ta_bytes text = ta_estree_text(estree, &child);
            uint32_t start = (uint32_t)(text.data - estree->source.data);
            ta_estree_push_span(estree, start, start + (uint32_t)text.length);
            ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "operator");
        } else if (field == TA_GRAMMAR_FIELD_left) {
            ta_estree_push_node(estree, &(ta_estree_write_node){child, TA_ESTREE_EXPRESSION, TA_GRAMMAR_NO_SYMBOL});
            ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "left");
        }
    } while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&child)));
    for (unsigned at = 1; at < operations; ++at) {
        ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, variant->type);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "left");
    }
    if (operations) ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, variant->type);
}

/* The arguments of a call tail (or none), as an array. */
static void ta_estree_push_arguments(ta_estree *estree, const ta_estree_link *link)
{
    ta_estree_node arguments = link->tail;
    if (link->arguments && ta_estree_child_under(estree, &arguments, TA_GRAMMAR_FIELD_arguments))
        ta_estree_push_list(estree, &(ta_estree_property){0}, &(ta_estree_write_node){arguments, TA_ESTREE_EXPRESSION, 0});
    else {
        ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
        ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
    }
}

/* A link's properties after its inner expression, pushed in reverse. */
static void ta_estree_push_link_rest(ta_estree *estree, const ta_estree_link *link)
{
    const char *optional = link->optional ? "true" : "false";
    ta_estree_node part = link->tail;
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
    switch ((ta_estree_link_kind)link->kind) {
    case TA_ESTREE_MEMBER:
    case TA_ESTREE_INDEX: {
        bool index = link->kind == TA_ESTREE_INDEX;
        ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, optional);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "optional");
        ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, index ? "true" : "false");
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "computed");
        ta_estree_child_under(estree, &part, index ? TA_GRAMMAR_FIELD_index : TA_GRAMMAR_FIELD_property);
        ta_estree_push_node(estree, &(ta_estree_write_node){part, TA_ESTREE_EXPRESSION, TA_GRAMMAR_NO_SYMBOL});
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "property");
        return;
    }
    case TA_ESTREE_CALL:
        ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, optional);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "optional");
        ta_estree_push_arguments(estree, link);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "arguments");
        return;
    case TA_ESTREE_NEW:
        ta_estree_push_arguments(estree, link);
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "arguments");
        return;
    case TA_ESTREE_TAGGED:
        ta_estree_child_under(estree, &part, TA_GRAMMAR_FIELD_template);
        ta_estree_push_node(estree, &(ta_estree_write_node){part, TA_ESTREE_EXPRESSION, TA_GRAMMAR_NO_SYMBOL});
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "quasi");
        return;
    }
}

static void ta_estree_push_link_start(ta_estree *estree, const ta_estree_link *link)
{
    static const char *const types[] = {"MemberExpression", "MemberExpression", "CallExpression",
                                        "TaggedTemplateExpression", "NewExpression"};
    static const char *const inner[] = {"object", "object", "callee", "tag", "callee"};
    ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, inner[link->kind]);
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, types[link->kind]);
}

/* head call_tail*: the head's news, its member accesses, calls and tagged templates, innermost
 * first; an arguments tail completes the innermost new still open, else it is a call. With an
 * optional link, the whole chain is a ChainExpression. */
static void ta_estree_push_chain(ta_estree *estree, const ta_estree_write_node *write)
{
    ta_estree_node head = write->node, child = write->node;
    if (!ta_estree_child_under(estree, &head, TA_GRAMMAR_FIELD_head)) return;
    unsigned tails = 0, news = 0;
    if (tinyparse_tree_cursor_goto_first_child(ta_estree_cursor(&child))) {
        do tails += ta_estree_symbol(estree, &child) == TA_GRAMMAR_call_tail;
        while (tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child)));
    }
    ta_estree_node base = head;
    for (;;) {
        ta_estree_node arguments = base;
        if (ta_estree_symbol(estree, &base) != TA_GRAMMAR_new_expression ||
            ta_estree_child_under(estree, &arguments, TA_GRAMMAR_FIELD_arguments)) break;
        ++news;
        if (!ta_estree_child_under(estree, &base, TA_GRAMMAR_FIELD_constructor)) return;
    }
    size_t room = (size_t)(tails + news) * sizeof(ta_estree_link);
    uint8_t *floor = (uint8_t *)(estree->tasks + estree->count);
    if (room > (size_t)(estree->scratch_end - floor)) {
        estree->status = TA_TINYSCRIPT_LIMIT;
        return;
    }
    ta_estree_link *links = (ta_estree_link *)(estree->scratch_end - room);
    estree->scratch_end -= room;
    uint8_t *capacity_end = estree->scratch_end;
    unsigned count = 0, open = news;
    bool optional = false;
    child = write->node;
    tinyparse_tree_cursor_goto_first_child(ta_estree_cursor(&child));
    do {
        if (ta_estree_symbol(estree, &child) != TA_GRAMMAR_call_tail) continue;
        ta_estree_node part = child, question = child;
        ta_estree_link link = {.tail = child, .optional = ta_estree_child_of(estree, &question, TA_GRAMMAR_TOKEN_QUESTION_DOT)};
        optional = optional || link.optional;
        if (ta_estree_child_under(estree, &part, TA_GRAMMAR_FIELD_property)) link.kind = TA_ESTREE_MEMBER;
        else if (ta_estree_child_under(estree, &part, TA_GRAMMAR_FIELD_index)) link.kind = TA_ESTREE_INDEX;
        else if (ta_estree_child_under(estree, &part, TA_GRAMMAR_FIELD_template)) link.kind = TA_ESTREE_TAGGED;
        else if (open) {
            link.kind = TA_ESTREE_NEW;
            link.arguments = true;
            --open;
        } else {
            link.kind = TA_ESTREE_CALL;
            link.arguments = true;
        }
        links[count++] = link;
    } while (tinyparse_tree_cursor_goto_next_sibling(ta_estree_cursor(&child)));
    for (; open; --open) links[count++] = (ta_estree_link){.kind = TA_ESTREE_NEW};
    /* The capacity check leaves room for the tasks: each link pushes at most nine; scratch stays
     * above the tasks it is read by. */
    estree->capacity = (size_t)((ta_estree_task *)capacity_end - estree->tasks);
    if (optional) ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
    for (unsigned at = count; at-- > 0;) ta_estree_push_link_rest(estree, &links[at]);
    ta_estree_push_node(estree, &(ta_estree_write_node){base, TA_ESTREE_EXPRESSION, TA_GRAMMAR_NO_SYMBOL});
    for (unsigned at = 0; at < count; ++at) ta_estree_push_link_start(estree, &links[at]);
    if (optional) {
        ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "expression");
        ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, "ChainExpression");
    }
    /* The links are read now: give their room back. */
    estree->scratch_end += room;
    estree->capacity = (size_t)((ta_estree_task *)estree->scratch_end - estree->tasks);
}

/* A template's quasi: the text between its delimiters (the backticks and the substitutions). */
typedef struct { uint32_t start, end; bool tail; } ta_estree_quasi;

static void ta_estree_push_quasi(ta_estree *estree, ta_estree_quasi quasi)
{
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
    ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, quasi.tail ? "true" : "false");
    ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "tail");
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
    ta_estree_push_span(estree, quasi.start, quasi.end);
    if (estree->status == TA_TINYSCRIPT_OK) estree->tasks[estree->count - 1].kind = TA_ESTREE_TASK_RAW;
    ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "raw");
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, NULL);
    ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "value");
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, "TemplateElement");
}

static void ta_estree_push_template(ta_estree *estree, const ta_estree_variant *variant, const ta_estree_write_node *write)
{
    ta_estree_node child = write->node;
    if (!tinyparse_tree_cursor_goto_last_child(ta_estree_cursor(&child))) return;
    ta_estree_node self = write->node;
    uint32_t open = tinyparse_tree_cursor_start_byte(ta_estree_cursor(&self)) + 1;
    uint32_t close = tinyparse_tree_cursor_end_byte(ta_estree_cursor(&self)) - 1;
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_OBJECT, NULL);
    /* The quasis, last first. */
    ta_estree_push_text(estree, TA_ESTREE_TASK_CLOSE_ARRAY, NULL);
    uint32_t end = close;
    bool tail = true;
    ta_estree_node at = child;
    do {
        if (ta_estree_symbol(estree, &at) != TA_GRAMMAR_template_substitution) continue;
        ta_estree_push_quasi(estree, (ta_estree_quasi){tinyparse_tree_cursor_end_byte(ta_estree_cursor(&at)), end, tail});
        end = tinyparse_tree_cursor_start_byte(ta_estree_cursor(&at));
        tail = false;
    } while (tinyparse_tree_cursor_goto_previous_sibling(ta_estree_cursor(&at)));
    ta_estree_push_quasi(estree, (ta_estree_quasi){open, end, tail});
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_ARRAY, NULL);
    ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "quasis");
    ta_estree_push_list(estree, &(ta_estree_property){.symbol = TA_GRAMMAR_template_substitution},
                        &(ta_estree_write_node){write->node, TA_ESTREE_EXPRESSION, 0});
    ta_estree_push_text(estree, TA_ESTREE_TASK_KEY, "expressions");
    ta_estree_push_text(estree, TA_ESTREE_TASK_OPEN_OBJECT, variant->type);
}

static void ta_estree_unsupported(ta_estree *estree, ta_estree_node *node)
{
    estree->status = TA_TINYSCRIPT_UNSUPPORTED;
    estree->offset = tinyparse_tree_cursor_start_byte(ta_estree_cursor(node));
}

/* A node: its rule's first variant whose condition holds. */
static void ta_estree_project(ta_estree *estree, ta_estree_write_node write)
{
    const ta_estree_variant *variant = ta_estree_variant_for(estree, write.rule, &write);
    if (variant == NULL) {
        ta_estree_unsupported(estree, &write.node);
        return;
    }
    switch ((ta_estree_kind)variant->kind) {
    case TA_ESTREE_NONE:
    case TA_ESTREE_SKIP:
    case TA_ESTREE_SPLICE:
    case TA_ESTREE_FOLLOW:
        ta_estree_unsupported(estree, &write.node);
        return;
    case TA_ESTREE_NODE:
        ta_estree_push_object(estree, variant, &write);
        return;
    case TA_ESTREE_PASS: {
        ta_estree_write_node inner = {write.node, write.mode, TA_GRAMMAR_NO_SYMBOL};
        bool found = variant->field ? ta_estree_child_under(estree, &inner.node, variant->field)
                                    : ta_estree_first_significant(estree, &inner.node);
        if (found) ta_estree_push_node(estree, &inner);
        else ta_estree_push_text(estree, TA_ESTREE_TASK_WORD, "null");
        return;
    }
    case TA_ESTREE_FOLD:
        ta_estree_push_fold(estree, variant, &write);
        return;
    case TA_ESTREE_CHAIN:
        ta_estree_push_chain(estree, &write);
        return;
    case TA_ESTREE_TEMPLATE:
        ta_estree_push_template(estree, variant, &write);
        return;
    case TA_ESTREE_SELF:
        ta_estree_push_node(estree, &(ta_estree_write_node){write.node, write.mode, TA_GRAMMAR_NO_SYMBOL});
        return;
    }
}

static void ta_estree_run(ta_estree *estree, ta_estree_node root)
{
    ta_estree_push_node(estree, &(ta_estree_write_node){root, TA_ESTREE_EXPRESSION, TA_GRAMMAR_NO_SYMBOL});
    while (estree->count && estree->status == TA_TINYSCRIPT_OK) {
        ta_estree_task task = estree->tasks[--estree->count];
        switch ((ta_estree_task_kind)task.kind) {
        case TA_ESTREE_TASK_NODE:
            ta_estree_project(estree, (ta_estree_write_node){task.node, task.mode, task.rule});
            break;
        case TA_ESTREE_TASK_KEY:
            ta_estree_key(estree, task.text);
            break;
        case TA_ESTREE_TASK_SPAN:
            ta_estree_separate(estree);
            ta_estree_quote(estree, (ta_bytes){estree->source.data + task.start, task.end - task.start});
            break;
        case TA_ESTREE_TASK_NAME:
            ta_estree_separate(estree);
            ta_estree_name(estree, (ta_bytes){estree->source.data + task.start, task.end - task.start});
            break;
        case TA_ESTREE_TASK_RAW:
            ta_estree_separate(estree);
            ta_estree_raw(estree, (ta_bytes){estree->source.data + task.start, task.end - task.start});
            break;
        case TA_ESTREE_TASK_STRING:
            ta_estree_separate(estree);
            ta_estree_quote(estree, ta_text(task.text));
            break;
        case TA_ESTREE_TASK_WORD:
            ta_estree_separate(estree);
            ta_write(&estree->writer, ta_text(task.text));
            break;
        case TA_ESTREE_TASK_OPEN_OBJECT:
            ta_estree_separate(estree);
            ta_write_byte(&estree->writer, '{');
            estree->comma = false;
            if (task.text) {
                ta_estree_key(estree, "type");
                ta_estree_separate(estree);
                ta_estree_quote(estree, ta_text(task.text));
            }
            break;
        case TA_ESTREE_TASK_CLOSE_OBJECT:
            ta_write_byte(&estree->writer, '}');
            estree->comma = true;
            break;
        case TA_ESTREE_TASK_OPEN_ARRAY:
            ta_estree_separate(estree);
            ta_write_byte(&estree->writer, '[');
            estree->comma = false;
            break;
        case TA_ESTREE_TASK_CLOSE_ARRAY:
            ta_write_byte(&estree->writer, ']');
            estree->comma = true;
            break;
        }
        if (estree->writer.failed && estree->status == TA_TINYSCRIPT_OK) estree->status = TA_TINYSCRIPT_LIMIT;
    }
}

ta_tinyscript_status ta_estree_write(ta_tinyscript_compiler *compiler, const ta_estree_request *request,
                                     ta_tinyscript_diagnostic *diagnostic)
{
    if (!compiler || !request || !request->source || !request->output || !diagnostic) return TA_TINYSCRIPT_INVALID;
    *diagnostic = (ta_tinyscript_diagnostic){0};
    ta_parsed_tree parsed = {.module = request->module};
    ta_tinyscript_status status = ta_parse_tree(compiler, request->source, &parsed);
    if (status != TA_TINYSCRIPT_OK) {
        *diagnostic = parsed.diagnostic;
        return status;
    }
    uint8_t *base = request->workspace.data;
    size_t alignment = (size_t)(-(uintptr_t)base & (_Alignof(ta_estree_task) - 1));
    size_t usable = request->workspace.capacity > alignment ? request->workspace.capacity - alignment : 0;
    usable -= usable % sizeof(ta_estree_task);
    ta_estree estree = {
        .tree = tinyparse_parser_tree(parsed.parser),
        .grammar = parsed.grammar,
        .source = request->source->text,
        .module = request->module,
        .tasks = (ta_estree_task *)(void *)(base + alignment),
        .capacity = usable / sizeof(ta_estree_task),
        .scratch_end = base + alignment + usable,
        .writer = {request->output, false, false},
    };
    tinyparse_tree_cursor_storage root;
    tinyparse_tree_cursor_init(&root, estree.tree);
    ta_estree_run(&estree, root);
    tinyparse_parser_free(parsed.parser);
    if (estree.status == TA_TINYSCRIPT_UNSUPPORTED)
        *diagnostic = (ta_tinyscript_diagnostic){"no ESTree form for this node", 0, estree.offset, {0}};
    else if (estree.status == TA_TINYSCRIPT_LIMIT)
        *diagnostic = (ta_tinyscript_diagnostic){"ESTree workspace or output exhausted", 0, 0, {0}};
    return estree.status;
}
