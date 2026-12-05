// Durable's identifiers: numeric record IDs and seqs given their brands at a trusted boundary, and the strings Storage
// indexes as plain text (task kinds, request IDs, document kinds and keys) with what they may hold.
/** Apply an erased ID brand at a trusted numeric allocation or decoding boundary. */
export function idFromNumber(value) {
    return value;
}
/** Apply the erased commit-sequence brand at a trusted storage boundary. */
export function seqFromNumber(value) {
    return value;
}
/**
 * Why `value` cannot be the identity `what`, or `undefined` when it can. Backends keep identities as plain text: a lone
 * surrogate becomes U+FFFD in some SQLite bindings and Chord's store refuses NUL. An empty request ID or document key
 * would match Chord's `""` for an absent one.
 */
export function identityProblem(what, value) {
    if (value === "" && (what === "Request ID" || what === "Document key"))
        return `${what} must not be empty`;
    if (!value.isWellFormed() || value.includes("\0")) {
        return `${what} ${JSON.stringify(value)} contains a lone surrogate or NUL`;
    }
    return undefined;
}
/** Throws a `TypeError` for an identity `identityProblem` refuses, where it enters Durable. */
export function checkIdentity(what, value) {
    const problem = identityProblem(what, value);
    if (problem !== undefined)
        throw new TypeError(problem);
}
//# sourceMappingURL=ids.js.map