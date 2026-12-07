const FUEL_BUDGET = 100_000_000;
const STATUS_YIELD = 5;
const STATUS_EFFECT = 6;
const STATUS_DONE = 7;

const encoder = new TextEncoder();
const decoder = new TextDecoder();

function encodeUint(major, value, out) {
  const prefix = major << 5;
  if (value < 24) out.push(prefix | value);
  else if (value < 0x100) out.push(prefix | 24, value);
  else if (value < 0x10000) out.push(prefix | 25, (value >> 8) & 0xff, value & 0xff);
  else out.push(prefix | 26, (value >>> 24) & 0xff, (value >>> 16) & 0xff, (value >>> 8) & 0xff, value & 0xff);
}

function encodeCBORValue(value, out) {
  if (value === null || value === undefined) { out.push(0xf6); return; }
  if (typeof value === "boolean") { out.push(value ? 0xf5 : 0xf4); return; }
  if (typeof value === "number") {
    if (Number.isInteger(value) && value >= 0) { encodeUint(0, value, out); return; }
    if (Number.isInteger(value) && value < 0) { encodeUint(1, -1 - value, out); return; }
    out.push(0xfb);
    const buf = new ArrayBuffer(8);
    new DataView(buf).setFloat64(0, value, false);
    for (const byte of new Uint8Array(buf)) out.push(byte);
    return;
  }
  if (typeof value === "string") {
    const bytes = encoder.encode(value);
    encodeUint(3, bytes.length, out);
    for (const byte of bytes) out.push(byte);
    return;
  }
  if (Array.isArray(value)) {
    encodeUint(4, value.length, out);
    for (const item of value) encodeCBORValue(item, out);
    return;
  }
  const entries = Object.entries(value).filter(([, val]) => val !== undefined);
  encodeUint(5, entries.length, out);
  for (const [key, val] of entries) {
    encodeCBORValue(key, out);
    encodeCBORValue(val, out);
  }
}

function encodeCBOR(value) {
  const out = [];
  encodeCBORValue(value, out);
  return new Uint8Array(out);
}

function decodeCBOR(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  let pos = 0;

  function readUint(info) {
    if (info < 24) return info;
    if (info === 24) return bytes[pos++];
    if (info === 25) { const v = view.getUint16(pos, false); pos += 2; return v; }
    if (info === 26) { const v = view.getUint32(pos, false); pos += 4; return v; }
    if (info === 27) {
      const hi = view.getUint32(pos, false);
      const lo = view.getUint32(pos + 4, false);
      pos += 8;
      return hi * 4294967296 + lo;
    }
    throw new Error(`unsupported CBOR additional info ${info}`);
  }

  function read() {
    const initial = bytes[pos++];
    const major = initial >> 5;
    const info = initial & 0x1f;
    if (major === 0) return readUint(info);
    if (major === 1) return -1 - readUint(info);
    if (major === 2) {
      const len = readUint(info);
      const slice = bytes.subarray(pos, pos + len);
      pos += len;
      return slice;
    }
    if (major === 3) {
      const len = readUint(info);
      const text = decoder.decode(bytes.subarray(pos, pos + len));
      pos += len;
      return text;
    }
    if (major === 4) {
      const len = readUint(info);
      const arr = [];
      for (let i = 0; i < len; i++) arr.push(read());
      return arr;
    }
    if (major === 5) {
      const len = readUint(info);
      const obj = {};
      for (let i = 0; i < len; i++) {
        const key = read();
        obj[key] = read();
      }
      return obj;
    }
    if (major === 6) { readUint(info); return read(); }
    if (major === 7) {
      if (info === 20) return false;
      if (info === 21) return true;
      if (info === 22 || info === 23) return null;
      if (info === 26) { const v = view.getFloat32(pos, false); pos += 4; return v; }
      if (info === 27) { const v = view.getFloat64(pos, false); pos += 8; return v; }
      return null;
    }
    return null;
  }

  return read();
}

function formatBytes(n) {
  if (n >= 1024) return `${(n / 1024).toFixed(1)} KB`;
  return `${n} B`;
}

