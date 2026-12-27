export function conditionMixed(n: number, flag: boolean): number {
  if (n || flag) return 1;
  return 0;
}

export function conditionAnd(flag: boolean, n: number): number {
  if (flag && n) return 1;
  return 0;
}

export function nestedCondition(a: boolean, b: number, c: boolean, d: number): number {
  if ((a || b) && (c || d)) return 1;
  return 0;
}

export function discardMixed(n: number, flag: boolean, obj: { x?: number; y?: number }): number {
  n && (obj.x = 1);
  flag || (obj.y = 2);
  return 0;
}

export function nestedDiscard(a: number, b: boolean, c: number, obj: { x?: number; y?: number }): number {
  (a && b) || (c && (obj.x = 3));
  return 0;
}

export function valueMixed(flag: boolean, n: number): any {
  return flag || n;
}

export function valueNested(a: number, flag: boolean, b: number): any {
  return (a || flag) && b;
}

export function main(): string {
  const out: string[] = [];
  const log: string[] = [];
  const obj: any = {};
  function mark(tag: string, value: any): any {
    log.push(tag);
    return value;
  }
  function boom(): any {
    log.push("boom");
    throw new Error("boom");
  }
  function caught(fn: () => void): string {
    try {
      fn();
      return "ok";
    } catch (error: any) {
      return error.message;
    }
  }
  function reset(): void {
    log.length = 0;
  }

  out.push(String(conditionMixed(0, false)), String(conditionMixed(0, true)),
    String(conditionMixed(2, false)), String(conditionMixed(2, true)));
  out.push(String(conditionAnd(false, 2)), String(conditionAnd(true, 0)), String(conditionAnd(true, 2)));
  out.push(String(nestedCondition(false, 0, true, 3)), String(nestedCondition(false, 1, false, 0)),
    String(nestedCondition(true, 0, false, 4)));

  reset();
  if (mark("c1", 0) || mark("c2", 1) || mark("c3", 2)) log.push("yes");
  out.push(log.join(","));
  reset();
  if (mark("c4", 1) && mark("c5", 0) && mark("c6", 1)) log.push("bad"); else log.push("no");
  out.push(log.join(","));
  reset();
  if ((mark("c7", 1) || mark("c8", 0)) && mark("c9", 1) && (mark("c10", 0) || mark("c11", 1))) log.push("yes");
  out.push(log.join(","));

  reset();
  discardMixed(0, true, obj);
  discardMixed(5, false, obj);
  out.push([obj.x, obj.y].join(","));
  reset();
  nestedDiscard(0, true, 1, obj);
  nestedDiscard(1, true, 0, obj);
  out.push(String(obj.x));
  reset();
  mark("d1", 0) && (obj.d1 = 1);
  mark("d2", 2) && (obj.d2 = 2);
  mark("d3", 1) || (obj.d3 = 3);
  mark("d4", 0) || (obj.d4 = 4);
  mark("d5", false) || (obj.d5 = 5);
  mark("d6", 3) && (obj.d6 = 6);
  (0 & 32) && (obj.d7 = 7);
  out.push(log.join(","));
  out.push([obj.d1, obj.d2, obj.d3, obj.d4, obj.d5, obj.d6, obj.d7].join(","));

  reset();
  out.push([
    typeof (0 || 7), String(0 || 7),
    typeof ("" || 7), String("" || 7),
    typeof (true || 7), String(true || 7),
    typeof (false || 7), String(false || 7),
    typeof (0 && 7), String(0 && 7),
    typeof ("" && 7), String("" && 7),
    String((null && 7) === null),
    String((undefined && 7) === undefined),
    typeof (1 && "x"), String(1 && "x"),
    typeof (1 || "x"), String(1 || "x"),
    String((null ?? 5) === 5), String((0 ?? 5) === 0),
    String((false ?? 5) === false), String(("" ?? 5) === ""),
    String(Number.isNaN(NaN && 7)), String((NaN || 7) === 7),
    typeof (0n || 7n), String(0n || 7n),
    String(valueMixed(true, 5)), typeof valueMixed(true, 5),
    String(valueMixed(false, 5)), typeof valueMixed(false, 5)
  ].join("|"));
  out.push(String(valueNested(0, false, 9)), String(valueNested(0, true, 9)), String(valueNested(2, false, 9)));
  reset();
  const vn1 = (mark("z1", 0) || mark("z2", 2)) && mark("z3", 3);
  const vn2 = (mark("z4", 0) || mark("z5", 2)) && mark("z6", 0);
  const vn3 = (mark("z7", 0) || mark("z8", 0)) && mark("z9", 9);
  const vn4 = (mark("z10", 1) || mark("z11", 2)) && mark("z12", 3);
  out.push([vn1, vn2, vn3, vn4].join(","));
  out.push(log.join(","));

  reset();
  if ((mark("q1", 0) || mark("q2", null)) ?? mark("q3", true)) log.push("yes");
  if ((mark("q4", 0) || mark("q5", false)) ?? mark("q6", true)) log.push("bad"); else log.push("good");
  out.push(log.join(","));
  reset();
  (mark("q7", 0) || mark("q8", false)) ?? mark("q9", 1);
  (mark("q10", 0) || mark("q11", null)) ?? mark("q12", 1);
  out.push(log.join(","));
  reset();
  if (mark("q13", false) ?? mark("q14", true)) log.push("bad"); else log.push("false");
  if (mark("q15", null) ?? mark("q16", true)) log.push("nullish");
  out.push(log.join(","));

  reset();
  out.push(caught(() => { if (mark("s1", 1) || boom()) log.push("left"); }));
  out.push(caught(() => { if (mark("s2", 0) && boom()) log.push("bad"); else log.push("short"); }));
  out.push(caught(() => { if (mark("s3", 0) || boom()) log.push("bad"); }));
  out.push(caught(() => { mark("s4", 1) && boom(); }));
  out.push(caught(() => { mark("s5", 0) || boom(); }));
  out.push(caught(() => { mark("s6", 1) && boom(); mark("s7", 1); }));
  out.push(caught(() => { const a = mark("s8", 0) || 7; log.push(String(a)); }));
  out.push(caught(() => { const a = mark("s9", 1) || boom(); log.push(String(a)); }));
  out.push(caught(() => { const a = mark("s10", 0) && boom(); log.push(String(a)); }));
  out.push(caught(() => { const a = mark("s11", 1) && boom(); log.push(String(a)); }));
  out.push(log.join(","));

  reset();
  const getter = {
    get a(): number { log.push("ga"); return 0; },
    get b(): number { log.push("gb"); return 1; }
  };
  if (getter.a || getter.b) log.push("get");
  getter.a && getter.b;
  getter.b || getter.a;
  out.push(log.join(","));

  reset();
  if (mark("t1", 1) ? (mark("t2", 0) || mark("t3", 1)) : (mark("t4", 1) || mark("t5", 1))) log.push("yes");
  mark("t6", 0) ? (mark("t7", 1) && boom()) : (mark("t8", 1) && mark("t9", 2));
  const tv = mark("t10", 0) ? (mark("t11", 0) || 7) : 9;
  out.push(log.join(","), String(tv));
  reset();
  if (!(mark("u1", 0) || mark("u2", 0))) log.push("neg");
  const voided = void (mark("v1", 1) && mark("v2", 2));
  mark("w1", 1) && mark("w2", 2), mark("w3", 3);
  out.push(log.join(","), String(voided));

  reset();
  const loop: number[] = [];
  for (let i = 0; i < 3 && loop.length < 2; i++) loop.push(i);
  for (let j = 0; j < 2; j++, log.push("u" + j)) loop.push(j);
  let k = 0;
  while (k < 2 && mark("w" + k, 1)) k++;
  do log.push("do" + k); while (k-- > 2 && mark("dw", 1));
  out.push(loop.join(""), log.join(","));

  return out.join(";");
}
