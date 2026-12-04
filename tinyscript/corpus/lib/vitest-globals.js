// vitest's globals (describe, it, test, expect, vi and the hooks) for test
// files whose project's vitest configuration sets globals: true. A
// program's entry under corpus/programs/ imports this module before its
// test file, so the globals exist when the test file is evaluated.
import {describe, it, test, expect, vi, beforeEach, afterEach, beforeAll, afterAll} from "vitest";

globalThis.describe = describe;
globalThis.it = it;
globalThis.test = test;
globalThis.expect = expect;
globalThis.vi = vi;
globalThis.beforeEach = beforeEach;
globalThis.afterEach = afterEach;
globalThis.beforeAll = beforeAll;
globalThis.afterAll = afterAll;
