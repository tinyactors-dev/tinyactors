// An async arrow with a concise body resolves to its value (awaited or not), as a body that returns does.
const later = (v) => new Promise((r) => r(v));
(async () => 5)().then((v) => console.log("value", v));
(async () => await later(6))().then((v) => console.log("awaited", v));
(async (x) => x * 2)(21).then((v) => console.log("param", v));
(async () => { throw new Error("no"); })().catch((e) => console.log("caught", e.message));
const total = async (order) => order.lines.reduce((sum, line) => sum + line, 0);
total({lines: [1, 2, 3]}).then((v) => console.log("total", v));
