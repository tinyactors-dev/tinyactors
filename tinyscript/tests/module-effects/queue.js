const pending = new Map();
export function enqueue(value) { pending.set(pending.size, value); }
export function first() { return pending.get(0); }
export function length() { return pending.size; }
console.log('queue ready');
