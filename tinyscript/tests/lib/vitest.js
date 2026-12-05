// tinyscript:test: the subset of vitest that test files of the corpus use,
// in the JavaScript Tinyscript compiles. Transcripts map "vitest" and
// "tinyscript:test" here.
//
// Tests run when they are declared: describe runs its body at once, and it
// runs its test with the hooks declared before it. Each test prints one
// line, ✓ or ×, its failure on the next; the runner's finish() prints the
// summary and throws when a test failed, so the program exits 1.
//
// A test or hook that returns a promise is awaited: the tests after it, and
// the hooks and summary of the describe around it, wait for it in order, as
// vitest runs them. The promise jobs run when the module's evaluation ends,
// so finish() sees every test that waits only on promises. Not here yet:
// fake timers and vi.waitFor; module mocking (vi.mock); snapshots. A mock
// records at most eight arguments and drops trailing undefined ones.

class AssertionError extends Error {
    constructor(message) {
        super(message);
        this.name = "AssertionError";
    }
}

const state = {path: [], scopes: [], passed: 0, failed: 0, skipped: 0, spies: [], pending: undefined};

function thenable(value) {
    return isObject(value) && typeof value.then === "function";
}

// The work waiting, until it settles: a hook's rejection there counts as a failure.
function track(promise) {
    const tracked = promise.then(() => {
        if (state.pending === tracked) state.pending = undefined;
        return undefined;
    }, (error) => {
        if (state.pending === tracked) state.pending = undefined;
        state.failed += 1;
        console.log("× " + (state.path.length === 0 ? "hook" : label("hook")));
        console.log("  → " + failure(error));
        return undefined;
    });
    state.pending = tracked;
}

// Runs step now, or after the work already waiting, so tests keep their order.
function schedule(step) {
    if (state.pending !== undefined) {
        track(state.pending.then(step));
        return;
    }
    const result = step();
    if (thenable(result)) track(result);
}

// Calls each hook in turn; a hook that returns a promise is awaited before the next.
function runHooks(list, index) {
    for (let at = index; at < list.length; at++) {
        const result = list[at]();
        if (thenable(result)) return result.then(() => runHooks(list, at + 1));
    }
    return undefined;
}

// then, or at once for a value that is not a promise.
function after(value, step) {
    return thenable(value) ? value.then(step) : step(value);
}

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
    if (asymmetric(value)) return value.toString();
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

function asymmetric(value) {
    return isObject(value) && typeof value.asymmetricMatch === "function";
}

