// tinyscript:test: the subset of vitest that test files of the corpus use,
// in the JavaScript Tinyscript compiles. Transcripts map "vitest" and
// "tinyscript:test" here.
//
// Tests run when they are declared: describe runs its body at once, and it
// runs its test with the hooks declared before it. Each test prints one
// line, ✓ or ×, its failure on the next; the runner's finish() prints the
// summary and throws when a test failed, so the program exits 1.
//
// Not here yet: async tests, fake timers and vi.waitFor, which need
// promises (packet p2-async); module mocking (vi.mock); snapshots.
// Tinyscript has no rest parameters or arguments object, so a mock records
// at most eight arguments and drops trailing undefined ones.

class AssertionError extends Error {
    constructor(message) {
        super(message);
        this.name = "AssertionError";
    }
}

const state = {path: [], scopes: [], passed: 0, failed: 0, skipped: 0, spies: []};

function joined(parts, separator) {
    let result = "";
    for (let index = 0; index < parts.length; index++) {
        if (index > 0) result += separator;
        result += parts[index];
    }
    return result;
}

// --- Showing values in messages ---

function show(value, depth) {
    const level = depth === undefined ? 0 : depth;
    if (value === undefined) return "undefined";
    if (typeof value === "string") return JSON.stringify(value);
    if (typeof value === "bigint") return String(value) + "n";
    if (typeof value === "function") return value.mock ? "[MockFunction]" : "[Function]";
    if (typeof value !== "object" || value === null) return Object.is(value, -0) ? "-0" : String(value);
    if (value instanceof Error) return value.name + ": " + value.message;
    if (level > 3) return Array.isArray(value) ? "[Array]" : "[Object]";
    const parts = [];
    if (Array.isArray(value)) {
        for (const item of value) parts.push(show(item, level + 1));
        return "[" + joined(parts, ", ") + "]";
    }
    for (const key of Object.keys(value)) parts.push(key + ": " + show(value[key], level + 1));
    return parts.length === 0 ? "{}" : "{ " + joined(parts, ", ") + " }";
}

// --- Equality ---

function isObject(value) {
    return typeof value === "object" && value !== null;
}

function definedKeys(value, strict) {
    const keys = [];
    for (const key of Object.keys(value))
        if (strict || value[key] !== undefined) keys.push(key);
    return keys;
}

function equals(left, right, strict) {
    if (Object.is(left, right)) return true;
    if (!isObject(left) || !isObject(right)) return false;
    if (Array.isArray(left) !== Array.isArray(right)) return false;
    if (strict && Object.getPrototypeOf(left) !== Object.getPrototypeOf(right)) return false;
    if (left instanceof Error && right instanceof Error)
        return left.name === right.name && left.message === right.message;
    if (Array.isArray(left)) {
        if (left.length !== right.length) return false;
        for (let index = 0; index < left.length; index++)
            if (!equals(left[index], right[index], strict)) return false;
        return true;
    }
    const keys = definedKeys(left, strict);
    if (keys.length !== definedKeys(right, strict).length) return false;
    for (const key of keys)
        if (!Object.hasOwn(right, key) || !equals(left[key], right[key], strict)) return false;
    return true;
}

// toMatchObject: every property of the pattern, recursively, arrays element by element.
function matches(actual, pattern) {
    if (!isObject(pattern) || !isObject(actual)) return equals(actual, pattern, false);
    if (Array.isArray(pattern)) {
        if (!Array.isArray(actual) || actual.length !== pattern.length) return false;
        for (let index = 0; index < pattern.length; index++)
            if (!matches(actual[index], pattern[index])) return false;
        return true;
    }
    for (const key of Object.keys(pattern))
        if (!(key in actual) || !matches(actual[key], pattern[key])) return false;
    return true;
}

// --- expect ---

function check(pass, negated, message) {
    if (pass === negated) throw new AssertionError(message(negated ? "not " : ""));
}

function calls(actual) {
    if (typeof actual !== "function" || !actual.mock)
        throw new TypeError(show(actual) + " is not a spy or a call to a spy");
    return actual.mock.calls;
}

// Tinyscript lacks Array.prototype.slice, shift and join: loops instead.
function trimmed(list) {
    let length = list.length;
    while (length > 0 && list[length - 1] === undefined) length--;
    const result = [];
    for (let index = 0; index < length; index++) result.push(list[index]);
    return result;
}

function thrownMatches(error, expected) {
    if (expected === undefined) return true;
    const message = isObject(error) ? String(error.message) : String(error);
    if (typeof expected === "string") return message.includes(expected);
    if (Object.prototype.toString.call(expected) === "[object RegExp]") return expected.test(message);
    if (typeof expected === "function") return error instanceof expected;
    if (expected instanceof Error) return message === expected.message;
    return matches(error, expected);
}

