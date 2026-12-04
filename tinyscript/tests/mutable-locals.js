function fromCallback(choose) {
    return () => {
        let value = 2;
        if (choose) value = "yes";
        return value;
    };
}
export function main() {
    let count = 7;
    let label = "drop";
    let keep = 11;
    if (keep > 3) {
        count += " attempts";
        label = 5n;
    }
    if (count !== "7 attempts" || label !== 5n || keep !== 11) return 1;
    let slot = false;
    const record = {ready: true};
    for (let i = 0; i < 2; i++) {
        if (i === 0) slot = record;
        else if (slot !== record) return 2;
    }
    let text = "17";
    const old = text++;
    if (old !== 17 || text !== 18) return 3;
    if (fromCallback(1)() !== "yes" || fromCallback(0)() !== 2) return 4;
    return 0;
}
