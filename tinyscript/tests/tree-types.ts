// TypeScript's types are erased by the tree lowering: annotations of parameters, results and
// variables, and types and interfaces declared in a function.

function id(value: number): number { return value }
function longer(a: string, b: string): string { return a.length >= b.length ? a : b }

export function main(): number {
    let failures = 0
    if (id(3) !== 3) failures += 1
    if (longer("ab", "c") !== "ab") failures += 1
    type Point = { x: number, y: number }
    interface Named { name: string }
    let count: number = 2
    const label: string = "z"
    if (count + label.length !== 3) failures += 1
    return failures
}
