import {rate} from "./rates.js";
const orders = [];
for await (const total of [Promise.resolve(10), 20]) orders.push(total * rate);
console.log("orders " + orders.join(" "));
export function main() { return orders.length; }
