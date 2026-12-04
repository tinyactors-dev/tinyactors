function discardIndex(n: number) { console.log(n); }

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
    let prefix = "A" + "B";
    const saved = prefix;
    prefix += "C";
    const branch = saved + "D";
    console.log(prefix);
    console.log(branch);
    console.log(saved);
    const doubled = prefix + prefix;
    console.log(doubled);
    console.log(choose("", doubled).length);
    console.log(+((prefix + "") === "ABC"));
    console.log(("" + branch) || "other");
    const insect = "\uD83E" + "\uDEB2";
    console.log(insect);
    console.log(+(insect === beetle));
    console.log(insect.charCodeAt());
    console.log(insect.charCodeAt(1.9));
    console.log(insect.charAt(-0.4).charCodeAt(NaN));
    console.log(insect.charCodeAt(Infinity));
    console.log(insect.charAt(-1).length);
    console.log((insect.charAt(0) + beetle.charAt(1)) === insect ? 1 : 0);
    console.log("AB".charAt(1, discardIndex(9)));
    console.log(insect.charAt(5) || "empty");
}
