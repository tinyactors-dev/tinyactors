// node:os with a default export, for the corpus's programs that import the
// module whole: tests/lib/node-os.js, which Tinyscript's transcripts share,
// has named exports only.
import * as os from "../../tests/lib/node-os.js";
export * from "../../tests/lib/node-os.js";
export default os;
