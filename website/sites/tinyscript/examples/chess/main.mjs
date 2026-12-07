import { createActor } from "../../../../../tinyscript/corpus/vendor/xstate@6.0.0-beta.8/dist/xstate.development.esm.js";
import * as v from "valibot";
import { ActionSchema, buildFrame, chessMachine } from "./chess-core.mjs";

const actor = createActor(chessMachine).start();
const dispatch = (action) => {
  const parsed = v.safeParse(ActionSchema, action);
  if (parsed.success) actor.send(parsed.output);
  return parsed.success;
};

// Reject invalid host input via Valibot
const rejected = !dispatch({ type: "SELECT", sq: 99 });

// Play Scholar's Mate: 1. e4 e5 2. Bc4 Nc6 3. Qh5 Nf6 4. Qxf7#
const sequence = [52, 36, 12, 28, 61, 34, 1, 18, 59, 31, 6, 21, 31, 13];
for (const sq of sequence) dispatch({ type: "SELECT", sq });

const mateFrame = buildFrame(actor.getSnapshot());
const squares = (mateFrame.html.match(/data-sq="/g) || []).length;

// Verify Undo backs out of checkmate cleanly
dispatch({ type: "UNDO" });
const undoFrame = buildFrame(actor.getSnapshot());

// Verify Mate-in-1 preset + one-click mate
dispatch({ type: "PRESET", name: "mate-in-1" });
const presetSelected = buildFrame(actor.getSnapshot());
dispatch({ type: "SELECT", sq: 13 });
const presetMate = buildFrame(actor.getSnapshot());

console.log(JSON.stringify({
  invalidRejected: rejected,
  squares,
  mateState: mateFrame.state,
  matePath: mateFrame.statePath,
  winner: mateFrame.winner,
  moves: mateFrame.moves,
  afterUndoState: undoFrame.state,
  afterUndoPath: undoFrame.statePath,
  presetSelectedPath: presetSelected.statePath,
  presetSelectedPiece: presetSelected.machine.context.selected,
  presetMateState: presetMate.state,
  machineRoot: presetMate.machine.tree.id,
}, null, 2));
