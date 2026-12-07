// Error.prototype.stack (Error Stack Accessor): an accessor on Error.prototype. Its getter gives a
// string for an error and undefined for anything else; its setter takes a string only and gives the
// receiver an own data property, refusing Error.prototype itself.

function check(condition, label) {
    if (!condition) throw new Error("failed: " + label);
}

function throwsType(fn) {
    try { fn(); } catch (error) { return error instanceof TypeError; }
    return false;
}

export function main() {
    const descriptor = Object.getOwnPropertyDescriptor(Error.prototype, "stack");
    check(descriptor.get.name === "get stack" && descriptor.set.name === "set stack" && descriptor.set.length === 1, "names");
    check(!descriptor.enumerable && descriptor.configurable, "attributes");

    const declined = new RangeError("payment declined");
    check(typeof declined.stack === "string" && !Object.hasOwn(declined, "stack"), "an error's stack");
    check(descriptor.get.call({ id: "order-7" }) === undefined, "not an error");
    check(descriptor.get.call(Object.create(Error.prototype)) === undefined, "no [[ErrorData]]");
    check(throwsType(() => descriptor.get.call(42)), "primitive receiver");

    check(throwsType(() => { declined.stack = null; }), "null refused");
    check(typeof descriptor.get.call(declined) === "string", "slot kept after a refused set");
    declined.stack = "at checkout";
    const own = Object.getOwnPropertyDescriptor(declined, "stack");
    check(own.value === "at checkout" && own.writable && own.enumerable && own.configurable, "own data property");

    const receipt = { total: 40 };
    descriptor.set.call(receipt, "receipt trace");
    check(receipt.stack === "receipt trace", "any object takes it");
    check(throwsType(() => { Error.prototype.stack = "top"; }), "Error.prototype refuses");
    TypeError.prototype.stack = "inherited";
    check(Object.hasOwn(TypeError.prototype, "stack"), "another prototype takes it");
    return 0;
}
