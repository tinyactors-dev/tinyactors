function choose(left: string, right: string): string {
    return left || right;
}

export function main() {
    const beetle = "🪲";
    console.log(beetle);
    console.log(beetle.length);
    console.log(+(beetle === "\uD83E\uDEB2"));
    console.log(+("\uD800" !== "\uD801"));
    console.log("\uD800".length);
    console.log(+("" === false));
    console.log(+!("" && "unreachable"));
    console.log((choose("", beetle) ?? "fallback").length);
    console.log(choose("first", "second"));
    console.log((beetle ? "\uD800" : "branch"));
    console.log((false ? beetle : "").length);
}
