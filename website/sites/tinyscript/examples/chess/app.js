import { createActor } from "xstate";
import * as v from "valibot";
import { request } from "tinyscript:host";
import { chessMachine } from "./machine.mjs";
import { buildFrame } from "./board.mjs";
import { ActionSchema } from "./rules.mjs";

export function main() {
  const actor = createActor(chessMachine).start();
  while (true) {
    const frame = buildFrame(actor.getSnapshot());
    const raw = request("chess.render", [frame]);
    const parsed = v.safeParse(ActionSchema, raw);
    if (parsed.success) actor.send(parsed.output);
  }
}
