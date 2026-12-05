/* Lowering of built-in calls: built-in reads, Math, Number and collection arguments, method
 * dispatch and visitors. */
#include "compiler-internal.h"

/* The second argument of a JSON call, read from the tokens after its parenthesis. A reviver, or a
 * replacer that is not null, undefined or an array literal, calls the guest body directly; any other
 * JSON.stringify calls it when the native serializer returns null (d-json-guest). JSON.parse without
 * a reviver links nothing (d-library-bodies). */
uint32_t ta_json_route(const ta_tokens *source, uint32_t position, bool stringify)
{
    const ta_token *tokens = source->tokens;
    uint32_t count = source->count, at = position, start = 0, depth = 0;
    for (; at < count; ++at) {
        ta_token token = tokens[at];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) break;
            --depth;
        } else if (!depth && ta_is(token, ",")) {
            if (start) break;
            start = at + 1;
        }
    }
    if (!start || start >= at) return stringify ? TA_JSON_FALLBACK : 0;
    if (at - start == 1 && (ta_is(tokens[start], "null") || ta_is(tokens[start], "undefined")))
        return stringify ? TA_JSON_FALLBACK : 0;
    if (!stringify) return TA_JSON_GUEST;
    if (ta_is(tokens[start], "[") && ta_is(tokens[at - 1], "]")) {
        uint32_t nesting = 0, close = start;
        for (; close < at; ++close) {
            if (ta_is(tokens[close], "(") || ta_is(tokens[close], "[") || ta_is(tokens[close], "{")) ++nesting;
            else if ((ta_is(tokens[close], ")") || ta_is(tokens[close], "]") || ta_is(tokens[close], "}")) && --nesting == 0) break;
        }
        if (close == at - 1) return TA_JSON_FALLBACK;
    }
    return TA_JSON_GUEST;
}

