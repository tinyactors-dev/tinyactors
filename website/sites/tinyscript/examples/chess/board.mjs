import { createElement as h } from "react";
import { renderToStaticMarkup } from "react-dom/server";
import { leafPhase, serializeMachine } from "./machine.mjs";
import { FILES, GLYPHS, findKing, isWhite, sqName } from "./rules.mjs";

// Classic Staunton silhouettes on a 45x45 viewBox, styled via CSS custom
// properties (--cp-fill, --cp-stroke, --cp-detail) so white and black pieces
// share one compact <defs> block inside the React-rendered board markup.
const PIECE_DEFS = h(
  "svg",
  { className: "chess-defs", width: "0", height: "0", "aria-hidden": "true", focusable: "false" },
  h(
    "defs",
    null,
    h(
      "symbol",
      { id: "ts-chess-p", viewBox: "0 0 45 45" },
      h("path", {
        d: "M22.5 9c-2.21 0-4 1.79-4 4 0 .89.29 1.71.78 2.38C17.33 16.5 16 18.59 16 21c0 2.03.94 3.84 2.41 5.03-3 1.06-7.41 5.55-7.41 13.47h23c0-7.92-4.41-12.41-7.41-13.47 1.47-1.19 2.41-3 2.41-5.03 0-2.41-1.33-4.5-3.28-5.62.49-.67.78-1.49.78-2.38 0-2.21-1.79-4-4-4z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.6",
        strokeLinecap: "round",
        strokeLinejoin: "round",
      })
    ),
    h(
      "symbol",
      { id: "ts-chess-r", viewBox: "0 0 45 45" },
      h("path", {
        d: "M9 39h27v-3H9v3zm3-3v-4h21v4H12zm-1-22V9h4v2h5V9h5v2h5V9h4v5l-3 3v12.5l3 2.5H11l3-2.5V17l-3-3z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinecap: "round",
        strokeLinejoin: "round",
      }),
      h("path", {
        d: "M14 17h17M14 29.5h17M12 35.5h21",
        fill: "none",
        stroke: "var(--cp-detail)",
        strokeWidth: "1.2",
        strokeLinecap: "round",
      })
    ),
    h(
      "symbol",
      { id: "ts-chess-n", viewBox: "0 0 45 45" },
      h("path", {
        d: "M22 10c10.5 1 16.5 8 16 29H15c0-9 10-6.5 8-21",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinecap: "round",
        strokeLinejoin: "round",
      }),
      h("path", {
        d: "M24 18c.38 2.91-5.55 7.37-8 9-3 2-2.82 4.34-5 4-1.04-.94 1.41-3.04 0-3-1 0 .19 1.23-1 2-1 0-4 1-4-4 0-2 6-12 6-12s1.89-1.9 2-3.5c-.73-.99-.5-2-.5-3 1-1 3 2.5 3 2.5h2s.78-1.99 2.5-3c1 0 1 3 1 3",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinecap: "round",
        strokeLinejoin: "round",
      }),
      h("circle", { cx: "15", cy: "15.5", r: "1.1", fill: "var(--cp-detail)" }),
      h("path", {
        d: "M24.55 10.4l-.45 1.45.5.15c3.15 1 5.65 2.49 7.9 6.75S35.75 29.06 35.25 39l-.05.5h2.25l.05-.5c.5-10.06-.88-16.85-3.25-21.34-2.37-4.49-5.79-6.64-9.19-7.16l-.51-.1z",
        fill: "var(--cp-detail)",
        opacity: "0.35",
      })
    ),
    h(
      "symbol",
      { id: "ts-chess-b", viewBox: "0 0 45 45" },
      h("path", {
        d: "M9 36c3.39-.97 10.11.43 13.5-2 3.39 2.43 10.11 1.03 13.5 2 0 0 1.65.54 3 2-.68.97-1.65.99-3 .5-3.39-.97-10.11.46-13.5-1-3.39 1.46-10.11.03-13.5 1-1.35.49-2.32.47-3-.5 1.35-1.46 3-2 3-2z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinejoin: "round",
      }),
      h("path", {
        d: "M15 32c2.5 2.5 12.5 2.5 15 0 .5-1.5 0-2 0-2 0-2.5-2.5-4-2.5-4 5.5-1.5 6-11.5-5-15.5-11 4-10.5 14-5 15.5 0 0-2.5 1.5-2.5 4 0 0-.5.5 0 2z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinejoin: "round",
      }),
      h("circle", { cx: "22.5", cy: "8", r: "2.5", fill: "var(--cp-fill)", stroke: "var(--cp-stroke)", strokeWidth: "1.5" }),
      h("path", {
        d: "M17.5 26h10M15 30h15M22.5 15.5v5M20 18h5",
        fill: "none",
        stroke: "var(--cp-detail)",
        strokeWidth: "1.4",
        strokeLinecap: "round",
      })
    ),
    h(
      "symbol",
      { id: "ts-chess-q", viewBox: "0 0 45 45" },
      h("path", {
        d: "M9 26c8.5-1.5 21-1.5 27 0l2.5-12.5L31 25l-.3-14.1-5.2 13.6-3-14.5-3 14.5-5.2-13.6L14 25 6.5 13.5 9 26z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinejoin: "round",
      }),
      h("path", {
        d: "M9 26c0 2 1.5 2 2.5 4 1 1.5 1 1 .5 3.5-1.5 1-1.5 2.5-1.5 2.5-1.5 1.5.5 2.5.5 2.5 6.5 1 16.5 1 23 0 0 0 1.5-1 0-2.5 0 0 .5-1.5-1-2.5-.5-2.5-.5-2 .5-3.5 1-2 2.5-2 2.5-4-8.5-1.5-18.5-1.5-27 0z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinejoin: "round",
      }),
      h("circle", { cx: "6", cy: "12", r: "2.2", fill: "var(--cp-fill)", stroke: "var(--cp-stroke)", strokeWidth: "1.4" }),
      h("circle", { cx: "14", cy: "9", r: "2.2", fill: "var(--cp-fill)", stroke: "var(--cp-stroke)", strokeWidth: "1.4" }),
      h("circle", { cx: "22.5", cy: "8", r: "2.2", fill: "var(--cp-fill)", stroke: "var(--cp-stroke)", strokeWidth: "1.4" }),
      h("circle", { cx: "31", cy: "9", r: "2.2", fill: "var(--cp-fill)", stroke: "var(--cp-stroke)", strokeWidth: "1.4" }),
      h("circle", { cx: "39", cy: "12", r: "2.2", fill: "var(--cp-fill)", stroke: "var(--cp-stroke)", strokeWidth: "1.4" }),
      h("path", {
        d: "M11.5 30c3.5-1 18.5-1 22 0M12 33.5c6-1 15-1 21 0",
        fill: "none",
        stroke: "var(--cp-detail)",
        strokeWidth: "1.3",
        strokeLinecap: "round",
      })
    ),
    h(
      "symbol",
      { id: "ts-chess-k", viewBox: "0 0 45 45" },
      h("path", {
        d: "M22.5 11.63V6M20 8h5",
        fill: "none",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.7",
        strokeLinecap: "round",
      }),
      h("path", {
        d: "M22.5 25s4.5-7.5 3-10.5c0 0-1-2.5-3-2.5s-3 2.5-3 2.5c-1.5 3 3 10.5 3 10.5",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinecap: "butt",
        strokeLinejoin: "miter",
      }),
      h("path", {
        d: "M11.5 37c5.5 3.5 15.5 3.5 21 0v-7s9-4.5 6-10.5c-4-6.5-13.5-3.5-16 4V27v-3.5c-3.5-7.5-13-10.5-16-4-3 6 5 10 5 10V37z",
        fill: "var(--cp-fill)",
        stroke: "var(--cp-stroke)",
        strokeWidth: "1.5",
        strokeLinejoin: "round",
      }),
      h("path", {
        d: "M11.5 30c5.5-3 15.5-3 21 0M11.5 33.5c5.5-3 15.5-3 21 0M11.5 37c5.5-3 15.5-3 21 0",
        fill: "none",
        stroke: "var(--cp-detail)",
        strokeWidth: "1.3",
        strokeLinecap: "round",
      })
    )
  )
);

