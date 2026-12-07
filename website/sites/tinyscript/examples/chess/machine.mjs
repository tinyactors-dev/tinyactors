import { createMachine } from "xstate";
import {
  boardToFEN,
  freshContext,
  legalMovesFor,
  mateInOneContext,
  pieceColor,
  playMove,
  sqName,
} from "./rules.mjs";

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

export function leafPhase(snapshot) {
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

export function serializeMachine(snapshot) {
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
