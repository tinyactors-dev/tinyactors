// The shims of node:os, node:child_process, node:fs and node:path, called once each
// way a corpus program calls them; corpus/shims/shims.xml answers the requests.
import {homedir, platform, EOL, cpus} from "node:os";
import {execSync, spawnSync} from "node:child_process";
import {statSync, rmSync} from "node:fs";
import {relative, parse} from "node:path";

export function main() {
    const out = execSync("git rev-parse HEAD", {cwd: "/srv/shop", encoding: "utf8"});
    const run = spawnSync("node", ["--version"], {});
    const stat = statSync("/srv/shop/orders.json");
    rmSync("/srv/shop/tmp", {recursive: true});
    console.log(homedir() + " " + platform() + " " + cpus().length + " " + out.trim() + " " + run.status + " " + stat.isFile() + " " + stat.size);
    console.log(relative("/srv/shop/a", "/srv/shop/b/c") + " " + parse("/srv/shop/orders.json").name);
    return EOL.length;
}
