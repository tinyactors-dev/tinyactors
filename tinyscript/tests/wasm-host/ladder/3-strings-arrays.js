// Strings and arrays: building, slicing, joining, sorting, and console output.
export function main() {
    const words = "the quick brown fox jumps over the lazy dog".split(" ");
    const counts = {};
    for (const word of words) counts[word] = (counts[word] ?? 0) + 1;
    const sorted = [...new Set(words)].sort();
    console.log(sorted.join("|"));
    console.log(words.map((w) => w.toUpperCase()).slice(2, 5).join("-"));
    const padded = sorted.map((w) => w.padStart(6, ".")).join(",");
    return { first: sorted[0], last: sorted.at(-1), the: counts.the, padded, length: padded.length };
}
