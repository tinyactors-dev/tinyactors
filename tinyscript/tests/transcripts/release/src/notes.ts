import {readFileSync, writeFileSync, existsSync} from "node:fs";
import {join, basename, dirname, extname} from "node:path";
import {heading} from "@shop/format";

type Manifest = {name: string, version: string, internal?: boolean};

function optional(path: string): string {
    try {
        return readFileSync(path, "utf8") as string;
    } catch (error) {
        if ((error as {code?: string}).code !== "ENOENT") throw error;
        return "(no notes yet)";
    }
}

export function main(): string {
    const root = "/srv/storefront/packages/checkout/";
    const manifest = JSON.parse(readFileSync(join(root, "package.json"), {encoding: "utf8"}) as string) as Manifest;
    const notes = optional(join(root, "docs", "..", "NOTES.md"));
    const target = join(root, "dist", basename("/tmp/staging/RELEASE.txt"));
    if (!existsSync(dirname(target))) throw new Error(`missing ${dirname(target)}`);
    writeFileSync(target, `${heading(manifest.name, manifest.version)}\n\n${notes}\n`);
    console.log(`wrote ${basename(target, extname(target))} for ${manifest.name}`);
    return target;
}
