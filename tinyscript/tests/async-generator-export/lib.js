export default async function* (n) { for (let i = 0; i < n; i++) yield i; }
export async function* named(...xs) { yield* xs; return "done"; }
