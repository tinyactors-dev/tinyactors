import assert from 'node:assert/strict';

// Host-facing settlement checks: a rejection is not serialized as a result, a promise with no
// possible reply refuses promptly, and either outcome leaves the next export callable.
export function checkTimers(runtime) {
    assert.throws(() => runtime.call('rejected'), /uncaught exception: Error: payment declined after its deadline/);
    assert.equal(runtime.call('receipt'), 'order settled');
    assert.throws(() => runtime.call('pending'), /promise is still pending/);
    assert.equal(runtime.call('receipt'), 'order settled');
    // The host's ordinary no-file answer is null: even an immediate async reply must be queued
    // while NOTIFY finishes the native return, not dropped or mistaken for a synchronous effect.
    assert.equal(runtime.call('quoted'), null);
    assert.equal(runtime.timers.size, 0);
}
