// A program that links the wider visitor (it names padEnd) but not padStart's body (tests/embedding/compiler.c,
// library_stub): padStart through a computed key reaches its stub, which runs the member in the library
// image's visitor with a compile cache and throws a TypeError without one.
const count = { valueOf() { return 2; } };

export function named(seed: number): number {
    return "a".padEnd(count as any, "y") === "ay" ? seed : 0;
}

export function bridged(seed: number): number {
    const key = "pad" + "Start";
    return ("a" as any)[key](count, "x") === "xa" ? seed : 0;
}

export function refused(seed: number): number {
    try {
        bridged(seed);
        return 0;
    } catch (error) {
        return error instanceof TypeError ? seed : 1;
    }
}