function equals(left, right, strict) {
    if (asymmetric(right)) return right.asymmetricMatch(left);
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
    if (asymmetric(pattern)) return pattern.asymmetricMatch(actual);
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

// expect(promise).resolves and .rejects: each matcher waits for the promise and
// returns a promise of its check, which a test awaits.
function settled(actual, rejects, negated) {
    const matchers = {};
    for (const name of Object.keys(assertion(undefined, negated))) {
        if (name === "not") continue;
        matchers[name] = (a0, a1) => Promise.resolve(actual).then(
            (value) => {
                if (rejects) throw new AssertionError("expected promise to reject, it resolved to " + show(value));
                return assertion(value, negated)[name](a0, a1);
            },
            (error) => {
                if (!rejects) throw new AssertionError("expected promise to resolve, it rejected with " + show(error));
                /* rejects.toThrow matches the reason as toThrow matches what a function throws. */
                return assertion(name === "toThrow" ? () => { throw error; } : error, negated)[name](a0, a1);
            });
    }
    if (!negated) matchers.not = settled(actual, rejects, true);
    return matchers;
}

export function expect(actual) {
    const matchers = assertion(actual, false);
    matchers.resolves = settled(actual, false, false);
    matchers.rejects = settled(actual, true, false);
    return matchers;
}

function constructorMatches(value, constructor) {
    if (constructor === String) return typeof value === "string" || value instanceof String;
    if (constructor === Number) return typeof value === "number" || value instanceof Number;
    if (constructor === Boolean) return typeof value === "boolean" || value instanceof Boolean;
    if (constructor === BigInt) return typeof value === "bigint";
    if (constructor === Symbol) return typeof value === "symbol";
    if (constructor === Function) return typeof value === "function";
    if (constructor === Object) return typeof value === "object" && value !== null;
    return value instanceof constructor;
}

// expect.any(Constructor) and expect.anything(), matched inside toEqual, toMatchObject and toHaveBeenCalledWith.
expect.any = function (constructor) {
    if (typeof constructor !== "function") throw new TypeError("expect.any needs a constructor, got " + show(constructor));
    return {
        asymmetricMatch: (value) => constructorMatches(value, constructor),
        toString: () => "Any<" + String(constructor.name) + ">",
    };
};

expect.anything = function () {
    return {asymmetricMatch: (value) => value !== undefined && value !== null, toString: () => "Anything"};
};

// assert: chai's assert as vitest exports it, its common members.
function fail(message, fallback) {
    throw new AssertionError(message === undefined ? fallback : String(message));
}

export function assert(value, message) {
    if (!value) fail(message, "expected " + show(value) + " to be truthy");
}

assert.ok = assert;
assert.isOk = assert;
assert.notOk = (value, message) => { if (value) fail(message, "expected " + show(value) + " to be falsy"); };
assert.isTrue = (value, message) => { if (value !== true) fail(message, "expected " + show(value) + " to be true"); };
assert.isFalse = (value, message) => { if (value !== false) fail(message, "expected " + show(value) + " to be false"); };
assert.isDefined = (value, message) => { if (value === undefined) fail(message, "expected value to be defined"); };
assert.isUndefined = (value, message) => { if (value !== undefined) fail(message, "expected " + show(value) + " to be undefined"); };
assert.isNull = (value, message) => { if (value !== null) fail(message, "expected " + show(value) + " to be null"); };
assert.isNotNull = (value, message) => { if (value === null) fail(message, "expected value not to be null"); };
assert.equal = (actual, expected, message) => {
    if (actual != expected) fail(message, "expected " + show(actual) + " to equal " + show(expected));
};
assert.notEqual = (actual, expected, message) => {
    if (actual == expected) fail(message, "expected " + show(actual) + " not to equal " + show(expected));
};
assert.strictEqual = (actual, expected, message) => {
    if (!Object.is(actual, expected)) fail(message, "expected " + show(actual) + " to be " + show(expected));
};
assert.notStrictEqual = (actual, expected, message) => {
    if (Object.is(actual, expected)) fail(message, "expected " + show(actual) + " not to be " + show(expected));
};
assert.deepEqual = (actual, expected, message) => {
    if (!equals(actual, expected, false)) fail(message, "expected " + show(actual) + " to deeply equal " + show(expected));
};
assert.notDeepEqual = (actual, expected, message) => {
    if (equals(actual, expected, false)) fail(message, "expected " + show(actual) + " not to deeply equal " + show(expected));
};
assert.include = (haystack, needle, message) => {
    let found = false;
    if (typeof haystack === "string") found = haystack.includes(needle);
    else for (const item of haystack) if (item === needle) found = true;
    if (!found) fail(message, "expected " + show(haystack) + " to include " + show(needle));
};
assert.lengthOf = (value, length, message) => {
    if (value.length !== length) fail(message, "expected " + show(value) + " to have length " + String(length));
};
assert.instanceOf = (value, constructor, message) => {
    if (!(value instanceof constructor)) fail(message, "expected " + show(value) + " to be an instance of " + String(constructor.name));
};
assert.throws = (body, expected, message) => {
    let thrown = false;
    let error = undefined;
    try { body(); } catch (caught) { thrown = true; error = caught; }
    if (!thrown || !thrownMatches(error, expected)) fail(message, "expected function to throw " + show(expected));
};
assert.fail = (message) => fail(message, "assert.fail()");

// expectTypeOf checks types only, which TypeScript did before the types were erased: every
// matcher accepts and returns the chain again.
function typeChain() {
    const chain = {};
    const accept = () => chain;
    for (const name of ["toEqualTypeOf", "toMatchTypeOf", "toExtend", "toMatchObjectType", "toBeAny", "toBeUnknown",
        "toBeNever", "toBeFunction", "toBeObject", "toBeArray", "toBeString", "toBeNumber", "toBeBoolean", "toBeBigInt",
        "toBeSymbol", "toBeNull", "toBeUndefined", "toBeNullable", "toBeVoid", "toBeCallableWith", "toBeConstructibleWith",
        "toHaveProperty", "toBeTypeOf", "branded", "parameter", "extract", "exclude", "pick", "omit"])
        chain[name] = accept;
    for (const name of ["not", "returns", "resolves", "parameters", "constructorParameters", "instance", "items",
        "thisParameter", "guards", "asserts"])
        chain[name] = chain;
    return chain;
}

export function expectTypeOf() {
    return typeChain();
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

// describe(name, body), describe(name, options, body) or describe(name, body, options): options.skip
// skips it, as describe.skip does. Its body runs at once and declares its tests.
function describeWith(name, body, skip) {
    const outer = scope();
    state.path.push(String(name));
    const current = {before: [], after: [], afterAll: [], skip: skip || (outer !== undefined && outer.skip)};
    state.scopes.push(current);
    try {
        body();
    } finally {
        state.scopes.pop();
        state.path.pop();
        schedule(() => runHooks(current.afterAll, 0));
    }
}

export function describe(name, second, third) {
    const options = typeof second === "function" ? third : second;
    const body = typeof second === "function" ? second : third;
    describeWith(name, body, isObject(options) && options.skip === true);
}

describe.skip = function (name, second, third) {
    describeWith(name, typeof second === "function" ? second : third, true);
};

// A test's run: the hooks around it, from the outer describe in, its body, then the after
// hooks back out; each awaited when it returns a promise. It settles to nothing and
// records the outcome itself.
function runTest(title, scopes, body) {
    const before = [];
    const afterward = [];
    for (const level of scopes) for (const hook of level.before) before.push(hook);
    for (let index = scopes.length - 1; index >= 0; index--) for (const hook of scopes[index].after) afterward.push(hook);
    const passed = () => {
        state.passed += 1;
        console.log("✓ " + title);
        return undefined;
    };
    const failed = (error) => {
        state.failed += 1;
        console.log("× " + title);
        console.log("  → " + failure(error));
        return undefined;
    };
    const finishing = (error, threw) => {
        let cleanup = undefined;
        try {
            cleanup = runHooks(afterward, 0);
        } catch (hookError) {
            return failed(threw ? error : hookError);
        }
        if (thenable(cleanup)) return cleanup.then(() => threw ? failed(error) : passed(), (hookError) => failed(threw ? error : hookError));
        return threw ? failed(error) : passed();
    };
    let outcome = undefined;
    try {
        outcome = after(runHooks(before, 0), () => body());
    } catch (error) {
        return finishing(error, true);
    }
    if (thenable(outcome)) return outcome.then(() => finishing(undefined, false), (error) => finishing(error, true));
    return finishing(undefined, false);
}

export function it(name, body) {
    const title = label(name);
    const current = scope();
    if (current !== undefined && current.skip) {
        schedule(() => {
            state.skipped += 1;
            console.log("↓ " + title + " [skipped]");
            return undefined;
        });
        return;
    }
    const scopes = [];
    for (const level of state.scopes) scopes.push(level);
    schedule(() => runTest(title, scopes, body));
}

it.skip = function (name) {
    const title = label(name);
    schedule(() => {
        state.skipped += 1;
        console.log("↓ " + title + " [skipped]");
        return undefined;
    });
};

it.todo = function (name) {
    const title = label(name);
    schedule(() => {
        state.skipped += 1;
        console.log("↓ " + title + " [todo]");
        return undefined;
    });
};

// it.each and describe.each: a name per row, printf's %s, %d, %i, %f, %j, %o and %% taken
// from an array row's items in turn, $key from an object row's; an array row is spread.
function format(name, row, index) {
    const items = Array.isArray(row) ? row : [row];
    let next = 0;
    let result = "";
    const text = String(name);
    for (let at = 0; at < text.length; at++) {
        const character = text[at];
        if (character === "%" && at + 1 < text.length) {
            const code = text[at + 1];
            if (code === "%") { result += "%"; at++; continue; }
            if (code === "#") { result += String(index); at++; continue; }
            if (code === "s" || code === "d" || code === "i" || code === "f" || code === "j" || code === "o" || code === "p") {
                const value = items[next++];
                if (code === "s") result += typeof value === "string" ? value : show(value);
                else if (code === "d" || code === "f") result += String(Number(value));
                else if (code === "i") result += String(Math.trunc(Number(value)));
                else if (code === "j") result += JSON.stringify(value);
                else result += show(value);
                at++;
                continue;
            }
        }
        if (character === "$" && isObject(row) && !Array.isArray(row)) {
            let end = at + 1;
            while (end < text.length && /[A-Za-z0-9_.]/.test(text[end])) end++;
            if (end > at + 1) {
                let value = row;
                for (const key of text.substring(at + 1, end).split(".")) value = isObject(value) ? value[key] : undefined;
                result += typeof value === "string" ? value : show(value);
                at = end - 1;
                continue;
            }
        }
        result += character;
    }
    return result;
}

function each(declare) {
    return (table) => (name, body) => {
        for (let index = 0; index < table.length; index++) {
            const row = table[index];
            declare(format(name, row, index), () => Array.isArray(row) ? body.apply(undefined, row) : body(row));
        }
    };
}

it.each = each(it);
describe.each = each(describe);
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
    schedule(hook);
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
    if (state.pending !== undefined) {
        const waiting = state.pending;
        state.pending = undefined;
        return waiting.then(() => finish());
    }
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
