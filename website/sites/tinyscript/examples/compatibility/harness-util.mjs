// Shared test262 harness assembly, verdict classification, and timing helpers.
// Used by the per-engine Web Workers (worker.mjs) and Node verification scripts.

export const RUNS_DEFAULT = 10;

export function parseErrorHeader(text) {
  const raw = String(text || '').trim();
  const firstLine = raw.split(/\r?\n/)[0] || '';
  const match = firstLine.match(/^(?:uncaught exception:\s*)?([A-Za-z_$][A-Za-z0-9_$]*Error)\b(?::\s*(.*))?$/);
  if (match) return { name: match[1], message: match[2] || '' };
  return { name: '', message: firstLine };
}

export function assembleTest(test, harness, { includePrintShim = false } = {}) {
  const flags = test.fl || [];
  const isModule = flags.includes('module');
  const isRaw = flags.includes('raw');
  const isNoStrict = flags.includes('noStrict');
  const isAsync = flags.includes('async');

  const parts = [];
  if (!isModule && !isRaw && !isNoStrict) {
    parts.push('"use strict";');
  }
  if (!isRaw) {
    if (includePrintShim) {
      parts.push('function print(message) { console.log(message); }');
    }
    // Safe $262 host helper that never throws in engines without ArrayBuffer.transfer or globalThis.
    parts.push(
      'var $262 = (function () {' +
      '  var transfer = (typeof ArrayBuffer === "function" && ArrayBuffer.prototype && typeof ArrayBuffer.prototype.transfer === "function") ? ArrayBuffer.prototype.transfer : null;' +
      '  var obj = {' +
      '    detachArrayBuffer: function (buffer) {' +
      '      if (!transfer) throw new TypeError("ArrayBuffer.prototype.transfer unavailable");' +
      '      transfer.call(buffer);' +
      '      return null;' +
      '    },' +
      '    evalScript: function (code) { return (0, eval)(code); }' +
      '  };' +
      '  if (typeof globalThis !== "undefined") obj.global = globalThis;' +
      '  return obj;' +
      '})();'
    );
    if (harness['assert.js']) parts.push(harness['assert.js']);
    if (harness['sta.js']) parts.push(harness['sta.js']);
    if (isAsync && harness['doneprintHandle.js']) {
      parts.push(harness['doneprintHandle.js']);
      parts.push('if (typeof globalThis !== "undefined" && typeof $DONE === "function") globalThis.$DONE = $DONE;');
    }
    for (const inc of test.i || []) {
      if (harness[inc]) parts.push(harness[inc]);
    }
  }
  parts.push(test.src || '');
  return {
    code: `${parts.join('\n')}\n`,
    isModule,
    isRaw,
    isNoStrict,
    isAsync,
  };
}

export function classifyOutcome({ test, phase, errorName, errorMessage, refused, timedOut, stdout }) {
  if (timedOut) {
    return { verdict: 'timeout', detail: errorMessage || 'execution timed out' };
  }
  if (refused) {
    return { verdict: 'refused', detail: errorMessage || 'refused by engine profile' };
  }

  const negative = test.n || null;
  const flags = test.fl || [];
  const isAsync = flags.includes('async');
  const hadError = phase === 'compile' || phase === 'runtime';

  if (negative) {
    const negPhase = negative.phase || 'runtime';
    const negType = negative.type || 'Error';
    const expectsCompile = negPhase === 'parse' || negPhase === 'early' || negPhase === 'resolution';
    if (!hadError) {
      return { verdict: 'fail', detail: `expected ${negPhase} ${negType}, but completed without error` };
    }
    if (expectsCompile && phase !== 'compile') {
      return { verdict: 'fail', detail: `expected ${negPhase} ${negType}, got runtime ${errorName || 'error'}: ${errorMessage}` };
    }
    if (!expectsCompile && phase !== 'runtime') {
      return { verdict: 'fail', detail: `expected runtime ${negType}, got compile error: ${errorMessage}` };
    }
    // Check error constructor name when the engine reported one (and it's not a generic parse diagnostic).
    if (!expectsCompile && errorName && negType !== 'Error' && errorName !== negType) {
      return { verdict: 'fail', detail: `expected ${negType}, got ${errorName}: ${errorMessage}` };
    }
    return { verdict: 'pass', detail: `threw expected ${negPhase} ${negType}` };
  }

  if (hadError) {
    const label = errorName ? `${errorName}: ${errorMessage}` : (errorMessage || `${phase} error`);
    return { verdict: 'fail', detail: label.trim() };
  }

  if (isAsync) {
    const lines = stdout || [];
    const failure = lines.find((line) => String(line).startsWith('Test262:AsyncTestFailure'));
    if (failure) return { verdict: 'fail', detail: String(failure) };
    const complete = lines.some((line) => String(line).startsWith('Test262:AsyncTestComplete'));
    if (!complete) return { verdict: 'fail', detail: 'no Test262:AsyncTestComplete printed' };
  }

  return { verdict: 'pass', detail: '' };
}

export function summarizeTimes(samples) {
  if (!samples || samples.length === 0) return { median: null, min: null, max: null, samples: [] };
  const sorted = [...samples].sort((a, b) => a - b);
  const mid = Math.floor(sorted.length / 2);
  const median = sorted.length % 2 === 1 ? sorted[mid] : (sorted[mid - 1] + sorted[mid]) / 2;
  return {
    median,
    min: sorted[0],
    max: sorted[sorted.length - 1],
    samples,
  };
}
