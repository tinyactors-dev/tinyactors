function anonymous(x
) {
if (x) null.boom;
return x;
}
// Functions compiled at run time read, call, construct, compare and print as the same functions
// compiled ahead of time (d-transparent-compiler). Each pair below is a function expression whose
// text is CreateDynamicFunction's (20.2.1.1.1: "function anonymous(" parameters "\n) {\n" body
// "\n}") and compile() of its parameters and body. main returns 0, else logs each difference and
// returns their count. tests/cases/ runs it as a release image and as a debug one (which keeps the
// source text toString prints), and compares the positions of what anonymous above and its compiled
// twin throw (tests/linked-parity-throw.js).
import { compile } from "tinyscript:compiler";

const pairs = [
    ["a, b", "return a + b;", function anonymous(a, b
) {
return a + b;
}],
    ["", "this.made = 1;", function anonymous(
) {
this.made = 1;
}],
    ["first, ...rest", "return rest.length;", function anonymous(first, ...rest
) {
return rest.length;
}],
    ["value = 2", "return { value };", function anonymous(value = 2
) {
return { value };
}],
    ["", "function inner(p, q) { return inner; } return inner;", function anonymous(
) {
function inner(p, q) { return inner; } return inner;
}],
    ["", "return (p) => p;", function anonymous(
) {
return (p) => p;
}],
    ["", "const named = function (p, q, r) { return 1; }; return named;", function anonymous(
) {
const named = function (p, q, r) { return 1; }; return named;
}],
    ["", "return class Box { constructor(v) { this.v = v; } get() { return this.v; } };", function anonymous(
) {
return class Box { constructor(v) { this.v = v; } get() { return this.v; } };
}],
    // JSON.parse and JSON.stringify are functions: read by name or by key and passed on, with a
    // reviver, a replacer and a toJSON, which run as guest code.
    ["", 'const p = JSON.parse, s = JSON["stringify"]; return [p(\'[1,{"a":2}]\', (k, v) => typeof v === "number" ? v * 2 : v), ["1", "2"].map(JSON.parse), s({a: 1, b: [2]}, (k, v) => k === "b" ? undefined : v), s({toJSON() { return "x"; }}), s([1], null, 2), [{a: 1}].map(JSON.stringify), JSON.parse.name + JSON.stringify.length];', function anonymous(
) {
const p = JSON.parse, s = JSON["stringify"]; return [p('[1,{"a":2}]', (k, v) => typeof v === "number" ? v * 2 : v), ["1", "2"].map(JSON.parse), s({a: 1, b: [2]}, (k, v) => k === "b" ? undefined : v), s({toJSON() { return "x"; }}), s([1], null, 2), [{a: 1}].map(JSON.stringify), JSON.parse.name + JSON.stringify.length];
}],
    ["", 'return [JSON["parse"]("[3]", (k, v) => k === "0" ? v + 1 : v), JSON["stringify"]([3], (k, v) => k === "0" ? v + 1 : v)];', function anonymous(
) {
return [JSON["parse"]("[3]", (k, v) => k === "0" ? v + 1 : v), JSON["stringify"]([3], (k, v) => k === "0" ? v + 1 : v)];
}],
];

let failures = 0;
function same(label, aot, linked) {
    if (aot === linked || (aot !== aot && linked !== linked)) return;
    console.log(label + ": " + String(aot) + " ahead of time, " + String(linked) + " at run time");
    failures++;
}

// What a guest can observe of a function value without calling it.
function describe(f) {
    const names = Object.getOwnPropertyNames(f).join();
    const name = Object.getOwnPropertyDescriptor(f, "name");
    const length = Object.getOwnPropertyDescriptor(f, "length");
    const prototype = Object.getOwnPropertyDescriptor(f, "prototype");
    return [typeof f, f.name, f.length, String(f), Function.prototype.toString.call(f), names,
        name.writable, name.enumerable, name.configurable, length.writable, length.configurable,
        prototype === undefined ? "none" : [prototype.writable, prototype.enumerable, prototype.configurable,
            typeof f.prototype, f.prototype && f.prototype.constructor === f].join(),
        Object.getPrototypeOf(f) === Function.prototype, f instanceof Function, f === f,
        new Set([f, f]).size, new Map([[f, 1]]).get(f), [f].includes(f), Object.is(f, f)].join("|");
}

// What new f() does: the receiver it makes and how it relates to f, or the error it throws.
function construct(f) {
    try {
        const made = new f(5);
        return [typeof made, made instanceof f, Object.getPrototypeOf(made) === f.prototype,
            JSON.stringify(made), made.constructor === f].join("|");
    } catch (error) {
        return error.name + ": " + error.message;
    }
}

function call(f) {
    try {
        const result = f(1, 2, 3);
        return typeof result === "function" ? describe(result) + "|" + (result() === result) : JSON.stringify(result);
    } catch (error) {
        return error.name + ": " + error.message;
    }
}

export function main() {
    for (const [parameters, body, aot] of pairs) {
        const linked = compile(parameters, body);
        const label = "(" + parameters + ") " + body;
        same(label + " describe", describe(aot), describe(linked));
        same(label + " construct", construct(aot), construct(linked));
        same(label + " call", call(aot), call(linked));
        same(label + " another compile", linked === compile(parameters, body), false);
    }
    // A function a compiled function declares has one identity, which properties stay on.
    const declares = compile("", "function h() { return h; } h.tag = 3; return [h, h(), h.tag];");
    const [h, back, tag] = declares();
    same("a declared function's identity", h === back, true);
    same("a declared function's property", tag, 3);
    same("a declared function's property read outside", h.tag, 3);
    same("a declared function is made at each call", declares()[0] === h, false);
    // A function the program made, called and compared from compiled code, and back.
    const program = (v) => v + 1;
    same("a program function through compiled code", compile("f", "return f;")(program), program);
    same("a compiled function through the program", compile("", "return function twice(v) { return v * 2; };")().name, "twice");
    // A class compiled at run time constructs, extends and is extended.
    const Box = compile("", "return class Box { constructor(v) { this.v = v; } get() { return this.v; } };")();
    class Wide extends Box { get() { return super.get() * 2; } }
    same("a compiled class extended by the program", new Wide(4).get(), 8);
    same("a compiled class's name", Box.name + Box.length, "Box1");
    // anonymous at the top of this file and its twin: the same value and the same text.
    const twin = compile("x", "if (x) null.boom;\nreturn x;");
    same("the twin's text", String(twin), String(anonymous));
    same("the twin's result", twin(0), anonymous(0));
    return failures;
}
