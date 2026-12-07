import "/assets/components/source.mjs";

const FUEL_BUDGET = 100_000_000;

const GUEST_SOURCE_FILES = [
  { name: "app.js", language: "javascript", src: "/examples/chess/app.js", note: "tinyscript:host · actor loop" },
  { name: "machine.mjs", language: "javascript", src: "/examples/chess/machine.mjs", note: "XState v6 · statechart" },
  { name: "board.mjs", language: "javascript", src: "/examples/chess/board.mjs", note: "hono/jsx · SSR board" },
  { name: "rules.mjs", language: "javascript", src: "/examples/chess/rules.mjs", note: "Valibot · chess rules" },
];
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

function escapeHTML(str) {
  return String(str)
    .replaceAll("&", "&amp;")
    .replaceAll("<", "&lt;")
    .replaceAll(">", "&gt;")
    .replaceAll('"', "&quot;");
}

function findNodeByID(node, id) {
  if (!node) return null;
  if (node.id === id) return node;
  for (const child of node.children || []) {
    const found = findNodeByID(child, id);
    if (found) return found;
  }
  return null;
}

function deepestActiveID(machine) {
  if (!machine || !machine.activeIDs || machine.activeIDs.length === 0) return null;
  return machine.activeIDs[machine.activeIDs.length - 1];
}

function renderTreeNode(node, parentInitial, selectedID, collapsedSet) {
  const hasChildren = Array.isArray(node.children) && node.children.length > 0;
  const isCollapsed = hasChildren && collapsedSet.has(node.id);
  const isSelected = node.id === selectedID;
  const isInitial = parentInitial !== null && parentInitial === node.key;
  const rowClasses = [
    "xtree__row",
    node.active ? "xtree__row--active" : "",
    isSelected ? "xtree__row--selected" : "",
  ].filter(Boolean).join(" ");

  const toggle = hasChildren
    ? `<button type="button" class="xtree__toggle" data-tree-toggle="${escapeHTML(node.id)}" aria-label="${isCollapsed ? "Expand" : "Collapse"} ${escapeHTML(node.key)}" aria-expanded="${isCollapsed ? "false" : "true"}">${isCollapsed ? "▸" : "▾"}</button>`
    : `<span class="xtree__spacer" aria-hidden="true"></span>`;

  const badges = [];
  if (isInitial) badges.push(`<span class="xtree__badge">initial</span>`);
  if (node.type === "compound") badges.push(`<span class="xtree__badge">compound</span>`);
  if (Array.isArray(node.events) && node.events.length > 0) {
    badges.push(`<span class="xtree__events">${node.events.map((ev) => `<code>${escapeHTML(ev)}</code>`).join("")}</span>`);
  }

  let childrenHTML = "";
  if (hasChildren && !isCollapsed) {
    childrenHTML = `<ul class="xtree__list" role="group">${node.children.map((ch) => renderTreeNode(ch, node.initial, selectedID, collapsedSet)).join("")}</ul>`;
  }

  return `<li class="xtree__item" role="treeitem" aria-selected="${isSelected ? "true" : "false"}"${hasChildren ? ` aria-expanded="${isCollapsed ? "false" : "true"}"` : ""}>
    <div class="${rowClasses}">
      ${toggle}
      <button type="button" class="xtree__node" data-tree-select="${escapeHTML(node.id)}">
        <span class="xtree__dot${node.active ? " xtree__dot--on" : ""}" aria-hidden="true"></span>
        <span class="xtree__key">${escapeHTML(node.key)}</span>
        <span class="xtree__meta">${badges.join("")}</span>
      </button>
    </div>
    ${childrenHTML}
  </li>`;
}

function formatContextScalar(value) {
  if (value === null) return `<span class="xctx__null">null</span>`;
  if (typeof value === "boolean") return `<span class="xctx__bool">${value ? "true" : "false"}</span>`;
  if (typeof value === "number") return `<span class="xctx__num">${value}</span>`;
  return `<span class="xctx__str">"${escapeHTML(value)}"</span>`;
}

