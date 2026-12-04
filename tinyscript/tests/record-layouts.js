export function sessions(count) {
    const rows = [];
    for (let i = 0; i < count; ++i) {
        rows.push({ id: i, attempt: 1, online: true, deadline: 30 });
    }
    return rows;
}

export function inspect(rows) {
    const left = rows[0], right = rows[1];
    if (JSON.stringify(left) !== '{"id":0,"attempt":1,"online":true,"deadline":30}') return 1;
    const defaults = { backoff: 7 };
    Object.setPrototypeOf(left, defaults);
    if (left.backoff !== 7 || right.backoff !== undefined) return 2;
    left.attempt = undefined;
    if (!Object.hasOwn(left, "attempt") || right.attempt !== 1) return 3;
    left.backoff = 9;
    if (left.backoff !== 9 || defaults.backoff !== 7 || Object.keys(left)[4] !== "backoff") return 4;
    const copy = { ...left };
    return copy.id === 0 && copy.attempt === undefined && copy.backoff === 9 ? 0 : 5;
}

export function main() { return inspect(sessions(128)); }
