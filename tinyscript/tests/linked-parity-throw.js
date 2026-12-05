// The twin of anonymous at the top of tests/linked-parity.js, compiled at run time: what it throws
// carries the same line and column (tests/cases/ compares them), and its file is "anonymous".
import { compile } from "tinyscript:compiler";

export function main() {
    return compile("x", "if (x) null.boom;\nreturn x;")(1);
}
