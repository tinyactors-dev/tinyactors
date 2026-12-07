import { createMachine, createActor } from "../../../../../tinyscript/corpus/vendor/xstate@6.0.0-beta.8/dist/xstate.development.esm.js";
import { jsx } from "hono/jsx";
import * as v from "valibot";

const INITIAL_BOARD =
  "rnbqkbnr" +
  "pppppppp" +
  "........" +
  "........" +
  "........" +
  "........" +
  "PPPPPPPP" +
  "RNBQKBNR";

const GLYPHS = {
  K: "♔", Q: "♕", R: "♖", B: "♗", N: "♘", P: "♙",
  k: "♚", q: "♛", r: "♜", b: "♝", n: "♞", p: "♟",
};

const FILES = "abcdefgh";

export const ActionSchema = v.object({
  type: v.picklist(["SELECT", "UNDO", "RESET", "PRESET"]),
  sq: v.optional(v.pipe(v.number(), v.integer(), v.minValue(0), v.maxValue(63))),
  name: v.optional(v.picklist(["start", "mate-in-1"])),
});

const isWhite = (ch) => ch >= "A" && ch <= "Z";
const isBlack = (ch) => ch >= "a" && ch <= "z";
const pieceColor = (ch) => (ch === "." ? "" : isWhite(ch) ? "w" : "b");
const enemyOf = (color) => (color === "w" ? "b" : "w");
const sqName = (sq) => FILES[sq & 7] + String(8 - (sq >> 3));

function pseudoMoves(board, sq, castling, enPassant) {
  const ch = board[sq];
  if (ch === ".") return [];
  const color = pieceColor(ch);
  const enemy = enemyOf(color);
  const kind = ch.toUpperCase();
  const r = sq >> 3;
  const c = sq & 7;
  const out = [];

  if (kind === "P") {
    const dir = color === "w" ? -1 : 1;
    const startRank = color === "w" ? 6 : 1;
    const r1 = r + dir;
    if (r1 >= 0 && r1 < 8) {
      const fwd = r1 * 8 + c;
      if (board[fwd] === ".") {
        out.push(fwd);
        const r2 = r + dir * 2;
        if (r === startRank && board[r2 * 8 + c] === ".") out.push(r2 * 8 + c);
      }
      for (const dc of [-1, 1]) {
        const nc = c + dc;
        if (nc < 0 || nc > 7) continue;
        const cap = r1 * 8 + nc;
        if (pieceColor(board[cap]) === enemy || cap === enPassant) out.push(cap);
      }
    }
    return out;
  }

  if (kind === "N") {
    const jumps = [[-2, -1], [-2, 1], [-1, -2], [-1, 2], [1, -2], [1, 2], [2, -1], [2, 1]];
    for (const [dr, dc] of jumps) {
      const nr = r + dr;
      const nc = c + dc;
      if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && pieceColor(board[nr * 8 + nc]) !== color) {
        out.push(nr * 8 + nc);
      }
    }
    return out;
  }

  if (kind === "K") {
    for (let dr = -1; dr <= 1; dr++) {
      for (let dc = -1; dc <= 1; dc++) {
        if (dr === 0 && dc === 0) continue;
        const nr = r + dr;
        const nc = c + dc;
        if (nr >= 0 && nr < 8 && nc >= 0 && nc < 8 && pieceColor(board[nr * 8 + nc]) !== color) {
          out.push(nr * 8 + nc);
        }
      }
    }
    if (color === "w" && sq === 60) {
      if (castling.includes("K") && board[61] === "." && board[62] === "." && board[63] === "R") out.push(62);
      if (castling.includes("Q") && board[59] === "." && board[58] === "." && board[57] === "." && board[56] === "R") out.push(58);
    } else if (color === "b" && sq === 4) {
      if (castling.includes("k") && board[5] === "." && board[6] === "." && board[7] === "r") out.push(6);
      if (castling.includes("q") && board[3] === "." && board[2] === "." && board[1] === "." && board[0] === "r") out.push(2);
    }
    return out;
  }

  const rays =
    kind === "B" ? [[-1, -1], [-1, 1], [1, -1], [1, 1]] :
    kind === "R" ? [[-1, 0], [1, 0], [0, -1], [0, 1]] :
    [[-1, -1], [-1, 1], [1, -1], [1, 1], [-1, 0], [1, 0], [0, -1], [0, 1]];

  for (const [dr, dc] of rays) {
    let nr = r + dr;
    let nc = c + dc;
    while (nr >= 0 && nr < 8 && nc >= 0 && nc < 8) {
      const target = nr * 8 + nc;
      const targetColor = pieceColor(board[target]);
      if (targetColor === color) break;
      out.push(target);
      if (targetColor === enemy) break;
      nr += dr;
      nc += dc;
    }
  }
  return out;
}

