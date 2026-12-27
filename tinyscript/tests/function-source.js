// SOURCE_GAP_MARKER is outside every function, so no function's text keeps it.
function named /* header */ (n) {
    // Preserve this comment, including the snowman ☃.
    return n + 1;
}
function outer(order) {
    // NESTED_GAP: inside outer, outside inner; outer's text keeps it.
    function inner(item) { return item.total; }
    return inner;
}
const arrow = (n /* input */) => n + 1;
export function main() {
    const show = Function.prototype.toString;
    const nativeText = "function () { [native code] }";
    if (show.length!==0 || show.name!=="toString" || show.call(Array.isArray)!=="function isArray() { [native code] }") return 1;
    if (show.call(arrow.bind(null))!==nativeText || show.call(Function.prototype[Symbol.hasInstance])!=="function [Symbol.hasInstance]() { [native code] }") return 2;
    try { show.call({}); return 3; } catch (e) { if (e.name!=="TypeError") return 4; }
    const obj = { ["thing"] /* method */ (arg) { return arg; } };
    class Panel { constructor() {} static /* storage */ field () { return 7; } }
    const Empty = class { m() { return arrow; } };
    if (String(named) !== named.toString()) return 11;
    if (named.toString() === nativeText) {
        return show.call(Panel)===nativeText && obj.thing.toString()===nativeText ? 10 : 5;
    }
    if (named.toString() !== "function named /* header */ (n) {\n    // Preserve this comment, including the snowman ☃.\n    return n + 1;\n}") return 6;
    if (arrow.toString() !== "(n /* input */) => n + 1" || obj.thing.toString() !== '["thing"] /* method */ (arg) { return arg; }') return 7;
    if (Panel.toString() !== "class Panel { constructor() {} static /* storage */ field () { return 7; } }" || Panel.field.toString() !== "field () { return 7; }") return 8;
    if (Empty.toString()!=="class { m() { return arrow; } }" || Empty.prototype.m.toString()!=="m() { return arrow; }") return 9;
    if (outer.toString() !== "function outer(order) {\n    // NESTED_GAP: inside outer, outside inner; outer's text keeps it.\n    function inner(item) { return item.total; }\n    return inner;\n}") return 12;
    if (outer(0).toString() !== "function inner(item) { return item.total; }") return 13;
    return 0;
}