function formatMoves(moves) {
  if (!moves || moves.length === 0) return "No moves yet — click any white piece or try Mate in 1.";
  const pairs = [];
  for (let i = 0; i < moves.length; i += 2) {
    const num = (i >> 1) + 1;
    pairs.push(`${num}. ${moves[i]}${moves[i + 1] ? ` ${moves[i + 1]}` : ""}`);
  }
  return pairs.join("  ");
}

function statusHeadline(frame) {
  if (frame.state === "checkmate") {
    return frame.winner === "w" ? "Checkmate — White wins" : "Checkmate — Black wins";
  }
  if (frame.state === "stalemate") return "Stalemate — Draw";
  const side = frame.turn === "w" ? "White to move" : "Black to move";
  return frame.inCheck ? `${side} (in check)` : side;
}

class ChessSandbox {
  constructor() {
    this.api = null;
    this.pendingID = 0;
    this.imageBytes = 0;
    this.bootMS = 0;
  }

  readOutput() {
    const ptr = this.api.tinyscript_output_data();
    const len = this.api.tinyscript_output_length();
    const kind = this.api.tinyscript_output_kind();
    return { kind, bytes: new Uint8Array(this.api.memory.buffer, ptr, len).slice() };
  }

  async init() {
    const t0 = performance.now();
    const [wasmResp, imageResp] = await Promise.all([
      fetch("/examples/playground/tinyscript.wasm"),
      fetch("/examples/chess/chess.tsb"),
    ]);
    if (!wasmResp.ok) throw new Error(`Failed to fetch tinyscript.wasm (${wasmResp.status})`);
    if (!imageResp.ok) throw new Error(`Failed to fetch chess.tsb (${imageResp.status})`);
    const [wasmBytes, imageBuf] = await Promise.all([wasmResp.arrayBuffer(), imageResp.arrayBuffer()]);
    const image = new Uint8Array(imageBuf);
    this.imageBytes = image.length;

    const { instance } = await WebAssembly.instantiate(wasmBytes, {});
    this.api = instance.exports;

    const ptr = this.api.wasm_alloc(image.length, 8);
    if (!ptr) throw new Error("Out of WebAssembly memory");
    new Uint8Array(this.api.memory.buffer, ptr, image.length).set(image);
    const loadStatus = this.api.tinyscript_load_image(ptr, image.length);
    this.api.wasm_free(ptr, image.length, 8);
    if (loadStatus !== 0) {
      throw new Error(decoder.decode(this.readOutput().bytes) || `load failed (${loadStatus})`);
    }
    const startStatus = this.api.tinyscript_start(0);
    if (startStatus !== 0) {
      throw new Error(decoder.decode(this.readOutput().bytes) || `start failed (${startStatus})`);
    }

    const first = this.stepToEffect();
    this.bootMS = performance.now() - t0;
    return first;
  }

  stepToEffect() {
    const t0 = performance.now();
    let totalFuel = 0;
    while (true) {
      const status = this.api.tinyscript_step(FUEL_BUDGET);
      totalFuel += Number(this.api.tinyscript_last_instructions());
      if (status === STATUS_YIELD) continue;
      const out = this.readOutput();
      if (status !== STATUS_EFFECT) {
        const msg = out.kind === 2 ? decoder.decode(out.bytes) : `unexpected status ${status}`;
        throw new Error(msg);
      }
      const packet = decodeCBOR(out.bytes);
      // Host protocol v1: [1, id, method, args] or [0, method, args]
      const isNotify = Array.isArray(packet) && packet[0] === 0;
      const reqID = isNotify ? 0 : packet[1];
      const method = isNotify ? packet[1] : packet[2];
      const args = isNotify ? packet[2] : packet[3];
      if (method !== "chess.render") {
        if (!isNotify) {
          const val = method === "clock.now" ? Date.now() : method === "random.next" ? Math.random() : null;
          const reply = encodeCBOR([1, reqID, val]);
          const ptr = this.api.wasm_alloc(reply.length, 8);
          new Uint8Array(this.api.memory.buffer, ptr, reply.length).set(reply);
          this.api.tinyscript_reply(ptr, reply.length);
          this.api.wasm_free(ptr, reply.length, 8);
        }
        continue;
      }
      const elapsedMS = performance.now() - t0;
      const heapBytes = Number(this.api.tinyscript_collect_bytes());
      this.pendingID = reqID;
      return {
        frame: args[0],
        method,
        reqID,
        cborBytes: out.bytes.length,
        elapsedMS,
        fuel: totalFuel,
        heapBytes,
      };
    }
  }

