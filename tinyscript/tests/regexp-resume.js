// Ticket checks whose matches outlast a run's fuel (tests/embedding/runs.c, paused_matches): each match
// pauses in its engine run and goes on in a later run, after its session was parked while another
// session ran, and after a collection. main runs them all with fuel to spare (tests/cases/).

// A naive check of a ticket's subject: it backtracks through every way to split the letters before
// it fails at the "!".
const subject = /^(\w+\s?)*$/;
const code = /(a+)+b/;

// A reviewer's generator: its body's matches pause inside next.
function* review(text) {
    yield subject.test(text) ? 1 : 0;
    yield code.exec(text).index;
}

// 0 when every check holds, else the first that failed.
export function check(length) {
    const line = "a".repeat(length) + "! ab", twice = line + line, end = length + 2;
    if (subject.test(line)) return 1;
    if (line.search(code) !== end) return 2;
    const sticky = /(a+)+b/;
    sticky.lastIndex = 7;
    if (sticky[Symbol.search](line) !== end || sticky.lastIndex !== 7) return 3;
    const tagged = "a".repeat(length) + "! [a]";
    if (twice.replace(/(a+)+b/g, "[$1]") !== tagged + tagged) return 4;
    const parts = line.split(code);
    if (parts.length !== 3 || parts[0] !== "a".repeat(length) + "! " || parts[1] !== "a" || parts[2] !== "") return 5;
    const found = twice.match(/(a+)+b/g);
    if (found.length !== 2 || found[0] !== "ab" || found[1] !== "ab") return 6;
    const each = twice.matchAll(/(a+)+b/g);
    if (each.next().value.index !== end || each.next().value.index !== line.length + end || !each.next().done) return 7;
    const reviewer = review(line);
    if (reviewer.next().value !== 0 || reviewer.next().value !== end) return 8;
    return 0;
}

export function main() {
    return check(12);
}
