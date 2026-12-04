export function main() {
    const cause = {retry: false};
    const options = Object.create({cause});
    const error = new TypeError("disconnected", options);
    if (!Error.isError(error) || !TypeError.isError(error) || Error.isError(Error.prototype)) return 1;
    if (error.name !== "TypeError" || error.message !== "disconnected" || error.cause !== cause) return 2;
    if (Object.getPrototypeOf(error) !== TypeError.prototype || Object.getPrototypeOf(TypeError.prototype) !== Error.prototype) return 3;
    if (Object.keys(error).length !== 0 || !Object.hasOwn(error, "message") || !Object.hasOwn(error, "cause")) return 4;
    if (String(error) !== "TypeError: disconnected" || error.toString() !== String(error)) return 5;
    const empty = RangeError(undefined, {cause: undefined});
    if (empty.toString() !== "RangeError" || Object.hasOwn(empty, "message") || !Object.hasOwn(empty, "cause")) return 6;
    error.name = "";
    if (String(error) !== "disconnected") return 7;
    error.message = "";
    if (String(error) !== "") return 8;
    error.name = ["Retry", 2];
    error.message = new SyntaxError("bad input");
    if (String(error) !== "Retry,2: SyntaxError: bad input") return 9;
    const spoof = Object.create(TypeError.prototype);
    if (Error.isError(spoof) || String(spoof) !== "TypeError") return 10;
    Object.setPrototypeOf(error, null);
    if (!Error.isError(error)) return 11;
    try { throw ReferenceError(132); } catch (e) {
        if (!Error.isError(e) || e.message !== "132" || e.name !== "ReferenceError") return 12;
    }
    const input = Error("retry", {cause});
    if (input.cause !== cause || Object.getPrototypeOf(input) !== Error.prototype ||
        !Error.isError(new Error())) return 13;
    if (new URIError().name !== "URIError" || EvalError("policy").message !== "policy") return 14;
    return 0;
}
