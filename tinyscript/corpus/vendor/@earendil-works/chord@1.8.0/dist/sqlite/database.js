/**
 * A statement's limit as a parameter: `LIMIT +?`. SQLite's planner reads the value bound to a bare `LIMIT ?`, so every
 * bind of it expires the prepared statement and each run compiles it again (5 to 18 µs a run, about 15 for a first page
 * with an `exists`); the unary plus keeps the limit a parameter the planner does not read, and the statement prepared once
 * (D83, ERNDL-1297). Callers that bind a limit write this instead of `LIMIT ?`; a limit that is a constant of the
 * statement stays a literal in its text.
 */
export const BOUND_LIMIT = "LIMIT +?";
//# sourceMappingURL=database.js.map