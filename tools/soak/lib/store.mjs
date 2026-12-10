// Hibernation stores with live entry and byte accounting:
// - CountedStore: bounded in-memory Map (fast small-population profiles)
// - SQLiteStore: ephemeral node:sqlite WAL database with batched transactions
//   (high-population hibernated soak profiles, 500k+ actors)

import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';

export class CountedStore {
  constructor() {
    this.blobs = new Map();
    this.bytes = 0;
    this.saves = 0;
    this.loads = 0;
  }

  get entries() {
    return this.blobs.size;
  }

  save(session, blob) {
    const key = BigInt(session);
    const prev = this.blobs.get(key);
    if (prev) this.bytes -= prev.byteLength;
    const copy = new Uint8Array(blob);
    this.blobs.set(key, copy);
    this.bytes += copy.byteLength;
    this.saves++;
  }

  load(session) {
    const key = BigInt(session);
    const blob = this.blobs.get(key);
    if (!blob) throw new Error(`missing hibernated blob for session ${session}`);
    this.loads++;
    return blob;
  }

  delete(session) {
    if (session == null) return;
    const key = BigInt(session);
    const prev = this.blobs.get(key);
    if (prev) {
      this.bytes -= prev.byteLength;
      this.blobs.delete(key);
    }
  }

  close() {}
}

export class SQLiteStore {
  static async open() {
    const { DatabaseSync } = await import('node:sqlite');
    const dir = fs.mkdtempSync(path.join(os.tmpdir(), 'ta-soak-db-'));
    const file = path.join(dir, 'hibernated.db');
    const db = new DatabaseSync(file);
    return new SQLiteStore(db, dir, file);
  }

  constructor(db, dir, file) {
    this.db = db;
    this.dir = dir;
    this.file = file;
    db.exec('PRAGMA journal_mode = WAL');
    db.exec('PRAGMA synchronous = OFF');
    db.exec('CREATE TABLE IF NOT EXISTS blobs (session INTEGER PRIMARY KEY, blob BLOB NOT NULL)');
    this.insertNew = db.prepare('INSERT OR IGNORE INTO blobs (session, blob) VALUES (?, ?)');
    this.updateExisting = db.prepare('UPDATE blobs SET blob = ? WHERE session = ?');
    this.removeStmt = db.prepare('DELETE FROM blobs WHERE session = ?');
    this.selectStmt = db.prepare('SELECT blob FROM blobs WHERE session = ?');
    this.pending = new Map(); // session -> Uint8Array | null
    this.dbEntries = 0;
    this.saves = 0;
    this.loads = 0;
    this.closed = false;
  }

  get entries() {
    this.flush();
    return this.dbEntries;
  }

  get bytes() {
    this.flush();
    try {
      let total = fs.statSync(this.file).size;
      for (const suffix of ['-wal', '-shm']) {
        try { total += fs.statSync(this.file + suffix).size; } catch {}
      }
      return total;
    } catch {
      return 0;
    }
  }

  save(session, blob) {
    this.pending.set(BigInt(session), new Uint8Array(blob));
    this.saves++;
    if (this.pending.size >= 4096) this.flush();
  }

  load(session) {
    const key = BigInt(session);
    this.loads++;
    if (this.pending.has(key)) {
      const pending = this.pending.get(key);
      if (pending === null) throw new Error(`missing hibernated blob for session ${session}`);
      return pending;
    }
    const row = this.selectStmt.get(key);
    if (!row) throw new Error(`missing hibernated blob for session ${session}`);
    return row.blob;
  }

  delete(session) {
    if (session == null) return;
    this.pending.set(BigInt(session), null);
    if (this.pending.size >= 4096) this.flush();
  }

  flush() {
    if (this.closed || this.pending.size === 0) return;
    this.db.exec('BEGIN');
    try {
      for (const [session, blob] of this.pending) {
        if (blob === null) {
          const res = this.removeStmt.run(session);
          this.dbEntries -= Number(res.changes || 0);
        } else {
          const res = this.insertNew.run(session, blob);
          if (Number(res.changes || 0) > 0) this.dbEntries++;
          else this.updateExisting.run(blob, session);
        }
      }
      this.db.exec('COMMIT');
      this.pending.clear();
    } catch (error) {
      try { this.db.exec('ROLLBACK'); } catch {}
      throw error;
    }
  }

  close() {
    if (this.closed) return;
    this.flush();
    this.closed = true;
    try { this.db.close(); } catch {}
    try { fs.rmSync(this.dir, { recursive: true, force: true }); } catch {}
  }
}
