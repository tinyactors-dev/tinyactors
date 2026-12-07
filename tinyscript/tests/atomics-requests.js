// The embedding suite's fixture for Atomics' host requests: each answer as a number, so the host
// reads it as the call's result.
const answers = ["ok", "not-equal", "timed-out", "async"];
const words = new Int32Array(new SharedArrayBuffer(8));
words[1] = 3;

export function wait() {
  try {
    return answers.indexOf(Atomics.wait(words, 1, 3, 50));
  } catch (error) {
    return error instanceof TypeError ? 10 : 11;
  }
}

export function notify() {
  return Atomics.notify(words, 1, 2);
}

export function waitAsync() {
  const waited = Atomics.waitAsync(words, 1, 3);
  globalThis.answer = -1;
  if (waited.async) waited.value.then(value => { globalThis.answer = answers.indexOf(value); });
  else globalThis.answer = 20 + answers.indexOf(waited.value);
  return waited.async ? 1 : 0;
}

export function answer() {
  return globalThis.answer;
}

// Adds 1 to the first word of the block under holder.b, times times, atomically; the word it reads after.
export function count(holder, times) {
  const view = new Int32Array(holder.b);
  for (let i = 0; i < times; ++i) Atomics.add(view, 0, 1);
  return Atomics.load(view, 0);
}
