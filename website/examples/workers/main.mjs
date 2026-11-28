// shop.mjs in Node.js, without workerd: a stand-in for the object's ctx
// over node:sqlite, the requests a client would make, an eviction (a new
// instance of the object over the same database) and the alarm 15
// minutes later.
import { readFileSync } from 'node:fs';
import { init, compileCharts } from '@tinyactors/wasm/init';
import { shop } from './shop.mjs';

process.removeAllListeners('warning'); // node:sqlite says it is experimental
const { DatabaseSync } = await import('node:sqlite');

await init();
const compiled = compileCharts([{ name: 'order.scxml', text: readFileSync(new URL('order.scxml', import.meta.url), 'utf8') }]);
const Shop = shop(compiled.image, { resident: 1 }); // one order in memory, the rest in SQLite
compiled.close();

// The stand-in's wall clock, which the alarm moves on.
const wall = Date.now;
let skew = 0;
Date.now = () => wall() + skew;

const db = new DatabaseSync(':memory:');
let alarm = null;
const ctx = {
  storage: {
    sql: {
      exec(query, ...bindings) {
        const statement = db.prepare(query);
        const rows = statement.columns().length > 0 ? statement.all(...bindings) : (statement.run(...bindings), []);
        return { toArray: () => rows, one: () => rows[0] };
      },
    },
    transactionSync(work) {
      db.exec('BEGIN');
      try { work(); db.exec('COMMIT'); } catch (error) { db.exec('ROLLBACK'); throw error; }
    },
    async setAlarm(at) { alarm = at; },
    async deleteAlarm() { alarm = null; },
  },
  blockConcurrencyWhile: (work) => work(),
};

async function request(object, method, path, data) {
  const body = data === undefined ? undefined : JSON.stringify(data);
  const response = await object.fetch(new Request(`https://shop.example${path}`, { method, body }));
  console.log(method, path, JSON.stringify(await response.json()));
}

let object = new Shop(ctx);
await request(object, 'POST', '/orders/order-1/add', 'book');
await request(object, 'POST', '/orders/order-1/add', 'pen');
await request(object, 'POST', '/orders/order-1/checkout');
await request(object, 'POST', '/orders/order-2/add', 'lamp');
const blobs = db.prepare('SELECT session FROM blobs').all().map((row) => row.session);
console.log('hibernated in SQLite:', blobs.join(', '));
console.log('alarm in', Math.round((alarm - Date.now()) / 1000), 's');

object = new Shop(ctx); // evicted: a new instance reads the snapshot back
console.log('-- a new instance of the object');
await request(object, 'GET', '/orders/order-1');

skew += 15 * 60_000;
await object.alarm();
console.log('-- the alarm, 15 minutes later');
await request(object, 'GET', '/orders/order-1');
await request(object, 'GET', '/orders/order-2');