  send(action) {
    if (!this.api || !this.pendingID) throw new Error("Sandbox not ready");
    const reply = encodeCBOR([1, this.pendingID, action]);
    const ptr = this.api.wasm_alloc(reply.length, 8);
    new Uint8Array(this.api.memory.buffer, ptr, reply.length).set(reply);
    const status = this.api.tinyscript_reply(ptr, reply.length);
    this.api.wasm_free(ptr, reply.length, 8);
    if (status !== 0) throw new Error(`reply rejected (${status})`);
    return this.stepToEffect();
  }
}

export function mount(root) {
  root.innerHTML = "";
  const shell = document.createElement("div");
  shell.className = "chess-demo";
  shell.innerHTML = `
    <div class="chess-demo__stage">
      <div class="chess-demo__topbar">
        <span class="chess-demo__status" data-chess-status>Loading tinyscript sandbox…</span>
        <span class="chess-demo__state" data-chess-state>booting</span>
      </div>
      <div class="chess-demo__board-host" data-chess-board>
        <div class="chess-demo__loading">Preparing precompiled XState v6 + hono/jsx + Valibot image…</div>
      </div>
      <div class="chess-demo__captured">
        <span class="chess-demo__cap-group" data-chess-cap-w title="Pieces captured by White"></span>
        <span class="chess-demo__cap-group" data-chess-cap-b title="Pieces captured by Black"></span>
      </div>
      <div class="chess-demo__controls">
        <button type="button" class="ta-btn ta-btn--primary chess-demo__btn" data-chess-action="mate-in-1" disabled>Mate in 1</button>
        <button type="button" class="ta-btn ta-btn--secondary chess-demo__btn" data-chess-action="undo" disabled>Undo</button>
        <button type="button" class="ta-btn ta-btn--secondary chess-demo__btn" data-chess-action="reset" disabled>New game</button>
      </div>
    </div>

    <aside class="chess-demo__inspector" aria-label="Live sandbox telemetry">
      <div class="chess-demo__stack" aria-label="Libraries running inside sandbox">
        <span class="chess-pill chess-pill--accent">tinyscript sandbox</span>
        <span class="chess-pill">xstate@6</span>
        <span class="chess-pill">hono/jsx</span>
        <span class="chess-pill">valibot</span>
      </div>

      <dl class="chess-metrics">
        <div class="chess-metric">
          <dt>Last move</dt>
          <dd data-metric-ms>—</dd>
        </div>
        <div class="chess-metric">
          <dt>Fuel spent</dt>
          <dd data-metric-fuel>—</dd>
        </div>
        <div class="chess-metric">
          <dt>Heap after GC</dt>
          <dd data-metric-heap>—</dd>
        </div>
        <div class="chess-metric">
          <dt>CBOR frame</dt>
          <dd data-metric-cbor>—</dd>
        </div>
      </dl>

      <div class="chess-panel">
        <div class="chess-panel__head">Last CBOR host effect</div>
        <pre class="chess-effect" data-chess-effect>Waiting for first chess.render effect…</pre>
      </div>

      <div class="chess-panel">
        <div class="chess-panel__head">Move log</div>
        <p class="chess-moves" data-chess-moves>Loading…</p>
      </div>

      <details class="chess-source">
        <summary>Inspect guest source (XState v6 + hono/jsx + Valibot)</summary>
        <pre class="chess-source__code" data-chess-source>Loading /examples/chess/app.js…</pre>
      </details>
    </aside>
  `;
  root.appendChild(shell);

  const boardHost = shell.querySelector("[data-chess-board]");
  const statusEl = shell.querySelector("[data-chess-status]");
  const stateEl = shell.querySelector("[data-chess-state]");
  const capWEl = shell.querySelector("[data-chess-cap-w]");
  const capBEl = shell.querySelector("[data-chess-cap-b]");
  const msEl = shell.querySelector("[data-metric-ms]");
  const fuelEl = shell.querySelector("[data-metric-fuel]");
  const heapEl = shell.querySelector("[data-metric-heap]");
  const cborEl = shell.querySelector("[data-metric-cbor]");
  const effectEl = shell.querySelector("[data-chess-effect]");
  const movesEl = shell.querySelector("[data-chess-moves]");
  const sourceEl = shell.querySelector("[data-chess-source]");
  const undoBtn = shell.querySelector('[data-chess-action="undo"]');
  const resetBtn = shell.querySelector('[data-chess-action="reset"]');
  const mateBtn = shell.querySelector('[data-chess-action="mate-in-1"]');

  const sandbox = new ChessSandbox();
  let busy = false;

  function applyResult(res, lastActionLabel) {
    const { frame } = res;
    boardHost.innerHTML = frame.html;
    statusEl.textContent = statusHeadline(frame);
    stateEl.textContent = `xstate: ${frame.state}`;
    stateEl.dataset.state = frame.state;
    capWEl.textContent = frame.capturedW ? `White captured: ${frame.capturedW}` : "";
    capBEl.textContent = frame.capturedB ? `Black captured: ${frame.capturedB}` : "";

    msEl.textContent = `${res.elapsedMS.toFixed(1)} ms`;
    fuelEl.textContent = res.fuel.toLocaleString("en-US");
    heapEl.textContent = res.heapBytes > 0 ? formatBytes(res.heapBytes) : "—";
    cborEl.textContent = formatBytes(res.cborBytes);

    effectEl.textContent =
      `← [1, ${res.reqID}, "${res.method}", { state: "${frame.state}", turn: "${frame.turn}", html: ${frame.html.length} B }]\n` +
      `→ ${lastActionLabel}`;
    movesEl.textContent = formatMoves(frame.moves);

    undoBtn.disabled = !frame.canUndo;
    resetBtn.disabled = false;
    mateBtn.disabled = false;
  }

  function dispatch(action, label) {
    if (busy) return;
    busy = true;
    try {
      const res = sandbox.send(action);
      applyResult(res, label);
    } catch (error) {
      statusEl.textContent = `Sandbox error: ${error.message}`;
    } finally {
      busy = false;
    }
  }

  boardHost.addEventListener("click", (event) => {
    const button = event.target.closest("button[data-sq]");
    if (!button) return;
    const sq = Number(button.dataset.sq);
    dispatch({ type: "SELECT", sq }, `reply [1, ${sandbox.pendingID}, { type: "SELECT", sq: ${sq} }]`);
  });

  undoBtn.addEventListener("click", () => {
    dispatch({ type: "UNDO" }, `reply [1, ${sandbox.pendingID}, { type: "UNDO" }]`);
  });
  resetBtn.addEventListener("click", () => {
    dispatch({ type: "RESET" }, `reply [1, ${sandbox.pendingID}, { type: "RESET" }]`);
  });
  mateBtn.addEventListener("click", () => {
    dispatch({ type: "PRESET", name: "mate-in-1" }, `reply [1, ${sandbox.pendingID}, { type: "PRESET", name: "mate-in-1" }]`);
  });

  const sourceDetails = shell.querySelector(".chess-source");
  let sourceLoaded = false;
  sourceDetails.addEventListener("toggle", async () => {
    if (!sourceDetails.open || sourceLoaded) return;
    sourceLoaded = true;
    try {
      const resp = await fetch("/examples/chess/app.js");
      sourceEl.textContent = resp.ok ? await resp.text() : "Could not load /examples/chess/app.js";
    } catch {
      sourceEl.textContent = "Could not load /examples/chess/app.js";
    }
  });

  sandbox.init()
    .then((first) => {
      applyResult(first, `booted ${formatBytes(sandbox.imageBytes)} image in ${sandbox.bootMS.toFixed(0)} ms`);
    })
    .catch((error) => {
      statusEl.textContent = `Could not start sandbox: ${error.message}`;
      stateEl.textContent = "error";
    });
}
