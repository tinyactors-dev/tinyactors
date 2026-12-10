// Bounded in-memory hibernation store with exact live byte accounting.

export class CountedStore {
  constructor() {
    this.blobs = new Map();
    this.bytes = 0;
    this.saves = 0;
    this.loads = 0;
  }

  save(session, blob) {
    const prev = this.blobs.get(session);
    if (prev) this.bytes -= prev.byteLength;
    const copy = new Uint8Array(blob);
    this.blobs.set(session, copy);
    this.bytes += copy.byteLength;
    this.saves++;
  }

  load(session) {
    const blob = this.blobs.get(session);
    if (!blob) throw new Error(`missing hibernated blob for session ${session}`);
    this.loads++;
    return blob;
  }

  delete(session) {
    const prev = this.blobs.get(session);
    if (prev) {
      this.bytes -= prev.byteLength;
      this.blobs.delete(session);
    }
  }
}
