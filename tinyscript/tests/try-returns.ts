// A typed function whose try and catch both return: the statement never completes, so the
// function needs no value after it.
function f(n: number): number { try { if (n > 1) return n; throw new Error("low"); } catch (e) { return -1; } }
function g(n: number): number { try { return n; } catch (e) { console.log("x"); } return 7; }
console.log(f(5), f(0), g(2));
