export let count = 0, current;
export const bus = 'updates';
export function bump() { return ++count; }
export function put(value) { current = value; }
