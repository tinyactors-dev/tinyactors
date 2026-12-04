// node:path with a default export, for the corpus's programs that import the
// module whole: tests/lib/node-path.js, which Tinyscript's transcripts share,
// has named exports only.
import * as path from "../../tests/lib/node-path.js";
export * from "../../tests/lib/node-path.js";
export const posix = path;
export default {...path, posix: path};
