// A Durable Object that holds one tinyactors host: each order of the shop
// is an actor in it, found by its name. Orders past `resident` hibernate
// into the object's SQLite storage. After each request the host's
// snapshot and the blobs written since the last one are committed in one
// transaction, so the next instance of the object, after an eviction or
// a deploy, goes on where this one stopped. Timers run on the object's
// alarm.
import { Host, SimulatedClock, StaleError } from '@tinyactors/wasm/init';

const PART = 1 << 20; // a row of an object's SQLite holds at most 8 MB: the snapshot goes in parts of 1 MiB

export function shop(charts, { resident }) {
  return class Shop {
    constructor(ctx) {
      this.ctx = ctx;
      this.sql = ctx.storage.sql;
      this.pending = new Map(); // session -> blob, or null for a delete, until the commit
      this.queue = Promise.resolve();
      ctx.blockConcurrencyWhile(async () => this.open());
    }

    // The host from the last commit, or a new one.
    open() {
      this.sql.exec('CREATE TABLE IF NOT EXISTS blobs (session TEXT PRIMARY KEY, blob BLOB)');
      this.sql.exec('CREATE TABLE IF NOT EXISTS snapshot (part INTEGER PRIMARY KEY, bytes BLOB)');
      this.sql.exec('CREATE TABLE IF NOT EXISTS meta (key TEXT PRIMARY KEY, value)');
      // The host's clock moves while the object runs: serially() steps it
      // to the wall clock at each request and alarm.
      this.clock = new SimulatedClock();
      const options = { system: 'shop', datamodels: { ecmascript: {} }, clock: this.clock, store: this.store(), resident };
      const parts = this.sql.exec('SELECT bytes FROM snapshot ORDER BY part').toArray();
      if (parts.length === 0) {
        this.host = new Host(charts, options);
        this.wall = Date.now();
      } else {
        this.host = Host.restore(join(parts.map((row) => new Uint8Array(row.bytes))), charts, options);
        this.wall = this.sql.exec("SELECT value FROM meta WHERE key = 'wall'").one().value;
      }
    }

    // The host's store: writes wait in `pending` for the commit, so the
    // blobs and the snapshot that names them land together.
    store() {
      const { sql, pending } = this;
      return {
        save: (session, blob) => { pending.set(String(session), blob.slice()); },
        load: (session) => {
          const key = String(session);
          if (pending.has(key)) return pending.get(key);
          return new Uint8Array(sql.exec('SELECT blob FROM blobs WHERE session = ?', key).one().blob);
        },
        delete: (session) => { pending.set(String(session), null); },
      };
    }

    // POST /orders/<name>/<event> with JSON data sends the event, spawning
    // the order on its first event; GET /orders/<name> reads it.
    async fetch(request) {
      return this.serially(async () => {
        const [, , name, event] = new URL(request.url).pathname.split('/');
        let order;
        try {
          order = this.host.actor(name);
        } catch (error) {
          if (!(error instanceof StaleError)) throw error;
          if (request.method !== 'POST') return Response.json({ error: `no order ${name}` }, { status: 404 });
          order = this.host.spawn('order', { name });
        }
        if (event) {
          const body = await request.text();
          order.send(event, body === '' ? undefined : JSON.parse(body));
        }
        await this.host.idle();
        const state = await this.read(order);
        await this.commit();
        return Response.json({ order: name, ...state });
      });
    }

    async alarm() {
      await this.serially(async () => {
        await this.host.idle();
        await this.commit();
      });
    }

    // One request at a time, with the host's clock stepped to now.
    serially(work) {
      const run = this.queue.then(() => {
        const now = Date.now();
        this.clock.increment(Math.max(0, now - this.wall));
        this.wall = now;
        return work();
      });
      this.queue = run.catch(() => {});
      return run;
    }

    // The order's state and items; a hibernated order is woken to be read.
    async read(order) {
      try {
        return await this.inspect(order);
      } catch (error) {
        if (error.reason !== 'state') throw error;
        const store = this.store();
        this.host.wake(order, store.load(order.id));
        store.delete(order.id);
        await this.host.idle();
        return this.inspect(order);
      }
    }

    async inspect(order) {
      const { value } = await order.state();
      const { variables } = await order.context();
      return { state: value, items: variables.items };
    }

    // The blobs since the last commit, the snapshot and the wall clock in
    // one transaction, then the alarm at the host's next deadline.
    async commit() {
      const snapshot = this.host.snapshot();
      const deadline = this.host.nextDeadline;
      this.ctx.storage.transactionSync(() => {
        for (const [session, blob] of this.pending) {
          if (blob === null) this.sql.exec('DELETE FROM blobs WHERE session = ?', session);
          else this.sql.exec('INSERT OR REPLACE INTO blobs VALUES (?, ?)', session, blob);
        }
        this.sql.exec('DELETE FROM snapshot');
        for (let part = 0; part * PART < snapshot.length; part++) {
          this.sql.exec('INSERT INTO snapshot VALUES (?, ?)', part, snapshot.subarray(part * PART, (part + 1) * PART));
        }
        this.sql.exec("INSERT OR REPLACE INTO meta VALUES ('wall', ?)", this.wall);
      });
      this.pending.clear();
      if (deadline === undefined) await this.ctx.storage.deleteAlarm();
      else await this.ctx.storage.setAlarm(this.wall + deadline);
    }
  };
}

function join(parts) {
  const bytes = new Uint8Array(parts.reduce((sum, part) => sum + part.length, 0));
  let at = 0;
  for (const part of parts) {
    bytes.set(part, at);
    at += part.length;
  }
  return bytes;
}
