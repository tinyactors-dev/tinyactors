// The node:* shims' smoke test: each module's common calls, with output that does not depend on
// the machine, so Node.js's own modules print the same lines (tools/suites/smoke/node-shims.xml).
import {Buffer} from "node:buffer";
import {EventEmitter, once} from "node:events";
import * as fs from "node:fs";
import * as fsp from "node:fs/promises";
import os from "node:os";
import * as path from "node:path";
import {createHash, createHmac, randomBytes, randomUUID} from "node:crypto";
import {fileURLToPath, pathToFileURL} from "node:url";
import {format, inspect, promisify} from "node:util";
import process from "node:process";
import {setImmediate, setInterval, clearInterval, promises as timers} from "node:timers";

export async function main() {
    const bytes = Buffer.from("héllo, wörld");
    console.log(`buffer ${bytes.length} ${bytes.toString("hex")} ${bytes.toString("base64")}`);
    console.log(`buffer ${Buffer.from("aGk=", "base64").toString()} ${Buffer.concat([Buffer.from("a"), Buffer.from("bc")]).toString()} ${Buffer.isBuffer(bytes)}`);

    const emitter = new EventEmitter();
    const seen = [];
    emitter.on("order", (id) => seen.push(`on ${id}`));
    emitter.once("order", (id) => seen.push(`once ${id}`));
    emitter.emit("order", 1);
    emitter.emit("order", 2);
    setImmediate(() => emitter.emit("paid", "o-7"));
    const [paid] = await once(emitter, "paid");
    console.log(`events ${seen.join(", ")} paid=${paid} listeners=${emitter.listenerCount("order")}`);

    const folder = fs.mkdtempSync(path.join(os.tmpdir(), "suites-"));
    const file = path.join(folder, "orders.json");
    fs.writeFileSync(file, JSON.stringify({orders: [1, 2, 3]}));
    console.log(`fs ${fs.existsSync(file)} ${fs.readFileSync(file, "utf8")} ${fs.readFileSync(file).length}`);
    console.log(`fs ${fs.statSync(file).isFile()} ${fs.statSync(folder).isDirectory()} ${fs.readdirSync(folder).join(",")}`);
    await fsp.appendFile(file, "\n");
    const text = await fsp.readFile(file, "utf8");
    const entries = await fsp.readdir(folder, {withFileTypes: true});
    console.log(`fs/promises ${text.length} ${entries.map((entry) => `${entry.name}:${entry.isFile()}`).join(",")}`);
    try {
        fs.readFileSync(path.join(folder, "missing.json"));
    } catch (error) {
        console.log(`fs error ${error.code}`);
    }
    fs.rmSync(folder, {recursive: true});
    console.log(`fs removed ${fs.existsSync(folder)}`);

    console.log(`path ${path.join("/orders", "..", "carts", "c1.json")} ${path.basename("/a/b.test.ts", ".ts")} ${path.extname("x.json")}`);
    console.log(`os ${typeof os.platform()} ${os.EOL === "\n"} ${typeof os.tmpdir()}`);
    console.log(`crypto ${createHash("sha256").update("order-").update("42").digest("hex")}`);
    console.log(`crypto ${createHmac("sha1", "key").update("payment").digest("base64")} ${randomBytes(8).length} ${randomUUID().length}`);
    console.log(`url ${fileURLToPath("file:///srv/orders/o%201.json")} ${pathToFileURL("/srv/a b.json").href}`);
    console.log(`util ${format("%s has %d items (%j)", "cart", 3, {total: 9.5})} ${inspect({id: "o-1", lines: [1, 2]})}`);
    const delayed = promisify((value, callback) => setImmediate(() => callback(null, value * 2)));
    console.log(`util ${await delayed(21)}`);
    console.log(`process ${typeof process.cwd()} ${typeof process.env} ${Array.isArray(process.argv)} ${typeof process.hrtime()[0]}`);
    let ticks = 0;
    await new Promise((resolve) => {
        const interval = setInterval(() => {
            ticks++;
            if (ticks === 3) { clearInterval(interval); resolve(); }
        }, 1);
    });
    const value = await timers.setTimeout(2, "late");
    console.log(`timers ${ticks} ${value}`);
    return 0;
}
