// console.log, warn and error with any number of arguments (WHATWG Console, Logger and Formatter):
// one console.write message each; tests/cases/ compares the output.
export function main() {
  console.log(1, "a", 2n, true, null, undefined);
  console.log("%s is %d years, %f%%, %i", "Ann", "42.9px", "3.5", 7.9, "extra", 8);
  console.warn("warn %o %O", {a: 1}, [1, [2]]);
  console.error("error", [1, [2, 3]]);
  console.log("%c styled", "color: red");
  console.log("%s %s", "%d", 5);
  console.log("%d %f", Symbol("n"), Symbol("f"));
  console.log("no specifier", 1);
  console.log();
  console.log({b: 2});
  console.log(Symbol("q"), "%s", Symbol("r"));
  const f = console.log; f("via", "value");
  [console.warn][0]("from", "an array");
  console.log(...[1, 2, 3]);
  console.log(1);
  console.log("plain");
  return console.warn.name + console.error.name + console.log.name;
}
