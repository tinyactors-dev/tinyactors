import {rate} from "./rates.js";
console.log("prices start");
export const price = await Promise.resolve(210 * rate);
Promise.resolve().then(() => console.log("prices job"));
