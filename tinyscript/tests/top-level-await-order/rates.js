// A dependency whose top level awaits: the jobs it queues run before its importers (16.2.1.5.3.4).
export const rate = await Promise.resolve(2);
Promise.resolve().then(() => console.log("rates job"));
console.log("rates loaded");
