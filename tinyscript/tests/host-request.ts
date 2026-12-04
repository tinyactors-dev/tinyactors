import {request as ask} from "tinyscript:host";

export function main():number {
    const call = ask;
    const topic = "queue.";
    const reply = {base: 40, row: call(topic + "read", [{queue: "jobs", after: 12n}, true]).rows[0]};
    return Number(reply.base) + Number(reply.row);
}

export function invalid():string {
    const loop = [];
    loop.push(loop);
    try { ask("queue.write", loop); }
    catch (e) { return String(e.name); }
    return "sent";
}

export function refused():string {
    try { ask("payments.refund", ["pay_1"]); }
    catch (e) { return `${e instanceof RangeError} ${e.name} ${e.message} ${e.code} ${Object.keys(e).length}`; }
    return "refunded";
}