function isSquareAttacked(board, sq, byColor) {
  for (let i = 0; i < 64; i++) {
    const ch = board[i];
    if (pieceColor(ch) !== byColor) continue;
    const kind = ch.toUpperCase();
    if (kind === "P") {
      const dir = byColor === "w" ? -1 : 1;
      const r = (i >> 3) + dir;
      const c = i & 7;
      if (r === (sq >> 3) && (c - 1 === (sq & 7) || c + 1 === (sq & 7))) return true;
      continue;
    }
    const moves = pseudoMoves(board, i, "", -1);
    if (moves.includes(sq)) return true;
  }
  return false;
}

function findKing(board, color) {
  return board.indexOf(color === "w" ? "K" : "k");
}

function applyRawMove(board, from, to, castling, enPassant) {
  const arr = board.split("");
  const ch = arr[from];
  const color = pieceColor(ch);
  const kind = ch.toUpperCase();
  let captured = arr[to] === "." ? "" : arr[to];
  let promoted = false;
  let castle = "";

  if (kind === "P" && to === enPassant) {
    const capSq = (from >> 3) * 8 + (to & 7);
    captured = arr[capSq];
    arr[capSq] = ".";
  }

  arr[to] = ch;
  arr[from] = ".";

  if (kind === "P" && ((color === "w" && (to >> 3) === 0) || (color === "b" && (to >> 3) === 7))) {
    arr[to] = color === "w" ? "Q" : "q";
    promoted = true;
  }

  if (kind === "K" && Math.abs((to & 7) - (from & 7)) === 2) {
    if (to === 62) { arr[61] = "R"; arr[63] = "."; castle = "O-O"; }
    else if (to === 58) { arr[59] = "R"; arr[56] = "."; castle = "O-O-O"; }
    else if (to === 6) { arr[5] = "r"; arr[7] = "."; castle = "O-O"; }
    else if (to === 2) { arr[3] = "r"; arr[0] = "."; castle = "O-O-O"; }
  }

  let nextCastling = castling;
  if (from === 60 || to === 60) nextCastling = nextCastling.replace("K", "").replace("Q", "");
  if (from === 4 || to === 4) nextCastling = nextCastling.replace("k", "").replace("q", "");
  if (from === 63 || to === 63) nextCastling = nextCastling.replace("K", "");
  if (from === 56 || to === 56) nextCastling = nextCastling.replace("Q", "");
  if (from === 7 || to === 7) nextCastling = nextCastling.replace("k", "");
  if (from === 0 || to === 0) nextCastling = nextCastling.replace("q", "");

  const nextEnPassant = kind === "P" && Math.abs((to >> 3) - (from >> 3)) === 2 ? ((from + to) >> 1) : -1;
  return { board: arr.join(""), captured, promoted, castle, castling: nextCastling, enPassant: nextEnPassant };
}

function legalMovesFor(board, sq, castling, enPassant) {
  const ch = board[sq];
  const color = pieceColor(ch);
  if (!color) return [];
  const enemy = enemyOf(color);
  const candidates = pseudoMoves(board, sq, castling, enPassant);
  const legal = [];
  for (const to of candidates) {
    if (ch.toUpperCase() === "K" && Math.abs((to & 7) - (sq & 7)) === 2) {
      const mid = (sq + to) >> 1;
      if (isSquareAttacked(board, sq, enemy) || isSquareAttacked(board, mid, enemy)) continue;
    }
    const next = applyRawMove(board, sq, to, castling, enPassant);
    const kingSq = findKing(next.board, color);
    if (kingSq !== -1 && !isSquareAttacked(next.board, kingSq, enemy)) legal.push(to);
  }
  return legal;
}

function hasAnyLegalMove(board, color, castling, enPassant) {
  for (let i = 0; i < 64; i++) {
    if (pieceColor(board[i]) !== color) continue;
    if (legalMovesFor(board, i, castling, enPassant).length > 0) return true;
  }
  return false;
}

function freshContext() {
  return {
    board: INITIAL_BOARD,
    turn: "w",
    castling: "KQkq",
    enPassant: -1,
    selected: -1,
    legalTargets: [],
    lastMove: null,
    inCheck: false,
    winner: "",
    moves: [],
    capturedW: [],
    capturedB: [],
    history: [],
  };
}

