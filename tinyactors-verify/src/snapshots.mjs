// The observed service is the outbound caller. Only the attested peer polls and replies.
// No snapshot is kept after the waiting browsers have received it.
import { randomUUID } from 'node:crypto';

export class Snapshots {
  pending = new Map();
  constructor({ timeout = 9000, idle = 10000 } = {}) {
    this.timeout = timeout;
    this.idle = idle;
  }

  request(actor) {
    for (const item of this.pending.values()) if (item.actor === actor) return item.promise;
    if (this.pending.size >= 32) throw new Error('Snapshot queue busy');
    const id = randomUUID();
    const { promise, resolve } = Promise.withResolvers();
    const timer = setTimeout(() => this.finish(id, { error: 'No current reading from the service' }), this.timeout);
    this.pending.set(id, { actor, promise, resolve, timer });
    this.wake?.();
    return promise;
  }

  finish(id, data) {
    const item = this.pending.get(id);
    if (!item) return;
    clearTimeout(item.timer);
    this.pending.delete(id);
    item.resolve(data);
  }

  async poll() {
    this.wake?.();
    if (![...this.pending.values()].some(i => !i.sent)) {
      await new Promise(resolve => {
        const timer = setTimeout(() => this.wake?.(), this.idle);
        this.wake = () => { clearTimeout(timer); this.wake = undefined; resolve(); };
      });
    }
    const requests = [];
    for (const [id,item] of this.pending) {
      if (item.sent) continue;
      item.sent = true;
      requests.push({ id, actor: item.actor });
      if (requests.length === 8) break;
    }
    return { requests };
  }

  receive({ id, actor, variables, configuration, error }) {
    const item = this.pending.get(id);
    if (!item || item.actor !== actor || !item.sent) return { accepted: false };
    const valid = !error && variables && typeof variables === 'object' && !Array.isArray(variables);
    this.finish(id, valid ? { actor, variables, configuration, at: Date.now() } : { error: 'No shareable snapshot for this actor' });
    return { accepted: true };
  }

  close() {
    for (const id of this.pending.keys()) this.finish(id, { error: 'Watch closed' });
    this.wake?.();
  }
}