function renderContextRows(ctx, prevCtx, expandedKeys) {
  if (!ctx || typeof ctx !== "object") return "";
  return Object.entries(ctx).map(([key, value]) => {
    const prevVal = prevCtx ? prevCtx[key] : value;
    const changed = prevCtx !== null && JSON.stringify(prevVal) !== JSON.stringify(value);
    const cls = `xctx__row${changed ? " xctx__row--changed" : ""}`;
    if (Array.isArray(value)) {
      const open = expandedKeys.has(key);
      const preview = value.length === 0
        ? `<span class="xctx__muted">[]</span>`
        : `[${value.slice(0, 6).map((item) => `"${escapeHTML(item)}"`).join(", ")}${value.length > 6 ? `, +${value.length - 6}` : ""}]`;
      const body = open && value.length > 0
        ? `<div class="xctx__array">${value.map((item, idx) => `<span class="xctx__elem"><span class="xctx__idx">${idx}:</span> ${formatContextScalar(item)}</span>`).join("")}</div>`
        : "";
      return `<div class="${cls}">
        <button type="button" class="xctx__expand" data-ctx-toggle="${escapeHTML(key)}" aria-expanded="${open ? "true" : "false"}">
          <span class="xctx__chev">${value.length > 0 ? (open ? "▾" : "▸") : "·"}</span>
          <span class="xctx__key">${escapeHTML(key)}</span>
          <span class="xctx__count">Array(${value.length})</span>
          <span class="xctx__val">${preview}</span>
        </button>
        ${body}
      </div>`;
    }
    return `<div class="${cls}">
      <div class="xctx__entry">
        <span class="xctx__chev" aria-hidden="true">·</span>
        <span class="xctx__key">${escapeHTML(key)}</span>
        <span class="xctx__val">${formatContextScalar(value)}</span>
      </div>
    </div>`;
  }).join("");
}

