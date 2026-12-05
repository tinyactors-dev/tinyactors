// Importers of modules that awaited run from the job each one's fulfilled evaluation queues, after
// the jobs that module queued (AsyncModuleExecutionFulfilled, 16.2.1.5.3.4).
import {price} from "./prices.js";
import {rate} from "./rates.js";
Promise.resolve().then(() => console.log("index job"));
console.log("order " + price + " at " + rate);
export function main() { return 0; }
