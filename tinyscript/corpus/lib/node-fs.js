// node:fs with a default export, for the corpus's programs that import the
// module whole: tests/lib/node-fs.js, which Tinyscript's transcripts share,
// has named exports only.
import * as fs from "../../tests/lib/node-fs.js";
export * from "../../tests/lib/node-fs.js";
export default fs;