function playMove(context, from, to) {
  const piece = context.board[from];
  const kind = piece.toUpperCase();
  const next = applyRawMove(context.board, from, to, context.castling, context.enPassant);
  const nextTurn = enemyOf(context.turn);
  const nextKing = findKing(next.board, nextTurn);
  const inCheck = nextKing !== -1 && isSquareAttacked(next.board, nextKing, context.turn);
  const anyLegal = hasAnyLegalMove(next.board, nextTurn, next.castling, next.enPassant);

  let san = next.castle;
  if (!san) {
    const prefix = kind === "P" ? (next.captured ? FILES[from & 7] : "") : kind;
    san = prefix + (next.captured ? "x" : "") + sqName(to) + (next.promoted ? "=Q" : "");
  }
  if (!anyLegal && inCheck) san += "#";
  else if (inCheck) san += "+";

  const capturedW = next.captured && isBlack(next.captured) ? [...context.capturedW, next.captured] : context.capturedW;
  const capturedB = next.captured && isWhite(next.captured) ? [...context.capturedB, next.captured] : context.capturedB;
  const snap = {
    board: context.board,
    turn: context.turn,
    castling: context.castling,
    enPassant: context.enPassant,
    lastMove: context.lastMove,
    inCheck: context.inCheck,
    moves: context.moves,
    capturedW: context.capturedW,
    capturedB: context.capturedB,
  };

  const nextContext = {
    board: next.board,
    turn: nextTurn,
    castling: next.castling,
    enPassant: next.enPassant,
    selected: -1,
    legalTargets: [],
    lastMove: [from, to],
    inCheck,
    winner: !anyLegal && inCheck ? context.turn : "",
    moves: [...context.moves, san],
    capturedW,
    capturedB,
    history: [...context.history, snap],
  };

  if (!anyLegal) {
    return { target: inCheck ? "#hotseat-chess.finished.checkmate" : "#hotseat-chess.finished.stalemate", context: nextContext };
  }
  return { target: inCheck ? "#hotseat-chess.active.check.idle" : "#hotseat-chess.active.playing.idle", context: nextContext };
}

function mateInOneContext() {
  let ctx = freshContext();
  const setup = [[52, 36], [12, 28], [61, 34], [1, 18], [59, 31], [6, 21]];
  for (const [from, to] of setup) {
    ctx = playMove(ctx, from, to).context;
  }
  return { ...ctx, selected: 31, legalTargets: legalMovesFor(ctx.board, 31, ctx.castling, ctx.enPassant) };
}

function phaseTarget(inCheck, leaf) {
  return inCheck ? `#hotseat-chess.active.check.${leaf}` : `#hotseat-chess.active.playing.${leaf}`;
}

function handleSelect(context, sq) {
  if (typeof sq !== "number" || sq < 0 || sq > 63) return { context };
  if (context.selected !== -1 && context.legalTargets.includes(sq)) {
    return playMove(context, context.selected, sq);
  }
  if (pieceColor(context.board[sq]) === context.turn) {
    if (sq === context.selected) {
      return { target: phaseTarget(context.inCheck, "idle"), context: { ...context, selected: -1, legalTargets: [] } };
    }
    return {
      target: phaseTarget(context.inCheck, "pieceSelected"),
      context: {
        ...context,
        selected: sq,
        legalTargets: legalMovesFor(context.board, sq, context.castling, context.enPassant),
      },
    };
  }
  return { target: phaseTarget(context.inCheck, "idle"), context: { ...context, selected: -1, legalTargets: [] } };
}

function handleUndo(context) {
  if (context.history.length === 0) return { context };
  const prev = context.history[context.history.length - 1];
  const nextContext = {
    ...prev,
    selected: -1,
    legalTargets: [],
    winner: "",
    history: context.history.slice(0, -1),
  };
  return { target: phaseTarget(prev.inCheck, "idle"), context: nextContext };
}

