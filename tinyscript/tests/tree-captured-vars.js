// A var a nested function declaration captures: a cell the prologue makes, holding undefined until
// its declaration's initializer runs; vars declared in blocks too.
function tally() {
    var total;
    function add(amount) { total = (total === undefined ? 0 : total) + amount; }
    add(3); add(4);
    if (true) { var late = total * 2; }
    function read() { return late; }
    return read() + total;
}

function census() { var seen = 4; function count() { return seen; } return count(); }

export function main() {
    if (tally() !== 21) return 1;
    if (census() !== 4) return 2;
    return 0;
}