function renderPieceSVG(ch) {
  const kind = ch.toLowerCase();
  const side = isWhite(ch) ? "w" : "b";
  return h(
    "svg",
    { className: `chess-piece chess-piece--${side}`, viewBox: "0 0 45 45", "aria-hidden": "true", focusable: "false" },
    h("use", { href: `#ts-chess-${kind}` })
  );
}

export function renderBoardHTML(snapshot) {
  const ctx = snapshot.context;
  const kingInCheck = ctx.inCheck ? findKing(ctx.board, ctx.turn) : -1;
  const cells = [];

  for (let sq = 0; sq < 64; sq++) {
    const r = sq >> 3;
    const c = sq & 7;
    const ch = ctx.board[sq];
    const light = ((r + c) & 1) === 0;
    const isSel = sq === ctx.selected;
    const isTarget = ctx.legalTargets.includes(sq);
    const isLast = ctx.lastMove !== null && (ctx.lastMove[0] === sq || ctx.lastMove[1] === sq);
    const isCheckSq = sq === kingInCheck;
    const cls = [
      "chess-sq",
      light ? "chess-sq--light" : "chess-sq--dark",
      isSel ? "chess-sq--selected" : "",
      isTarget ? (ch === "." ? "chess-sq--target" : "chess-sq--capture") : "",
      isLast ? "chess-sq--last" : "",
      isCheckSq ? "chess-sq--check" : "",
    ].filter(Boolean).join(" ");

    const pieceLabel = ch === "." ? "" : (isWhite(ch) ? "White " : "Black ") + ch.toUpperCase();
    const label = sqName(sq) + (pieceLabel ? ` ${pieceLabel}` : "");
    const children = [];
    if (c === 0) children.push(h("span", { className: "chess-coord chess-coord--rank", "aria-hidden": "true" }, String(8 - r)));
    if (r === 7) children.push(h("span", { className: "chess-coord chess-coord--file", "aria-hidden": "true" }, FILES[c]));
    if (ch !== ".") children.push(renderPieceSVG(ch));
    if (isTarget) children.push(h("span", { className: ch === "." ? "chess-dot" : "chess-capture-ring", "aria-hidden": "true" }));

    cells.push(
      h("button", { key: sq, type: "button", className: cls, "data-sq": String(sq), "aria-label": label, "aria-pressed": isSel ? "true" : "false" }, ...children)
    );
  }

  return renderToStaticMarkup(
    h("div", { className: "chess-board-wrap" },
      PIECE_DEFS,
      h("div", { className: "chess-board", role: "group", "aria-label": "Chessboard" }, ...cells)
    )
  );
}

export function buildFrame(snapshot) {
  const ctx = snapshot.context;
  const machine = serializeMachine(snapshot);
  return {
    html: renderBoardHTML(snapshot),
    state: leafPhase(snapshot),
    statePath: machine.path,
    turn: ctx.turn,
    inCheck: ctx.inCheck,
    winner: ctx.winner,
    canUndo: ctx.history.length > 0,
    moves: ctx.moves,
    capturedW: ctx.capturedW.map((p) => GLYPHS[p]).join(""),
    capturedB: ctx.capturedB.map((p) => GLYPHS[p]).join(""),
    machine,
  };
}