export const chessMachine = createMachine({
  id: "hotseat-chess",
  initial: "active",
  context: freshContext(),
  on: {
    UNDO: ({ context }) => handleUndo(context),
    RESET: () => ({ target: "#hotseat-chess.active.playing.idle", context: freshContext() }),
    PRESET: ({ event }) =>
      event.name === "mate-in-1"
        ? { target: "#hotseat-chess.active.playing.pieceSelected", context: mateInOneContext() }
        : { target: "#hotseat-chess.active.playing.idle", context: freshContext() },
  },
  states: {
    active: {
      initial: "playing",
      states: {
        playing: {
          initial: "idle",
          states: {
            idle: {
              tags: ["interactive"],
              on: {
                SELECT: ({ context, event }) => handleSelect(context, event.sq),
              },
            },
            pieceSelected: {
              tags: ["interactive", "awaiting-target"],
              on: {
                SELECT: ({ context, event }) => handleSelect(context, event.sq),
              },
            },
          },
        },
        check: {
          initial: "idle",
          tags: ["in-check"],
          states: {
            idle: {
              tags: ["interactive"],
              on: {
                SELECT: ({ context, event }) => handleSelect(context, event.sq),
              },
            },
            pieceSelected: {
              tags: ["interactive", "awaiting-target"],
              on: {
                SELECT: ({ context, event }) => handleSelect(context, event.sq),
              },
            },
          },
        },
      },
    },
    finished: {
      initial: "checkmate",
      tags: ["terminal"],
      states: {
        checkmate: {
          tags: ["checkmate"],
        },
        stalemate: {
          tags: ["stalemate"],
        },
      },
    },
  },
});

function boardToFEN(ctx) {
  const ranks = [];
  for (let r = 0; r < 8; r++) {
    let row = "";
    let empty = 0;
    for (let c = 0; c < 8; c++) {
      const ch = ctx.board[r * 8 + c];
      if (ch === ".") {
        empty++;
      } else {
        if (empty > 0) {
          row += String(empty);
          empty = 0;
        }
        row += ch;
      }
    }
    if (empty > 0) row += String(empty);
    ranks.push(row);
  }
  const ep = ctx.enPassant === -1 ? "-" : sqName(ctx.enPassant);
  return `${ranks.join("/")} ${ctx.turn} ${ctx.castling || "-"} ${ep}`;
}

function formatStatePath(value) {
  if (typeof value === "string") return value;
  if (value && typeof value === "object") {
    const parts = [];
    for (const key of Object.keys(value)) {
      const rest = formatStatePath(value[key]);
      parts.push(rest ? `${key}.${rest}` : key);
    }
    return parts.join(", ");
  }
  return String(value);
}

function leafPhase(snapshot) {
  if (snapshot.hasTag("checkmate")) return "checkmate";
  if (snapshot.hasTag("stalemate")) return "stalemate";
  if (snapshot.hasTag("in-check")) return "check";
  return "playing";
}

function serializeStateNode(node, activeIDs) {
  const children = [];
  if (node.states) {
    for (const key of Object.keys(node.states)) {
      children.push(serializeStateNode(node.states[key], activeIDs));
    }
  }
  let initialKey = null;
  if (node.initial && node.initial.target && node.initial.target[0]) {
    initialKey = node.initial.target[0].key;
  }
  const tags = [];
  if (node.tags) {
    for (const tag of node.tags) tags.push(tag);
  }
  return {
    id: node.id,
    key: node.key,
    type: node.type,
    initial: initialKey,
    active: activeIDs.includes(node.id),
    tags,
    events: node.on ? Object.keys(node.on) : [],
    children,
  };
}

function serializeMachine(snapshot) {
  const ctx = snapshot.context;
  const activeIDs = snapshot.nodes.map((node) => node.id);
  const tags = [];
  if (snapshot.tags) {
    for (const tag of snapshot.tags) tags.push(tag);
  }
  return {
    id: snapshot.machine.id,
    status: snapshot.status,
    value: snapshot.value,
    path: formatStatePath(snapshot.value),
    activeIDs,
    tags,
    tree: serializeStateNode(snapshot.machine.root, activeIDs),
    context: {
      turn: ctx.turn === "w" ? "white" : "black",
      selected: ctx.selected === -1 ? null : sqName(ctx.selected),
      legalTargets: ctx.legalTargets.map((sq) => sqName(sq)),
      inCheck: ctx.inCheck,
      winner: ctx.winner === "" ? null : ctx.winner === "w" ? "white" : "black",
      castling: ctx.castling || "-",
      enPassant: ctx.enPassant === -1 ? null : sqName(ctx.enPassant),
      lastMove: ctx.lastMove ? [sqName(ctx.lastMove[0]), sqName(ctx.lastMove[1])] : null,
      moveCount: ctx.moves.length,
      historyDepth: ctx.history.length,
      fen: boardToFEN(ctx),
    },
  };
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

