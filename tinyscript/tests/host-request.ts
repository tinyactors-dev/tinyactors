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
