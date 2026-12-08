/* The ESTree projection (d-estree, d-ir-generated): a source's syntax tree written as ESTree JSON,
 * the shape tinyscript:compiler returns. The mapping from the grammar's symbols and fields to
 * ESTree's node types and properties is the specification's <estree>; spec/estree.xq generates
 * its tables (build/estree.inc), which src/estree.c reads. */
#ifndef TA_TINYSCRIPT_ESTREE_H
#define TA_TINYSCRIPT_ESTREE_H

#include "internal.h"
#include "tinyparse.h"
#include "grammar-symbols.h"

/* A parsed source and the tables of the grammar that parsed it (src/source.c). */
typedef struct {
    tinyparse_parser *parser; /* NULL on failure; the caller frees it */
    const ta_grammar_table *grammar;
    ta_tinyscript_diagnostic diagnostic;
    bool module; /* In: parse as module code, whose top level is [+Await]. */
} ta_parsed_tree;

ta_tinyscript_status ta_parse_tree(ta_tinyscript_compiler *scanner, const ta_tinyscript_source *source,
                                   ta_parsed_tree *tree);

typedef struct {
    const ta_tinyscript_source *source;
    bool module;          /* Program's sourceType: "module", else "script" */
    ta_buffer workspace;  /* the projection's stack and scratch; contents discarded */
    ta_buffer *output;    /* the JSON text */
} ta_estree_request;

/* Parses the source and writes its ESTree JSON to request->output. INVALID with the diagnostic for
 * a source that does not parse, UNSUPPORTED for a node the mapping has no form for (the diagnostic's
 * offset is the node's), LIMIT when the workspace or the output is too small. */
ta_tinyscript_status ta_estree_write(ta_tinyscript_compiler *compiler, const ta_estree_request *request,
                                     ta_tinyscript_diagnostic *diagnostic);

#endif
