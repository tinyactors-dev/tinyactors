// A module whose top level awaits: its compiled async body resumes on the engine, and the order
// book is loaded and its connection disposed of before main reads it.
const book = [];
let log = '';
const loader = { async load(id) { await null; return { id, total: id * 25 }; } };
await using connection = { async [Symbol.asyncDispose]() { log += 'closed;'; } };
for (const id of [3, 1, 2]) book.push(await loader.load(id));
log += 'loaded;';

export function main() {
    return { log, totals: book.map((order) => order.total), count: book.length };
}
