// %AsyncFunction%, %GeneratorFunction% and %AsyncGeneratorFunction%, reached through their
// prototypes' constructor: none is a global name. Their shape is what ECMA-262 gives them; compiling
// source text through them waits for the Function constructor, so main never calls one.
const kinds = [
    [async function () {}, "AsyncFunction"],
    [function* () {}, "GeneratorFunction"],
    [async function* () {}, "AsyncGeneratorFunction"],
];
export function main() {
    const results = [];
    for (const [sample, name] of kinds) {
        const parent = Object.getPrototypeOf(sample);
        const C = parent.constructor;
        const own = Object.getOwnPropertyDescriptor(C, "prototype");
        const back = Object.getOwnPropertyDescriptor(parent, "constructor");
        results.push([
            typeof C, C.name, C.length, C !== Function, Object.getPrototypeOf(C) === Function,
            own.value === parent, own.writable, own.enumerable, own.configurable,
            back.writable, back.enumerable, back.configurable,
            sample instanceof C, String(C) === "function " + name + "() { [native code] }",
            typeof globalThis[name],
        ].join(" "));
    }
    return results.join("\n");
}
