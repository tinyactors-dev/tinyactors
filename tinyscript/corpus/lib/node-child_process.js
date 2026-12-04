// node:child_process with a default export, for the corpus's programs that import the
// module whole: tests/lib/node-child_process.js, which Tinyscript's transcripts share,
// has named exports only.
import * as childProcess from "../../tests/lib/node-child_process.js";
export * from "../../tests/lib/node-child_process.js";
export default childProcess;
