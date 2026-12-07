import { jsx } from "hono/jsx";
import { leafPhase, serializeMachine } from "./machine.mjs";
import { FILES, GLYPHS, findKing, isWhite, sqName } from "./rules.mjs";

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
    if (c === 0) children.push(jsx("span", { class: "chess-coord chess-coord--rank", "aria-hidden": "true" }, String(8 - r)));
    if (r === 7) children.push(jsx("span", { class: "chess-coord chess-coord--file", "aria-hidden": "true" }, FILES[c]));
    if (ch !== ".") {
      children.push(
        jsx("span", { class: isWhite(ch) ? "chess-piece chess-piece--w" : "chess-piece chess-piece--b", "aria-hidden": "true" }, GLYPHS[ch])
      );
    }
    if (isTarget) children.push(jsx("span", { class: "chess-dot", "aria-hidden": "true" }));

    cells.push(
      jsx("button", { type: "button", class: cls, "data-sq": String(sq), "aria-label": label, "aria-pressed": isSel ? "true" : "false" }, children)
    );
  }

  return jsx("div", { class: "chess-board", role: "group", "aria-label": "Chessboard" }, cells).toString();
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
