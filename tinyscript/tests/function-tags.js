// Object.prototype.toString of each kind of function (20.1.3.6): a generator's, an async function's
// and an async generator's prototype carries the tag; a plain or built-in function has none.
async function charge() {}
function* pages() {}
async function* feed() {}
function plain() {}
const arrow = async () => 1;
const tag = (f) => Object.prototype.toString.call(f);
console.log(tag(charge), tag(pages), tag(feed), tag(plain), tag(arrow), tag(Math.max));
