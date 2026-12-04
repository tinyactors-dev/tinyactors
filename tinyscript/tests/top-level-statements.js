// Statements at a module's top level compile as in a function body; a var
// inside them is the module's binding. Prints 0 when every check holds.
let failures = 0;
let x = 0;
if (x === 0) { x = 1; } else x = 5;
if (x !== 1) failures += 1;
for (let i = 0; i < 3; i++) x += i;
if (x !== 4) failures += 2;
var total = 0;
for (var k = 0; k < 4; k++) { total += k; }
while (total < 10) total++;
do { total++; } while (total < 12);
if (total !== 12 || k !== 4) failures += 4;
let picked = "";
switch (x) { case 4: picked = "four"; break; default: picked = "other"; }
if (picked !== "four") failures += 8;
let caught = "";
try { throw new Error("boom"); } catch (e) { caught = e.message; } finally { caught += "!"; }
if (caught !== "boom!") failures += 16;
{
    let inner = 7, sum = 0;
    for (let j = 0; j < 2; j++) { const h = () => j + inner; sum += h(); }
    if (sum !== 15) failures += 32;
}
if (true) { var late = 3; }
var late;
if (late !== 3) failures += 64;
function readTotal() { return total + late; }
if (readTotal() !== 15) failures += 128;
console.log(failures);
