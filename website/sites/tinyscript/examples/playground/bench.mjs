// A workload is a module that exports main() (tinyscript's bench/*.js).
// What every engine here needs of it: the program as a script, its main()
// run a number of times and timed, and the median of the times. No
// imports, so a Web Worker loads it too (a worker has no import map).

// The workload as a classic script: its exports become plain declarations.
export function script(source) {
  return source.replace(/^export\s+/gm, '');
}

export function median(times) {
  const sorted = [...times].sort((a, b) => a - b);
  const middle = sorted.length >> 1;
  return sorted.length % 2 ? sorted[middle] : (sorted[middle - 1] + sorted[middle]) / 2;
}

// main() in the engine that runs this module (V8 in Node.js, the browser's
// own engine in a page's worker): `runs` calls, each timed.
export async function inThisEngine(source, runs) {
  const main = new Function(`${script(source)}\nreturn main;`)();
  const times = [];
  let result;
  for (let run = 0; run < runs; run++) {
    const start = performance.now();
    result = await main();
    times.push(performance.now() - start);
  }
  return { result, times };
}
