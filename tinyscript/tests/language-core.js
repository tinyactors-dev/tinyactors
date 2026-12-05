// The language core as real code writes it (p2-control). Prints 0.
let failures = 0;
// Recursive returns: a body whose result is built from its own call.
function tree(n) { const r = {}; if (n > 0) r.k = tree(n - 1); return r; }
if (JSON.stringify(tree(2)) !== '{"k":{"k":{}}}') failures += 1;
function nested(n) { if (n > 0) { const x = nested(n - 1); return [x, n]; } return "z"; }
if (JSON.stringify(nested(2)) !== '[["z",1],2]') failures += 2;
function even(n) { if (n > 0) { const r = {}; r.odd = odd(n - 1); return r; } return 1; }
function odd(n) { const r = {}; r.even = even(n); return r; }
if (JSON.stringify(even(2)) !== '{"odd":{"even":{"odd":{"even":1}}}}') failures += 4;
function count(n) { if (n === 0) return "s"; return count(n - 1) + n; }
if (count(3) !== "s123") failures += 8;
// Member update: postfix and prefix on a property, an element and a private field.
const o = { x: 1, s: "5", b: 1n, inner: { y: 1 } };
const old = o.x++;
if (old !== 1 || o.x !== 2 || ++o.x !== 3) failures += 16;
if (o.s++ !== 5 || o.s !== 6 || --o.b !== 0n || o.b !== 0n) failures += 32;
o.inner.y++; ++o["inner"].y;
if (o.inner.y !== 3 || -o.inner.y-- !== -3 || o.inner.y !== 2) failures += 64;
const a = [5, 6];
let i = 1;
a[i]--;
if (a[1] !== 5 || a[i - 1]++ !== 5 || ++a[0] !== 7 || a[i++]-- !== 5 || i !== 2 || a[1] !== 4) failures += 128;
class Counter { #n = 0; static #all = 0; bump() { this.#n++; Counter.#all++; return ++this.#n + Counter.#all; } }
if (new Counter().bump() !== 3) failures += 256;
let log = "";
const accessed = { get v() { log += "g"; return 1; }, set v(value) { log += "s" + value; } };
if (accessed.v++ !== 1 || log !== "gs2") failures += 512;
try { Object.freeze(o).x++; failures += 1024; } catch (error) { if (!(error instanceof TypeError)) failures += 1024; }
// Assignment as a value: chained, in arguments, logical, in an arrow, tsc namespaces.
let chainA, chainB;
chainA = chainB = 3;
let held;
const map = new Map().set(1, held = 4);
let unset;
const settled = unset ??= 5;
let later;
const fill = () => later ??= "x";
var Space;
(function (Space) { Space.k = 1; })(Space || (Space = {}));
let total = 1;
total += total *= 2;
if (chainA + chainB !== 6 || map.get(1) !== 4 || held !== 4 || settled !== 5 || unset !== 5 ||
    fill() !== "x" || later !== "x" || Space.k !== 1 || total !== 3) failures += 2048;
let kept = 0;
if ((kept || (kept = 7)) !== 7 || (kept && (kept = 0)) !== 0 || (true ? kept = 1 : 2) !== 1) failures += 4096;
const fixed = 1;
try { const never = (fixed = 2); failures += 8192; } catch (error) { if (!(error instanceof TypeError)) failures += 8192; }
// Shadowing as real code writes it: a module function, a loop head, a catch pattern, an enclosing function.
function step(n) { return n + 1; }
function shadows() {
  const fns = [];
  for (const step of [1, 2]) fns.push(() => step);
  let total = step(fns[0]() + fns[1]());
  { const step = 100; total += step; }
  for (let step = 0; step < 2; step++) total += step;
  const inner = () => { const step = (k) => k * 2; return step(3); };
  const key = "a";
  let keys = "";
  for (const key in { b: 1, c: 2 }) keys += key;
  for (const [key, other] of [[1, 2]]) keys += key + other;
  try { throw { key: 9 }; } catch ({ key }) { keys += key; }
  for (const later of [1]) total += later;
  const later = 0;
  return total + inner() + step(0) + later + keys + key;
}
if (shadows() !== "113bc39a") failures += 16384;
// The comma operator in any expression: in parentheses, return, throw, a condition, a for test, a switch.
function commas() {
  let a = 0, b = 0, out = "";
  const x = (a++, b += 2, a + b);
  for (let i = 0, j = 4; i < j, i < 2; i++, j--) out += i;
  const tag = (o) => (o.k = 1, o);
  const pick = () => { return a = 5, b; };
  while (a++, a < 8) out += a;
  if ((a, b) !== 2) out += "!";
  switch (a, "s") { case (b, "s"): out += "s"; }
  try { throw out += "t", "thrown"; } catch (error) { out += error; }
  const method = { k: 7, m() { return this === undefined ? "u" : this.k; } };
  out += (method.m)();
  out += (0, method.m)();
  try { (0, [1].indexOf)(1); out += "!"; } catch (error) { out += error instanceof TypeError ? "T" : "?"; }
  const kept = { x: 1 };
  out += delete (0, kept.x);
  return out + x + tag({}).k + pick() + kept.x;
}
if (commas() !== "01234567stthrown7uTtrue3121") failures += 32768;
// Labelled statements: break and continue to a label, through a switch, out of a block.
function labels() {
  let out = "";
  outer: for (let i = 0; i < 3; i++) {
    for (let j = 0; j < 3; j++) {
      if (j === 1) continue outer;
      if (i === 2) break outer;
      out += i + "" + j;
    }
  }
  top: do { out += "d"; if (out.length > 2) break top; out += "x"; } while (false);
  found: { for (const k of [1, 2, 3]) if (k === 2) { out += "f"; break found; } out += "!"; }
  scan: for (let i = 0; i < 3; i++) switch (i) { case 0: continue; case 1: continue scan; default: break scan; }
  a: b: for (let i = 0; i < 2; i++) { for (;;) { if (i) break a; continue b; } }
  loop: while (true) { out += "w"; break loop; }
  return out;
}
if (labels() !== "0010dfw") failures += 65536;
// More than 128 locals; destructuring temporaries are reused from one statement to the next.
function locals() {
  let v0 = 0;
  let v1 = 1;
  let v2 = 2;
  let v3 = 3;
  let v4 = 4;
  let v5 = 5;
  let v6 = 6;
  let v7 = 7;
  let v8 = 8;
  let v9 = 9;
  let v10 = 10;
  let v11 = 11;
  let v12 = 12;
  let v13 = 13;
  let v14 = 14;
  let v15 = 15;
  let v16 = 16;
  let v17 = 17;
  let v18 = 18;
  let v19 = 19;
  let v20 = 20;
  let v21 = 21;
  let v22 = 22;
  let v23 = 23;
  let v24 = 24;
  let v25 = 25;
  let v26 = 26;
  let v27 = 27;
  let v28 = 28;
  let v29 = 29;
  let v30 = 30;
  let v31 = 31;
  let v32 = 32;
  let v33 = 33;
  let v34 = 34;
  let v35 = 35;
  let v36 = 36;
  let v37 = 37;
  let v38 = 38;
  let v39 = 39;
  let v40 = 40;
  let v41 = 41;
  let v42 = 42;
  let v43 = 43;
  let v44 = 44;
  let v45 = 45;
  let v46 = 46;
  let v47 = 47;
  let v48 = 48;
  let v49 = 49;
  let v50 = 50;
  let v51 = 51;
  let v52 = 52;
  let v53 = 53;
  let v54 = 54;
  let v55 = 55;
  let v56 = 56;
  let v57 = 57;
  let v58 = 58;
  let v59 = 59;
  let v60 = 60;
  let v61 = 61;
  let v62 = 62;
  let v63 = 63;
  let v64 = 64;
  let v65 = 65;
  let v66 = 66;
  let v67 = 67;
  let v68 = 68;
  let v69 = 69;
  let v70 = 70;
  let v71 = 71;
  let v72 = 72;
  let v73 = 73;
  let v74 = 74;
  let v75 = 75;
  let v76 = 76;
  let v77 = 77;
  let v78 = 78;
  let v79 = 79;
  let v80 = 80;
  let v81 = 81;
  let v82 = 82;
  let v83 = 83;
  let v84 = 84;
  let v85 = 85;
  let v86 = 86;
  let v87 = 87;
  let v88 = 88;
  let v89 = 89;
  let v90 = 90;
  let v91 = 91;
  let v92 = 92;
  let v93 = 93;
  let v94 = 94;
  let v95 = 95;
  let v96 = 96;
  let v97 = 97;
  let v98 = 98;
  let v99 = 99;
  let v100 = 100;
  let v101 = 101;
  let v102 = 102;
  let v103 = 103;
  let v104 = 104;
  let v105 = 105;
  let v106 = 106;
  let v107 = 107;
  let v108 = 108;
  let v109 = 109;
  let v110 = 110;
  let v111 = 111;
  let v112 = 112;
  let v113 = 113;
  let v114 = 114;
  let v115 = 115;
  let v116 = 116;
  let v117 = 117;
  let v118 = 118;
  let v119 = 119;
  let v120 = 120;
  let v121 = 121;
  let v122 = 122;
  let v123 = 123;
  let v124 = 124;
  let v125 = 125;
  let v126 = 126;
  let v127 = 127;
  let v128 = 128;
  let v129 = 129;
  let v130 = 130;
  let v131 = 131;
  let v132 = 132;
  let v133 = 133;
  let v134 = 134;
  let v135 = 135;
  let v136 = 136;
  let v137 = 137;
  let v138 = 138;
  let v139 = 139;
  let v140 = 140;
  let v141 = 141;
  let v142 = 142;
  let v143 = 143;
  let v144 = 144;
  let v145 = 145;
  let v146 = 146;
  let v147 = 147;
  let v148 = 148;
  let v149 = 149;
  return v0 + v1 + v2 + v3 + v4 + v5 + v6 + v7 + v8 + v9 + v10 + v11 + v12 + v13 + v14 +
    v15 + v16 + v17 + v18 + v19 + v20 + v21 + v22 + v23 + v24 + v25 + v26 + v27 + v28 + v29 +
    v30 + v31 + v32 + v33 + v34 + v35 + v36 + v37 + v38 + v39 + v40 + v41 + v42 + v43 + v44 +
    v45 + v46 + v47 + v48 + v49 + v50 + v51 + v52 + v53 + v54 + v55 + v56 + v57 + v58 + v59 +
    v60 + v61 + v62 + v63 + v64 + v65 + v66 + v67 + v68 + v69 + v70 + v71 + v72 + v73 + v74 +
    v75 + v76 + v77 + v78 + v79 + v80 + v81 + v82 + v83 + v84 + v85 + v86 + v87 + v88 + v89 +
    v90 + v91 + v92 + v93 + v94 + v95 + v96 + v97 + v98 + v99 + v100 + v101 + v102 + v103 + v104 +
    v105 + v106 + v107 + v108 + v109 + v110 + v111 + v112 + v113 + v114 + v115 + v116 + v117 + v118 + v119 +
    v120 + v121 + v122 + v123 + v124 + v125 + v126 + v127 + v128 + v129 + v130 + v131 + v132 + v133 + v134 +
    v135 + v136 + v137 + v138 + v139 + v140 + v141 + v142 + v143 + v144 + v145 + v146 + v147 + v148 + v149;
}
function destructures() {
  const p = [1, 2], o = { k: 3 };
  let s = 0;
  const [a0, b0] = p; const { k: k0 } = o; s += a0 + b0 + k0;
  const [a1, b1] = p; const { k: k1 } = o; s += a1 + b1 + k1;
  const [a2, b2] = p; const { k: k2 } = o; s += a2 + b2 + k2;
  const [a3, b3] = p; const { k: k3 } = o; s += a3 + b3 + k3;
  const [a4, b4] = p; const { k: k4 } = o; s += a4 + b4 + k4;
  const [a5, b5] = p; const { k: k5 } = o; s += a5 + b5 + k5;
  const [a6, b6] = p; const { k: k6 } = o; s += a6 + b6 + k6;
  const [a7, b7] = p; const { k: k7 } = o; s += a7 + b7 + k7;
  const [a8, b8] = p; const { k: k8 } = o; s += a8 + b8 + k8;
  const [a9, b9] = p; const { k: k9 } = o; s += a9 + b9 + k9;
  const [a10, b10] = p; const { k: k10 } = o; s += a10 + b10 + k10;
  const [a11, b11] = p; const { k: k11 } = o; s += a11 + b11 + k11;
  const [a12, b12] = p; const { k: k12 } = o; s += a12 + b12 + k12;
  const [a13, b13] = p; const { k: k13 } = o; s += a13 + b13 + k13;
  const [a14, b14] = p; const { k: k14 } = o; s += a14 + b14 + k14;
  const [a15, b15] = p; const { k: k15 } = o; s += a15 + b15 + k15;
  const [a16, b16] = p; const { k: k16 } = o; s += a16 + b16 + k16;
  const [a17, b17] = p; const { k: k17 } = o; s += a17 + b17 + k17;
  const [a18, b18] = p; const { k: k18 } = o; s += a18 + b18 + k18;
  const [a19, b19] = p; const { k: k19 } = o; s += a19 + b19 + k19;
  const [a20, b20] = p; const { k: k20 } = o; s += a20 + b20 + k20;
  const [a21, b21] = p; const { k: k21 } = o; s += a21 + b21 + k21;
  const [a22, b22] = p; const { k: k22 } = o; s += a22 + b22 + k22;
  const [a23, b23] = p; const { k: k23 } = o; s += a23 + b23 + k23;
  const [a24, b24] = p; const { k: k24 } = o; s += a24 + b24 + k24;
  const [a25, b25] = p; const { k: k25 } = o; s += a25 + b25 + k25;
  const [a26, b26] = p; const { k: k26 } = o; s += a26 + b26 + k26;
  const [a27, b27] = p; const { k: k27 } = o; s += a27 + b27 + k27;
  const [a28, b28] = p; const { k: k28 } = o; s += a28 + b28 + k28;
  const [a29, b29] = p; const { k: k29 } = o; s += a29 + b29 + k29;
  const [a30, b30] = p; const { k: k30 } = o; s += a30 + b30 + k30;
  const [a31, b31] = p; const { k: k31 } = o; s += a31 + b31 + k31;
  const [a32, b32] = p; const { k: k32 } = o; s += a32 + b32 + k32;
  const [a33, b33] = p; const { k: k33 } = o; s += a33 + b33 + k33;
  const [a34, b34] = p; const { k: k34 } = o; s += a34 + b34 + k34;
  const [a35, b35] = p; const { k: k35 } = o; s += a35 + b35 + k35;
  const [a36, b36] = p; const { k: k36 } = o; s += a36 + b36 + k36;
  const [a37, b37] = p; const { k: k37 } = o; s += a37 + b37 + k37;
  const [a38, b38] = p; const { k: k38 } = o; s += a38 + b38 + k38;
  const [a39, b39] = p; const { k: k39 } = o; s += a39 + b39 + k39;
  const [a40, b40] = p; const { k: k40 } = o; s += a40 + b40 + k40;
  const [a41, b41] = p; const { k: k41 } = o; s += a41 + b41 + k41;
  const [a42, b42] = p; const { k: k42 } = o; s += a42 + b42 + k42;
  const [a43, b43] = p; const { k: k43 } = o; s += a43 + b43 + k43;
  const [a44, b44] = p; const { k: k44 } = o; s += a44 + b44 + k44;
  const [a45, b45] = p; const { k: k45 } = o; s += a45 + b45 + k45;
  const [a46, b46] = p; const { k: k46 } = o; s += a46 + b46 + k46;
  const [a47, b47] = p; const { k: k47 } = o; s += a47 + b47 + k47;
  const [a48, b48] = p; const { k: k48 } = o; s += a48 + b48 + k48;
  const [a49, b49] = p; const { k: k49 } = o; s += a49 + b49 + k49;
  const [a50, b50] = p; const { k: k50 } = o; s += a50 + b50 + k50;
  const [a51, b51] = p; const { k: k51 } = o; s += a51 + b51 + k51;
  const [a52, b52] = p; const { k: k52 } = o; s += a52 + b52 + k52;
  const [a53, b53] = p; const { k: k53 } = o; s += a53 + b53 + k53;
  const [a54, b54] = p; const { k: k54 } = o; s += a54 + b54 + k54;
  const [a55, b55] = p; const { k: k55 } = o; s += a55 + b55 + k55;
  const [a56, b56] = p; const { k: k56 } = o; s += a56 + b56 + k56;
  const [a57, b57] = p; const { k: k57 } = o; s += a57 + b57 + k57;
  const [a58, b58] = p; const { k: k58 } = o; s += a58 + b58 + k58;
  const [a59, b59] = p; const { k: k59 } = o; s += a59 + b59 + k59;
  const [a60, b60] = p; const { k: k60 } = o; s += a60 + b60 + k60;
  const [a61, b61] = p; const { k: k61 } = o; s += a61 + b61 + k61;
  const [a62, b62] = p; const { k: k62 } = o; s += a62 + b62 + k62;
  const [a63, b63] = p; const { k: k63 } = o; s += a63 + b63 + k63;
  const [a64, b64] = p; const { k: k64 } = o; s += a64 + b64 + k64;
  const [a65, b65] = p; const { k: k65 } = o; s += a65 + b65 + k65;
  const [a66, b66] = p; const { k: k66 } = o; s += a66 + b66 + k66;
  const [a67, b67] = p; const { k: k67 } = o; s += a67 + b67 + k67;
  const [a68, b68] = p; const { k: k68 } = o; s += a68 + b68 + k68;
  const [a69, b69] = p; const { k: k69 } = o; s += a69 + b69 + k69;
  return s;
}
if (locals() !== 11175 || destructures() !== 420) failures += 131072;
// A labelled break or continue closes the iterators and runs the finally blocks it leaves.
function closingLabels() {
  let out = "", closed = "";
  function rows(list) { return { [Symbol.iterator]() { let n = 0; return { next: () => ({ value: list[n++], done: n > list.length }), return() { closed += "c"; return {}; } }; } }; }
  const grid = [rows([1, 2]), rows([3, 4]), rows([5, 6])];
  scan: for (const row of grid) { for (const cell of row) { if (cell % 2 === 0) continue scan; out += cell; } }
  outer: for (let i = 0; i < 3; i++) { for (const cell of rows([7, 8, 9])) { if (cell === 8) break outer; out += cell; } }
  nested: for (const a of rows([1])) { for (const b of rows([2])) { for (const c of rows([3])) { break nested; } } }
  let f = "";
  out2: for (let i = 0; i < 2; i++) { try { for (const v of rows([1, 2])) { try { if (i === 0) continue out2; break out2; } finally { f += "i" + i; } } } finally { f += "o" + i; } }
  blk: { for (const v of rows([1])) { break blk; } out += "!"; }
  return out + " " + closed + " " + f;
}
if (closingLabels() !== "1357 cccccccccc i0o0i1o1") failures += 262144;
// Function expressions and arrows in parameter initializers, closing over earlier parameters, this and arguments.
function initializers() {
  let out = "";
  function f(a = function () { return 1; }) { return a(); }
  const g = (h = () => 2) => h();
  function k(x, y = (z) => x + z) { return y(3); }
  async function m(cb = async () => 4) { return await cb(); }
  function q(a = () => typeof v) { var v = 1; return a(); }
  out += q();
  function r(a = () => typeof h) { function h() { return 1; } return a(); }
  out += r();
  function s(a = () => typeof w) { let w = 1; return a(); }
  out += s();
  for (const n of [1].map(n => n + 1)) out += n;
  function t(x, f = () => x) { x = 5; return f(); }
  out += t(1);
  function w2(f = () => arguments.length) { return f(); }
  out += w2(undefined, 1, 2);
  const o = { m(f = () => this.k) { return f(); }, k: "K" };
  out += o.m();
  return out + f() + g() + k(10);
}
if (initializers() !== "undefinedundefinedundefined253K1213") failures += 524288;
console.log(failures);
