// Run in a separate Node with --stack-size=256: a native stack trap is not a guest
// exception and cannot promise guest cleanup or reuse of the interrupted runtime.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { Runtime } from './host.mjs';

const [runtimePath, imagePath, mode] = process.argv.slice(2);
const runtime = await Runtime.load(readFileSync(mode === '--merged' ? imagePath : runtimePath));
let output = '';
runtime.onOutput = text => { output += text; };
if (mode === '--merged') await runtime.openMerged();
else await runtime.open(readFileSync(imagePath));

assert.deepEqual(runtime.call('main'), [64, 33, '48,48,48', true, 1, 16, 100007],
    'moderate calls, callbacks, guest recovery and deep proper tails must work with a small engine stack');
assert.equal(output, '');
assert.throws(() => runtime.call('overflow'), error =>
    (error instanceof RangeError || error instanceof WebAssembly.RuntimeError) &&
    /(?:call stack|stack (?:overflow|exhausted))/i.test(error.message),
    'deep non-tail recursion must escape as an engine stack trap, not a catchable guest RangeError');
assert.equal(output, '', 'an engine trap must bypass guest catch and finally');
console.log('ok constrained engine stack');
