import { readFile } from "node:fs/promises";
import assert from "node:assert/strict";
import { ChessSandbox, statusHeadline } from "./sandbox.mjs";

const [wasmPath, imagePath] = process.argv.slice(2);
if (!wasmPath || !imagePath) {
  console.error("usage: node wasm-test.mjs <tinyscript.wasm> <chess.tsb>");
  process.exit(2);
}

const [wasmBytes, imageBytes] = await Promise.all([
  readFile(wasmPath),
  readFile(imagePath),
]);

const sandbox = new ChessSandbox();
const first = await sandbox.initFromBytes(wasmBytes, new Uint8Array(imageBytes));
assert.equal(first.method, "chess.render", "initial effect must be chess.render");
assert.equal(statusHeadline(first.frame), "White to move", "initial status must be White to move");
assert.equal((first.frame.html.match(/data-sq="/g) || []).length, 64, "board must have 64 squares");

const matePreset = sandbox.send({ type: "PRESET", name: "mate-in-1" });
assert.equal(statusHeadline(matePreset.frame), "White to move", "mate-in-1 preset must be White to move");
assert.equal(matePreset.frame.canUndo, true, "mate-in-1 preset must allow undo");

const mateWin = sandbox.send({ type: "SELECT", sq: 13 });
assert.equal(mateWin.frame.state, "checkmate", "Qxf7# must reach checkmate");
assert.equal(statusHeadline(mateWin.frame), "Checkmate — White wins");

const afterUndo = sandbox.send({ type: "UNDO" });
assert.equal(statusHeadline(afterUndo.frame), "White to move", "undo must leave checkmate");

const afterReset = sandbox.send({ type: "RESET" });
assert.equal(statusHeadline(afterReset.frame), "White to move", "reset must return to opening position");
assert.equal(afterReset.frame.moves.length, 0, "reset must clear move list");

// Verify Zod rejects out-of-range square without mutating game state
const afterBad = sandbox.send({ type: "SELECT", sq: 99 });
assert.equal(statusHeadline(afterBad.frame), "White to move", "invalid square must be rejected by Zod");
assert.equal(afterBad.frame.moves.length, 0, "invalid square must not add moves");
