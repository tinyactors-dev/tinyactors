import * as payments from "./payments.js";
export const limit = 500;
export function audit() {
    return [payments.read, payments.keys, payments.names, payments.has, payments.sealed, payments.own, payments.descriptor].join(" ");
}
