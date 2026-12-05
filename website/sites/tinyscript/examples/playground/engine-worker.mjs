// The browser's own engine, in a worker: the page terminates it when a
// run passes its deadline, which it cannot do to code on its own thread.

import { inThisEngine } from './bench.mjs';

self.onmessage = ({ data: { source, runs } }) => {
  try {
    self.postMessage(inThisEngine(source, runs));
  } catch (error) {
    self.postMessage({ error: `${error.name}: ${error.message}` });
  }
};
