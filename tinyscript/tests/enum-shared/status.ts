// An exported enum read in its module and in its importers: the reads fold while every importer
// reads only its members (main.ts), and stay reads once one passes it away (other.ts, main2.ts).
export enum Status { Idle = 0, Running = 1, Stopped = 2 }
export function isRunning(state: number) { return state === Status.Running; }
