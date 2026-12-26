// Enum-typed parameters and locals take their members' representation (a number enum as number, a
// string enum as string, a mixed one any value); tests/cases/ compares the output with tsc's under
// Node (tests/enum-types.expected). The deliberately coerced input uses a dynamic control.
enum Level { Low = 1, Mid, High }
enum Channel { Email = "email", Sms = "sms" }
enum Mixed { A = 1, B = "b" }
function next(level: Level): Level { return level === Level.High ? Level.Low : level + 1; }
function route(channel: Channel) { let target: Channel = channel; return target + "!"; }
function either(value: Mixed) { return typeof value; }
let total = 0;
for (let level: Level = Level.Low; level <= Level.High; level++) total += next(level);
function nextDynamic(level: any): any { return level === Level.High ? Level.Low : level + 1; }
const forced = nextDynamic("2");
console.log(total, route(Channel.Sms), either(Mixed.B), either(Mixed.A), forced, Level[next(Level.Mid)]);
