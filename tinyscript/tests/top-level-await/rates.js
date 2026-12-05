import {request} from "tinyscript:host";
// The rates arrive after an await: the host request parks inside the module body.
const base = await Promise.resolve(40);
const now = request("clock.now", []);
export const rate = typeof now === "number" ? base + 2 : 0;
console.log("rates loaded");
