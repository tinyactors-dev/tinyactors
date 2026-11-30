// Where the reviews live: IndexedDB (the `copywriter` database) in the
// panel's origin, or memory in tests. Both have the same methods, each
// returning a promise. Nothing here ever holds the Gemini key.
//
//   annotations(page?)            every annotation record, or one page's
//   putAnnotation(record)         by (record.page, record.id)
//   deleteAnnotation(page, id)
//   conversations(page) → [record]  the page chat's conversations, {page, id, messages, updatedAt}
//   putConversation(record)         by (record.page, record.id)
//   settings() → object             {model, thinking, voice?, audienceIDs}
//   putSettings(settings)
//   audiences() → [audience]        who reads: {id, name, description, knows?, wants?, tasks?, objections?, source?}
//   putAudience(audience)           by audience.id
//   deleteAudience(id)
//   readings(page?) → [record]     every page's, or one page's, last reading per audience (charts/reading.scxml's record)
//   putReading(record)              by (record.page, record.audienceID)
//   pages() → [record]              every page's audiences (charts/audiences.scxml's record: {url, audienceIDs, suggestion, state, from})
//   putPage(record)                 by record.url
//   plans() → [record]              every page's revision plan (charts/plan.scxml's record: {page, state, items, newPages, ...})
//   putPlan(record)                 by record.page
//   deleteReading(page, audienceID)
//   sites() → [record]              every site reading's record (charts/site.scxml's: {name, origin, state, jobs, ...})
//   putSite(record)                 by record.origin: the last one per site
//   checks() → [record]             every page's last criteria check ({page, at, results})
//   putCheck(record)                by record.page
//   clearReview()                   clears saved work, including pending audience suggestions
//
// Version 2 of the database replaced a page's one chat with conversations
// (the old chat is the conversation `c0`) and the personas with the voice
// (an edited default persona's instructions are the voice) and audiences.
// Version 3 added the readings, version 4 the pages: each page's own set
// of audiences. The settings' audienceIDs stay as the last set used, the
// set of every page that has none of its own (no page gets one by the
// upgrade, so each can still be suggested). Version 5 added the plans,
// version 6 the site readings and the criteria checks.

const copy = (value) => (value === undefined ? undefined : structuredClone(value));
const REVIEW_STORES = ['annotations', 'conversations', 'readings', 'plans', 'sites', 'checks'];
const GENERATION = 'review-generation';
const clearedPage = (page) => ({
  ...page, suggestion: page.audienceIDs == null ? { state: 'none' } : null,
  state: page.audienceIDs == null ? 'unset' : 'set',
});

/** A store in memory, for tests. `dump()` is every record as JSON text. */
export function createMemoryStore() {
  const annotations = new Map();
  const conversations = new Map();
  const audiences = new Map();
  const readings = new Map();
  const pages = new Map();
  const plans = new Map();
  const sites = new Map();
  const checks = new Map();
  const review = [annotations, conversations, readings, plans, sites, checks];
  let settings = {};
  const key = (page, id) => `${page}\n${id}`;
  return {
    async clearReview() {
      for (const entries of review) entries.clear();
      for (const [url, page] of pages) if (page.suggestion) pages.set(url, clearedPage(page));
    },
    async annotations(page) {
      return [...annotations.values()].filter((r) => page === undefined || r.page === page).map(copy);
    },
    async putAnnotation(record) { annotations.set(key(record.page, record.id), copy(record)); },
    async deleteAnnotation(page, id) { annotations.delete(key(page, id)); },
    async conversations(page) { return [...conversations.values()].filter((c) => c.page === page).map(copy); },
    async putConversation(record) { conversations.set(key(record.page, record.id), copy(record)); },
    async settings() { return copy(settings); },
    async putSettings(value) { settings = copy(value); },
    async audiences() { return [...audiences.values()].map(copy); },
    async putAudience(audience) { audiences.set(audience.id, copy(audience)); },
    async deleteAudience(id) { audiences.delete(id); },
    async readings(page) { return [...readings.values()].filter((r) => page === undefined || r.page === page).map(copy); },
    async putReading(record) { readings.set(key(record.page, record.audienceID), copy(record)); },
    async pages() { return [...pages.values()].map(copy); },
    async putPage(record) { pages.set(record.url, copy(record)); },
    async plans() { return [...plans.values()].map(copy); },
    async putPlan(record) { plans.set(record.page, copy(record)); },
    async deleteReading(page, audienceID) { readings.delete(key(page, audienceID)); },
    async sites() { return [...sites.values()].map(copy); },
    async putSite(record) { sites.set(record.origin, copy(record)); },
    async checks() { return [...checks.values()].map(copy); },
    async putCheck(record) { checks.set(record.page, copy(record)); },
    dump() {
      return JSON.stringify({
        annotations: [...annotations.values()], conversations: [...conversations.values()], settings, audiences: [...audiences.values()],
        readings: [...readings.values()], pages: [...pages.values()], plans: [...plans.values()],
        sites: [...sites.values()], checks: [...checks.values()],
      });
    },
  };
}

