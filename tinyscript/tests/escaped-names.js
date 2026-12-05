// A name read with escapes is the name its code points spell: a global, undefined, a declared binding;
// an unresolvable one throws a ReferenceError by its decoded name.
try { \u0061sync; } catch (e) { console.log(e.name, e.message); }
console.log(\u0075ndefined, typeof \u004Dath.max, \u0049nfinity);
const \u0074otal = 3; console.log(total, \u0074otal);
