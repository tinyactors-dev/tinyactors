// Numbers and booleans in typed lanes: the engine compiles the loop, no intrinsic runs.
function collatz(start: number): number {
    let steps = 0;
    for (let n = start; n !== 1; steps++) n = n % 2 === 0 ? n / 2 : 3 * n + 1;
    return steps;
}

export function main(): number {
    let longest = 0;
    for (let i = 1; i < 2000; i++) longest = Math.max(longest, collatz(i));
    return longest + (Math.imul(7, 6) | 0) / 100;
}
