// Enum members whose initializers run when the declaration does, as tsc's emit runs them: a call,
// a member named alone or through the enum, a name an arrow inside an initializer declares, a
// string from a method, and a counter the initializers change in order. tests/cli.sh compares the
// output with tsc's under Node (tests/enum-initializers.expected).
const base = 10;
function fee(n: number) { return n * 2; }
enum Charge { Flat = fee(3), Scaled = Flat + base, Again = Charge.Flat * 2, Shadow = ((Flat: number) => Flat + 1)(100) }
enum Mixed { A = 1, B = A + Math.floor(base / 3), C = B + 1 }
function counted() {
    let calls = 0;
    enum Counted { One = ++calls, Two = ++calls }
    return [Counted.One, Counted.Two, Counted[2], calls].join();
}
console.log(JSON.stringify(Charge), JSON.stringify(Mixed), counted());
