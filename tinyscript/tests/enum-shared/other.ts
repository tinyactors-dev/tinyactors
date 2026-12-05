// Passes the imported enum away and changes a member, as tsc's emit allows.
import { Status } from "./status.ts";
function poke(target: any) { target.Running = 5; }
poke(Status);
export const seen = Status.Running;
