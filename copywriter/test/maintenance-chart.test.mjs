import { test } from 'node:test';
import assert from 'node:assert/strict';
import { compileCharts, Host, init } from '@tinyactors/wasm/init';
import { charts } from '../src/core/charts.mjs';

const operations = {
  refresh: { processors: ['catalog'], replies: ['catalog.refreshed'], failures: ['catalog.error'] },
  clear: { processors: ['store', 'review'], replies: ['store.cleared', 'review.reset'], failures: ['store.error', 'review.error'] },
};

test('maintenance only advances on its own reply and can retry every failed step', async () => {
  await init();
  const compiled = compileCharts([{ name: 'maintenance.scxml', text: charts['maintenance.scxml'] }], { warningsAsErrors: true });
  try {
    // Exhaust the outcomes of both operations and insert competing requests
    // and stale replies at every boundary. A failed case names its inputs.
    for (const [operation, route] of Object.entries(operations)) {
      for (let failAt = -1; failAt < route.processors.length; failAt++) {
        for (const interference of [false, true]) {
          const context = { operation, failAt, interference };
          const effects = [];
          const reports = [];
          const capture = (processor) => ({ receive(send) { effects.push({ processor, event: send.event, data: send.data }); } });
          const host = new Host(compiled, {
            system: 'copywriter-test',
            datamodel: 'quickjs',
            ioProcessors: {
              catalog: capture('catalog'), store: capture('store'), review: capture('review'),
              ui: { receive(send) { reports.push(send.data); } },
            },
          });
          try {
            const actor = host.spawn('maintenance');
            const event = (name, id, more = {}) => actor.send(name, { id, ...more });
            const url = 'https://example.com/review';
            const other = operation === 'clear' ? 'refresh' : 'clear';
            event(operation, 'first', { url });
            for (const [step, processor] of route.processors.entries()) {
              await host.idle();
              assert.equal(effects.length, step + 1, context);
              assert.equal(effects[step].processor, processor, context);
              assert.equal(effects[step].data.id, 'first', context);
              if (processor === 'catalog') assert.equal(effects[step].data.url, url, context);
              if (interference) {
                event(other, 'competing', { url });
                event(operation, 'duplicate', { url });
                event(route.replies[step], 'stale');
                event(route.failures[step], 'stale', { message: 'stale error' });
                await host.idle();
                assert.equal(effects.length, step + 1, context);
                assert.deepEqual(reports.map(({ state }) => state), ['busy'], context);
              }
              if (step === failAt) {
                event(route.failures[step], 'first', { message: 'stand-in refused' });
                break;
              }
              event(route.replies[step], 'first');
            }
            await host.idle();
            const final = failAt < 0 ? 'done' : 'failed';
            assert.deepEqual(reports.map(({ id, state }) => [id, state]), [['first', 'busy'], ['first', final]], context);
            if (failAt >= 0) assert.equal(reports.at(-1).message, 'stand-in refused', context);
            assert.equal(effects.length, failAt < 0 ? route.processors.length : failAt + 1, context);

            event('refresh', 'retry', { url });
            event('catalog.refreshed', 'first');
            await host.idle();
            assert.deepEqual(reports.at(-1), { id: 'retry', operation: 'refresh', state: 'busy' }, context);
            event('catalog.refreshed', 'retry');
            await host.idle();
            assert.deepEqual(reports.at(-1), { id: 'retry', operation: 'refresh', state: 'done' }, context);
          } finally {
            host.close();
          }
        }
      }
    }
  } finally {
    compiled.close();
  }
});
