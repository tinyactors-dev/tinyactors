// Reads only members of the imported enum: they fold.
import { Status, isRunning } from "./status.ts";
export function check(state: number) { return state === Status.Stopped; }
console.log(isRunning(Status.Running), check(2), Status[Status.Idle]);
