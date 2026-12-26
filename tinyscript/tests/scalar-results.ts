let calls = 0;
function numberResult(value: any): number { calls++; return value; }
function booleanResult(value: any): boolean { return value; }
function stringResult(value: any): string { return value; }
function overridden(): number { try { return "not returned"; } finally { calls++; return 9; } }
function kept(value: any): number { try { return value; } finally { calls++; } }
function argumentResult(): number { return arguments[0]; }
function inferred(value) { return value; }
function getterResult(value: any): number { return value.amount; }
export function main() {
    const indirect: any = numberResult;
    const arrow = (value: any): string => value;
    const block = function(value: any): boolean { return value; };
    function closure(value: any): number { return value; }
    if (numberResult(4) !== 4 || indirect(5) !== 5 || calls !== 2) return 1;
    if (booleanResult(false) !== false || booleanResult(true) !== true) return 2;
    if (stringResult("order") !== "order" || arrow("payment") !== "payment" || block(false) !== false) return 3;
    if (closure(8) !== 8 || overridden() !== 9 || kept(6) !== 6 || calls !== 4) return 4;
    if (argumentResult(12) !== 12) return 5;
    if (inferred("unchanged") !== "unchanged" || inferred(undefined) !== undefined) return 6;
    if (!Number.isNaN(numberResult(NaN)) || numberResult(Infinity) !== Infinity || !Object.is(numberResult(-0), -0)) return 7;
    let reads = 0;
    if (getterResult({get amount() { reads++; return 10; }}) !== 10 || reads !== 1) return 8;
    return 0;
}
