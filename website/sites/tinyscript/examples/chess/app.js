import { createActor } from "../../../../../tinyscript/corpus/vendor/xstate@6.0.0-beta.8/dist/xstate.development.esm.js";
import * as v from "valibot";
import { request } from "tinyscript:host";
import { ActionSchema, buildFrame, chessMachine } from "./chess-core.mjs";

export function main() {
  const actor = createActor(chessMachine).start();
  while (true) {
    const frame = buildFrame(actor.getSnapshot());
    const raw = request("chess.render", [frame]);
    const parsed = v.safeParse(ActionSchema, raw);
    if (parsed.success) actor.send(parsed.output);
  }
}