function assertion(actual, negated) {
    const matchers = {
        toBe(expected) {
            check(Object.is(actual, expected), negated,
                (not) => "expected " + show(actual) + " " + not + "to be " + show(expected));
        },
        toEqual(expected) {
            check(equals(actual, expected, false), negated,
                (not) => "expected " + show(actual) + " " + not + "to deeply equal " + show(expected));
        },
        toStrictEqual(expected) {
            check(equals(actual, expected, true), negated,
                (not) => "expected " + show(actual) + " " + not + "to strictly equal " + show(expected));
        },
        toMatchObject(expected) {
            check(matches(actual, expected), negated,
                (not) => "expected " + show(actual) + " " + not + "to match object " + show(expected));
        },
        toContain(item) {
            let found = false;
            if (typeof actual === "string") found = actual.includes(item);
            else if (Array.isArray(actual)) {
                for (const element of actual) if (element === item) found = true;
            } else throw new TypeError(show(actual) + " cannot contain " + show(item));
            check(found, negated, (not) => "expected " + show(actual) + " " + not + "to contain " + show(item));
        },
        toHaveLength(length) {
            const has = actual !== null && actual !== undefined && actual.length === length;
            check(has, negated, (not) => "expected " + show(actual) + " " + not + "to have length " + String(length));
        },
        toHaveProperty(key, expected) {
            const has = isObject(actual) && key in actual &&
                (expected === undefined || equals(actual[key], expected, false));
            check(has, negated, (not) => "expected " + show(actual) + " " + not + "to have property " + String(key));
        },
        toBeUndefined() {
            check(actual === undefined, negated, (not) => "expected " + show(actual) + " " + not + "to be undefined");
        },
        toBeDefined() {
            check(actual !== undefined, negated, (not) => "expected " + show(actual) + " " + not + "to be defined");
        },
        toBeNull() {
            check(actual === null, negated, (not) => "expected " + show(actual) + " " + not + "to be null");
        },
        toBeTruthy() {
            check(!!actual, negated, (not) => "expected " + show(actual) + " " + not + "to be truthy");
        },
        toBeFalsy() {
            check(!actual, negated, (not) => "expected " + show(actual) + " " + not + "to be falsy");
        },
        toBeGreaterThan(bound) {
            check(actual > bound, negated, (not) => "expected " + show(actual) + " " + not + "to be greater than " + show(bound));
        },
        toBeLessThan(bound) {
            check(actual < bound, negated, (not) => "expected " + show(actual) + " " + not + "to be less than " + show(bound));
        },
        toBeInstanceOf(constructor) {
            check(actual instanceof constructor, negated,
                (not) => "expected " + show(actual) + " " + not + "to be an instance of " + String(constructor.name));
        },
        toThrow(expected) {
            if (typeof actual !== "function") throw new TypeError(show(actual) + " is not a function");
            let thrown = false;
            let error = undefined;
            try {
                actual();
            } catch (caught) {
                thrown = true;
                error = caught;
            }
            check(thrown && thrownMatches(error, expected), negated, (not) => thrown ?
                "expected " + show(error) + " " + not + "to match " + show(expected) :
                "expected function " + not + "to throw" + (expected === undefined ? "" : " " + show(expected)));
        },
        toHaveBeenCalled() {
            const count = calls(actual).length;
            check(count > 0, negated,
                (not) => "expected spy " + not + "to be called, it was called " + String(count) + " times");
        },
        toHaveBeenCalledTimes(times) {
            const count = calls(actual).length;
            check(count === times, negated, (not) => "expected spy " + not + "to be called " + String(times) +
                " times, it was called " + String(count) + " times");
        },
        toHaveBeenCalledWith(a0, a1, a2, a3, a4, a5, a6, a7) {
            const expected = trimmed([a0, a1, a2, a3, a4, a5, a6, a7]);
            const made = calls(actual);
            let found = false;
            for (const call of made) if (equals(call, expected, false)) found = true;
            check(found, negated, (not) => {
                const seen = [];
                for (const call of made) seen.push(show(call));
                return "expected spy " + not + "to be called with " + show(expected) +
                    ", its calls were " + (seen.length === 0 ? "none" : joined(seen, ", "));
            });
        },
    };
    if (!negated) matchers.not = assertion(actual, true);
    return matchers;
}

export function expect(actual) {
    return assertion(actual, false);
}

// --- describe, it and their hooks ---

function scope() {
    return state.scopes[state.scopes.length - 1];
}

function label(name) {
    return joined(state.path.concat([String(name)]), " > ");
}

function failure(error) {
    if (isObject(error) && typeof error.message === "string")
        return String(error.name) + ": " + error.message;
    return "thrown: " + show(error);
}

export function describe(name, body) {
    const outer = scope();
    state.path.push(String(name));
    state.scopes.push({before: [], after: [], afterAll: [], skip: outer !== undefined && outer.skip});
    try {
        body();
    } finally {
        const finished = state.scopes.pop();
        state.path.pop();
        for (const hook of finished.afterAll) hook();
    }
}

