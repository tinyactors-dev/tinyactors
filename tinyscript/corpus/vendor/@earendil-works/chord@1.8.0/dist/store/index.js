// The store for apps: opening it over a backend, tables with their queries, writes and migrations, export and
// import of archives (with their JSONL encoding), a host's data (export, import, delete), the outbox, text order;
// cached tables (their spec and read types, ERNDL-1354; the index forms are the contracts').
export { sqliteBackend } from "./backend.js";
export { defineColumns } from "./column-set.js";
export { add, and, coalesce, compile, concat, eq, exists, existsNode, gt, gte, inArray, isNull, lt, lte, max, min, ne, not, or, prefix, replacePrefix, sub, when, } from "./expression.js";
export { host } from "./host-column.js";
export { exportHostData, readHostArchive, } from "./host-data.js";
export { importStore } from "./import.js";
export { json } from "./json-column.js";
export { decodeJsonl, encodeJsonl } from "./jsonl.js";
export { query } from "./query.js";
export { openStore } from "./store.js";
export { defineTable } from "./table.js";
export { evolveTable, } from "./table-evolve.js";
export { compareText } from "./text.js";
//# sourceMappingURL=index.js.map