const request = (r) => new Promise((resolve, reject) => {
  r.onsuccess = () => resolve(r.result);
  r.onerror = () => reject(r.error);
});

/** The IndexedDB store: the `copywriter` database of `indexedDB`. */
export function createIndexedDBStore({ indexedDB = globalThis.indexedDB, name = 'copywriter' } = {}) {
  const opening = new Promise((resolve, reject) => {
    const open = indexedDB.open(name, 6);
    open.onupgradeneeded = (event) => {
      const db = open.result;
      const tx = open.transaction;
      if (event.oldVersion < 1) {
        const annotations = db.createObjectStore('annotations', { keyPath: ['page', 'id'] });
        annotations.createIndex('page', 'page');
        db.createObjectStore('settings', { keyPath: 'key' });
      }
      if (event.oldVersion < 3) {
        const readings = db.createObjectStore('readings', { keyPath: ['page', 'audienceID'] });
        readings.createIndex('page', 'page');
      }
      if (event.oldVersion < 4) db.createObjectStore('pages', { keyPath: 'url' });
      if (event.oldVersion < 5) db.createObjectStore('plans', { keyPath: 'page' });
      if (event.oldVersion < 6) {
        db.createObjectStore('sites', { keyPath: 'origin' });
        db.createObjectStore('checks', { keyPath: 'page' });
      }
      if (event.oldVersion >= 2) return;
      const conversations = db.createObjectStore('conversations', { keyPath: ['page', 'id'] });
      conversations.createIndex('page', 'page');
      db.createObjectStore('audiences', { keyPath: 'id' });
      if (event.oldVersion === 1) {
        // a page's one chat is its first conversation; an edited default persona is the voice
        tx.objectStore('chats').openCursor().onsuccess = (e) => {
          const cursor = e.target.result;
          if (!cursor) { db.deleteObjectStore('chats'); return; }
          const { page, messages } = cursor.value;
          if (messages?.length) conversations.put({ page, id: 'c0', messages, updatedAt: messages.at(-1)?.at || '' });
          cursor.continue();
        };
        const settings = tx.objectStore('settings');
        tx.objectStore('personas').get('tinyactors-voice').onsuccess = (e) => {
          const voice = e.target.result?.instructions;
          settings.get('settings').onsuccess = (g) => {
            const value = g.target.result?.value || {};
            delete value.personaID;
            if (voice) value.voice = voice;
            settings.put({ key: 'settings', value });
            db.deleteObjectStore('personas');
          };
        };
      }
    };
    open.onsuccess = () => resolve(open.result);
    open.onerror = () => reject(open.error);
  });
  // One request in a transaction of its own, which commits when it ends.
  async function transaction(names, mode, fn) {
    const db = await opening;
    const tx = db.transaction(names, mode);
    const done = new Promise((resolve, reject) => {
      tx.oncomplete = resolve;
      tx.onerror = () => reject(tx.error);
      tx.onabort = () => reject(tx.error || new Error('IndexedDB aborted the transaction'));
    });
    const [result] = await Promise.all([fn(tx), done]);
    return result;
  }
  const run = (name, mode, fn) => transaction(name, mode, (tx) => request(fn(tx.objectStore(name))));
  // A widget left open in another tab cannot put erased work back. Check
  // the generation in the same transaction as every review write.
  let generation = run('settings', 'readonly', (s) => s.get(GENERATION)).then((r) => r?.value ?? 0);
  generation.catch(() => {}); // the database error is reported when it is used
  const writeReview = async (name, fn) => {
    const expected = await generation;
    return transaction([name, 'settings'], 'readwrite', async (tx) => {
      const saved = await request(tx.objectStore('settings').get(GENERATION));
      if ((saved?.value ?? 0) !== expected) throw new Error('Review work was cleared in another tab. Reopen Copywriter before editing.');
      return request(fn(tx.objectStore(name)));
    });
  };
  return {
    async clearReview() {
      const next = await transaction([...REVIEW_STORES, 'pages', 'settings'], 'readwrite', async (tx) => {
        const settings = tx.objectStore('settings');
        const value = ((await request(settings.get(GENERATION)))?.value ?? 0) + 1;
        const pages = tx.objectStore('pages');
        const stored = await request(pages.getAll());
        await Promise.all([
          ...REVIEW_STORES.map((name) => request(tx.objectStore(name).clear())),
          ...stored.filter((page) => page.suggestion).map((page) => request(pages.put(clearedPage(page)))),
          request(settings.put({ key: GENERATION, value })),
        ]);
        return value;
      });
      generation = Promise.resolve(next);
    },
    annotations(page) {
      return run('annotations', 'readonly', (s) => (page === undefined ? s.getAll() : s.index('page').getAll(page)));
    },
    putAnnotation(record) { return writeReview('annotations', (s) => s.put(record)); },
    deleteAnnotation(page, id) { return writeReview('annotations', (s) => s.delete([page, id])); },
    conversations(page) { return run('conversations', 'readonly', (s) => s.index('page').getAll(page)); },
    putConversation(record) { return writeReview('conversations', (s) => s.put(record)); },
    async settings() { return (await run('settings', 'readonly', (s) => s.get('settings')))?.value || {}; },
    putSettings(value) { return run('settings', 'readwrite', (s) => s.put({ key: 'settings', value })); },
    audiences() { return run('audiences', 'readonly', (s) => s.getAll()); },
    putAudience(audience) { return run('audiences', 'readwrite', (s) => s.put(audience)); },
    deleteAudience(id) { return run('audiences', 'readwrite', (s) => s.delete(id)); },
    readings(page) { return run('readings', 'readonly', (s) => (page === undefined ? s.getAll() : s.index('page').getAll(page))); },
    putReading(record) { return writeReview('readings', (s) => s.put(record)); },
    pages() { return run('pages', 'readonly', (s) => s.getAll()); },
    putPage(record) { return writeReview('pages', (s) => s.put(record)); },
    plans() { return run('plans', 'readonly', (s) => s.getAll()); },
    putPlan(record) { return writeReview('plans', (s) => s.put(record)); },
    deleteReading(page, audienceID) { return writeReview('readings', (s) => s.delete([page, audienceID])); },
    sites() { return run('sites', 'readonly', (s) => s.getAll()); },
    putSite(record) { return writeReview('sites', (s) => s.put(record)); },
    checks() { return run('checks', 'readonly', (s) => s.getAll()); },
    putCheck(record) { return writeReview('checks', (s) => s.put(record)); },
    async close() { (await opening).close(); },
  };
}