describe.skip = function (name, body) {
    state.path.push(String(name));
    state.scopes.push({before: [], after: [], afterAll: [], skip: true});
    try {
        body();
    } finally {
        state.scopes.pop();
        state.path.pop();
    }
};

export function it(name, body) {
    const title = label(name);
    const current = scope();
    if (current !== undefined && current.skip) {
        state.skipped += 1;
        console.log("↓ " + title + " [skipped]");
        return;
    }
    try {
        for (const level of state.scopes)
            for (const hook of level.before) hook();
        try {
            const result = body();
            if (isObject(result) && typeof result.then === "function")
                throw new Error("async tests need promises, which Tinyscript lacks (packet p2-async)");
        } finally {
            for (let index = state.scopes.length - 1; index >= 0; index--)
                for (const hook of state.scopes[index].after) hook();
        }
        state.passed += 1;
        console.log("✓ " + title);
    } catch (error) {
        state.failed += 1;
        console.log("× " + title);
        console.log("  → " + failure(error));
    }
}

it.skip = function (name) {
    state.skipped += 1;
    console.log("↓ " + label(name) + " [skipped]");
};

it.todo = function (name) {
    state.skipped += 1;
    console.log("↓ " + label(name) + " [todo]");
};

export const test = it;

function hooks() {
    if (state.scopes.length === 0) state.scopes.push({before: [], after: [], afterAll: [], skip: false});
    return scope();
}

export function beforeEach(hook) {
    hooks().before.push(hook);
}

export function afterEach(hook) {
    hooks().after.push(hook);
}

export function beforeAll(hook) {
    hook();
}

export function afterAll(hook) {
    hooks().afterAll.push(hook);
}

// --- vi ---

function mockFunction(implementation, name) {
    const mock = {calls: [], results: [], instances: [], lastCall: undefined};
    const once = {queue: [], next: 0};
    let current = implementation;
    let mockName = name;
    const fn = function (a0, a1, a2, a3, a4, a5, a6, a7) {
        const args = trimmed([a0, a1, a2, a3, a4, a5, a6, a7]);
        mock.calls.push(args);
        mock.lastCall = args;
        mock.instances.push(this);
        const next = once.next < once.queue.length ? once.queue[once.next] : current;
        if (once.next < once.queue.length) once.next += 1;
        try {
            const value = next === undefined ? undefined : next.apply(this, args);
            mock.results.push({type: "return", value: value});
            return value;
        } catch (error) {
            mock.results.push({type: "throw", value: error});
            throw error;
        }
    };
    fn.mock = mock;
    fn.mockImplementation = function (replacement) {
        current = replacement;
        return fn;
    };
    fn.mockImplementationOnce = function (replacement) {
        once.queue.push(replacement);
        return fn;
    };
    fn.mockReturnValue = function (value) {
        current = function () { return value; };
        return fn;
    };
    fn.mockReturnValueOnce = function (value) {
        once.queue.push(function () { return value; });
        return fn;
    };
    fn.mockClear = function () {
        mock.calls = [];
        mock.results = [];
        mock.instances = [];
        mock.lastCall = undefined;
        return fn;
    };
    fn.mockReset = function () {
        fn.mockClear();
        once.queue = [];
        once.next = 0;
        current = undefined;
        return fn;
    };
    fn.mockRestore = function () {
        fn.mockReset();
        return fn;
    };
    fn.getMockName = function () { return mockName; };
    fn.mockName = function (value) {
        mockName = value;
        return fn;
    };
    return fn;
}

export const vi = {
    fn(implementation) {
        return mockFunction(implementation, "vi.fn()");
    },
    spyOn(object, method) {
        const original = object[method];
        if (typeof original !== "function") throw new TypeError(String(method) + " is not a function");
        const spy = mockFunction(original, String(method));
        spy.mockRestore = function () {
            spy.mockClear();
            object[method] = original;
            return spy;
        };
        object[method] = spy;
        state.spies.push(spy);
        return spy;
    },
    isMockFunction(value) {
        return typeof value === "function" && value.mock !== undefined;
    },
    clearAllMocks() {
        for (const spy of state.spies) spy.mockClear();
    },
    restoreAllMocks() {
        for (const spy of state.spies) spy.mockRestore();
        state.spies = [];
    },
};

// --- The runner's end ---

export function finish() {
    const total = state.passed + state.failed + state.skipped;
    let line = "Tests  ";
    if (state.failed > 0) line += String(state.failed) + " failed | ";
    line += String(state.passed) + " passed";
    if (state.skipped > 0) line += " | " + String(state.skipped) + " skipped";
    console.log("");
    console.log(line + " (" + String(total) + ")");
    if (state.failed > 0) throw new AssertionError(String(state.failed) + " of " + String(total) + " tests failed");
    return state.passed;
}