export function mount(root) {
  root.innerHTML = "";
  const shell = document.createElement("div");
  shell.className = "chess-demo";
  shell.innerHTML = `
    <div class="chess-demo__stage">
      <div class="chess-demo__topbar">
        <span class="chess-demo__status" data-chess-status>Loading tinyscript sandbox…</span>
        <button type="button" class="chess-demo__state" data-chess-state data-chess-action="toggle-tree" aria-pressed="false" title="Browse live XState v6 state tree & context">booting</button>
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
        <button type="button" class="ta-btn ta-btn--secondary chess-demo__btn chess-demo__btn--tree" data-chess-action="toggle-tree" aria-pressed="false" disabled>State tree</button>
      </div>
    </div>

    <aside class="chess-demo__inspector" aria-label="Live sandbox inspector">
      <div class="chess-demo__inspector-head">
        <div class="chess-demo__stack" aria-label="Libraries running inside sandbox">
          <span class="chess-pill chess-pill--accent">tinyscript sandbox</span>
          <span class="chess-pill">xstate@6</span>
          <span class="chess-pill">hono/jsx</span>
          <span class="chess-pill">valibot</span>
        </div>
        <div class="chess-tabs" role="tablist" aria-label="Inspector view">
          <button type="button" class="chess-tabs__btn is-active" role="tab" aria-selected="true" data-inspector-tab="telemetry">Telemetry</button>
          <button type="button" class="chess-tabs__btn" role="tab" aria-selected="false" data-inspector-tab="tree">State tree</button>
        </div>
      </div>

      <div class="chess-view" data-inspector-view="telemetry">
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
      </div>

      <div class="chess-view" data-inspector-view="tree" hidden>
        <div class="chess-panel xtree-panel">
          <div class="xtree-panel__head">
            <span class="chess-panel__head">XState v6 configuration</span>
            <span class="xtree-panel__status" data-xstate-status>—</span>
          </div>
          <div class="xtree-panel__value" data-xstate-value>—</div>
          <div class="xtree-panel__tags" data-xstate-tags></div>
          <ul class="xtree" role="tree" aria-label="XState state machine tree" data-xstate-tree></ul>
        </div>
      </div>
    </aside>

    <div class="chess-tree-drawer" data-inspector-drawer="tree" hidden>
      <div class="chess-panel xnode-panel" data-xstate-node>
        <div class="chess-panel__head">Selected state node</div>
        <div class="xnode-panel__body">Click any state node above to inspect its XState configuration.</div>
      </div>

      <div class="chess-panel xctx-panel">
        <div class="xtree-panel__head">
          <span class="chess-panel__head">Live machine context</span>
          <span class="xctx-panel__hint">snapshot.context</span>
        </div>
        <div class="xctx" data-xstate-context></div>
      </div>
    </div>

    <details class="chess-source">
      <summary class="chess-source__summary">
        <span class="chess-source__title">Inspect guest source</span>
        <span class="chess-source__files">app.js · machine.mjs · board.mjs · rules.mjs</span>
        <span class="chess-source__stack">XState v6 · hono/jsx · Valibot</span>
      </summary>
      <div class="chess-source__viewer">
        <ta-source lines max-height="26rem" label="Chess guest source files" data-chess-source></ta-source>
      </div>
    </details>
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
  const treeToggleBtns = shell.querySelectorAll('[data-chess-action="toggle-tree"]');
  const tabBtns = shell.querySelectorAll("[data-inspector-tab]");
  const telemetryView = shell.querySelector('[data-inspector-view="telemetry"]');
  const treeView = shell.querySelector('[data-inspector-view="tree"]');
  const treeDrawer = shell.querySelector('[data-inspector-drawer="tree"]');
  const xStatusEl = shell.querySelector("[data-xstate-status]");
  const xValueEl = shell.querySelector("[data-xstate-value]");
  const xTagsEl = shell.querySelector("[data-xstate-tags]");
  const xTreeEl = shell.querySelector("[data-xstate-tree]");
  const xNodeEl = shell.querySelector("[data-xstate-node]");
  const xContextEl = shell.querySelector("[data-xstate-context]");

  const sandbox = new ChessSandbox();
  let busy = false;
  let activeView = "telemetry";
  let lastMachine = null;
  let prevContext = null;
  let selectedNodeID = null;
  let pinnedNodeID = null;
  const collapsedNodes = new Set();
  const expandedContextKeys = new Set(["legalTargets"]);

  function setInspectorView(view) {
    activeView = view;
    const isTree = view === "tree";
    telemetryView.hidden = isTree;
    treeView.hidden = !isTree;
    treeDrawer.hidden = !isTree;
    for (const btn of tabBtns) {
      const on = btn.dataset.inspectorTab === view;
      btn.classList.toggle("is-active", on);
      btn.setAttribute("aria-selected", on ? "true" : "false");
    }
    for (const btn of treeToggleBtns) {
      btn.setAttribute("aria-pressed", isTree ? "true" : "false");
      btn.classList.toggle("is-active", isTree);
    }
  }

  function renderSelectedNode(machine) {
    const node = findNodeByID(machine.tree, selectedNodeID) || findNodeByID(machine.tree, deepestActiveID(machine));
    if (!node) return;
    const tagsHTML = node.tags && node.tags.length > 0
      ? node.tags.map((t) => `<span class="xtree__tag">${escapeHTML(t)}</span>`).join("")
      : `<span class="xctx__muted">none</span>`;
    const eventsHTML = node.events && node.events.length > 0
      ? node.events.map((ev) => `<code class="xnode__event">${escapeHTML(ev)}</code>`).join("")
      : `<span class="xctx__muted">inherited from parent</span>`;
    xNodeEl.innerHTML = `
      <div class="xtree-panel__head">
        <span class="chess-panel__head">Selected state node</span>
        <span class="xnode__state ${node.active ? "xnode__state--on" : ""}">${node.active ? "in snapshot.nodes" : "inactive"}</span>
      </div>
      <dl class="xnode__grid">
        <div><dt>id</dt><dd><code>#${escapeHTML(node.id)}</code></dd></div>
        <div><dt>type</dt><dd><code>${escapeHTML(node.type)}</code>${node.initial ? ` · initial → <code>${escapeHTML(node.initial)}</code>` : ""}</dd></div>
        <div><dt>tags</dt><dd>${tagsHTML}</dd></div>
        <div><dt>on</dt><dd>${eventsHTML}</dd></div>
      </dl>
    `;
  }

  function renderStateTree(machine, previousCtx) {
    if (!machine) return;
    if (!pinnedNodeID || !findNodeByID(machine.tree, pinnedNodeID)) {
      selectedNodeID = deepestActiveID(machine);
    } else {
      selectedNodeID = pinnedNodeID;
    }
    xStatusEl.textContent = `${machine.id} · ${machine.status}`;
    xValueEl.innerHTML = `<span class="xtree-panel__label">value</span><code>${escapeHTML(JSON.stringify(machine.value))}</code>`;
    xTagsEl.innerHTML = (machine.tags || []).length > 0
      ? machine.tags.map((t) => `<span class="xtree__tag">#${escapeHTML(t)}</span>`).join("")
      : "";
    xTreeEl.innerHTML = renderTreeNode(machine.tree, null, selectedNodeID, collapsedNodes);
    renderSelectedNode(machine);
    xContextEl.innerHTML = renderContextRows(machine.context, previousCtx, expandedContextKeys);
  }

  function applyResult(res, lastActionLabel) {
    const { frame } = res;
    boardHost.innerHTML = frame.html;
    statusEl.textContent = statusHeadline(frame);
    stateEl.textContent = `xstate: ${frame.statePath || frame.state}`;
    stateEl.dataset.state = frame.state;
    capWEl.textContent = frame.capturedW ? `White captured: ${frame.capturedW}` : "";
    capBEl.textContent = frame.capturedB ? `Black captured: ${frame.capturedB}` : "";

    msEl.textContent = `${res.elapsedMS.toFixed(1)} ms`;
    fuelEl.textContent = res.fuel.toLocaleString("en-US");
    heapEl.textContent = res.heapBytes > 0 ? formatBytes(res.heapBytes) : "—";
    cborEl.textContent = formatBytes(res.cborBytes);

    effectEl.textContent =
      `← [1, ${res.reqID}, "${res.method}", { state: "${frame.statePath || frame.state}", turn: "${frame.turn}", html: ${frame.html.length} B }]\n` +
      `→ ${lastActionLabel}`;
    movesEl.textContent = formatMoves(frame.moves);

    if (frame.machine) {
      const previousCtx = lastMachine ? lastMachine.context : null;
      lastMachine = frame.machine;
      prevContext = previousCtx;
      renderStateTree(frame.machine, previousCtx);
    }

    undoBtn.disabled = !frame.canUndo;
    resetBtn.disabled = false;
    mateBtn.disabled = false;
    for (const btn of treeToggleBtns) btn.disabled = false;
  }

  for (const btn of tabBtns) {
    btn.addEventListener("click", () => setInspectorView(btn.dataset.inspectorTab));
  }
  for (const btn of treeToggleBtns) {
    btn.addEventListener("click", () => {
      setInspectorView(activeView === "tree" ? "telemetry" : "tree");
    });
  }

  xTreeEl.addEventListener("click", (event) => {
    const toggleBtn = event.target.closest("[data-tree-toggle]");
    if (toggleBtn && lastMachine) {
      const id = toggleBtn.dataset.treeToggle;
      if (collapsedNodes.has(id)) collapsedNodes.delete(id);
      else collapsedNodes.add(id);
      renderStateTree(lastMachine, prevContext);
      return;
    }
    const selectBtn = event.target.closest("[data-tree-select]");
    if (selectBtn && lastMachine) {
      const id = selectBtn.dataset.treeSelect;
      pinnedNodeID = id === deepestActiveID(lastMachine) ? null : id;
      selectedNodeID = id;
      renderStateTree(lastMachine, prevContext);
    }
  });

  xContextEl.addEventListener("click", (event) => {
    const toggleBtn = event.target.closest("[data-ctx-toggle]");
    if (!toggleBtn || !lastMachine) return;
    const key = toggleBtn.dataset.ctxToggle;
    if (expandedContextKeys.has(key)) expandedContextKeys.delete(key);
    else expandedContextKeys.add(key);
    xContextEl.innerHTML = renderContextRows(lastMachine.context, prevContext, expandedContextKeys);
  });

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
  sourceDetails.addEventListener("toggle", () => {
    if (!sourceDetails.open || sourceLoaded) return;
    sourceLoaded = true;
    sourceEl.setFiles(GUEST_SOURCE_FILES, { lines: true, active: "app.js" });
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
