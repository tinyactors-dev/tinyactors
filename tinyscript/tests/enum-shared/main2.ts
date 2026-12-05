// With other.ts in the program, no read of the enum folds.
import { Status, isRunning } from "./status.ts";
import { seen } from "./other.ts";
console.log(isRunning(5), seen, Status.Running);
