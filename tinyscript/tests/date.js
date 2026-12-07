// Date over the CLI's UTC realm: construction, fields, setters, the string forms, parsing and the
// conversions (d-date-policy). Returns 0, or the number of the first check that failed.
export function main() {
  const d = new Date(2020, 1, 29, 12, 30, 15, 250);
  if (d.getTime() !== 1582979415250 || d.valueOf() !== d.getTime() || +d !== d.getTime()) return 1;
  if (d.getFullYear() !== 2020 || d.getMonth() !== 1 || d.getDate() !== 29 || d.getDay() !== 6 ||
      d.getHours() !== 12 || d.getMinutes() !== 30 || d.getSeconds() !== 15 || d.getMilliseconds() !== 250 ||
      d.getUTCHours() !== 12 || d.getTimezoneOffset() !== 0 || d.getYear() !== 120) return 2;
  if (d.toString() !== "Sat Feb 29 2020 12:30:15 GMT+0000" || String(d) !== d.toString() ||
      d.toDateString() !== "Sat Feb 29 2020" || d.toTimeString() !== "12:30:15 GMT+0000" ||
      d.toUTCString() !== "Sat, 29 Feb 2020 12:30:15 GMT" || d.toGMTString() !== d.toUTCString() ||
      d.toISOString() !== "2020-02-29T12:30:15.250Z" || d.toJSON() !== d.toISOString() ||
      d.toLocaleString() !== "2/29/2020, 12:30:15 PM") return 3;
  if (d + 1 !== "Sat Feb 29 2020 12:30:15 GMT+00001" || d - 250 !== 1582979415000) return 4;
  if (Date.prototype.toGMTString !== Date.prototype.toUTCString || Date.length !== 7 || Date.UTC.length !== 7 ||
      Date.prototype.setHours.length !== 4 || Object.getPrototypeOf(d) !== Date.prototype ||
      Object.prototype.toString.call(d) !== "[object Date]" || !(d instanceof Date)) return 5;
  if (Date.UTC(1970, 0) !== 0 || Date.UTC(99, 11, 31) !== Date.UTC(1999, 11, 31) || !Number.isNaN(Date.UTC()) ||
      Date.UTC(2020, 13, 1) !== Date.UTC(2021, 1, 1) || Date.UTC(2020, 0, 0) !== Date.UTC(2019, 11, 31)) return 6;
  if (Date.parse("2020-02-29T12:30:15.250Z") !== 1582979415250 || Date.parse("2020-02-29") !== 1582934400000 ||
      Date.parse("2020-02") !== Date.UTC(2020, 1) || Date.parse("+002020-02-29T12:30Z") !== Date.UTC(2020, 1, 29, 12, 30) ||
      Date.parse("2020-02-29T12:30:15+01:00") !== Date.UTC(2020, 1, 29, 11, 30, 15) ||
      Date.parse(d.toString()) !== 1582979415000 || Date.parse(d.toUTCString()) !== 1582979415000 ||
      Date.parse(d.toISOString()) !== d.getTime()) return 7;
  for (const text of ["2020-02-30", "2020-13-01", "-000000-01-01", "2020-02-29T24:01", "Sat Feb 29", "today", ""])
    if (!Number.isNaN(Date.parse(text))) return 8;
  const edge = new Date(8.64e15), past = new Date(-8.64e15);
  if (edge.toISOString() !== "+275760-09-13T00:00:00.000Z" || past.toISOString() !== "-271821-04-20T00:00:00.000Z" ||
      !Number.isNaN(new Date(8.64e15 + 1).getTime()) || new Date(-1).toISOString() !== "1969-12-31T23:59:59.999Z" ||
      new Date(-62198755200000).toISOString() !== "-000001-01-01T00:00:00.000Z" ||
      new Date(-62198755200000).toString() !== "Fri Jan 01 -0001 00:00:00 GMT+0000") return 9;
  const invalid = new Date(NaN);
  if (String(invalid) !== "Invalid Date" || invalid.toJSON() !== null || !Number.isNaN(invalid.getDate())) return 10;
  try {
    invalid.toISOString();
    return 11;
  } catch (error) {
    if (!(error instanceof RangeError)) return 12;
  }
  const s = new Date(0);
  if (s.setMonth(0, 31) !== Date.UTC(1970, 0, 31) || s.setHours(25) !== Date.UTC(1970, 1, 1, 1) ||
      s.setFullYear(2000) !== Date.UTC(2000, 1, 1, 1) || s.setUTCMinutes(90, 30) !== Date.UTC(2000, 1, 1, 2, 30, 30) ||
      s.setMilliseconds(1500) !== Date.UTC(2000, 1, 1, 2, 30, 31, 500) || s.setTime(5) !== 5 || s.getTime() !== 5 ||
      s.setYear(99) !== Date.UTC(1999, 0, 1, 0, 0, 0, 5) || !Number.isNaN(s.setDate()) || !Number.isNaN(s.getTime()) ||
      !Number.isNaN(s.setHours(1)) || s.setFullYear(2001, 1) !== Date.UTC(2001, 1, 1)) return 13;
  if (new Date(d).getTime() !== d.getTime() || new Date("2020-02-29T12:30:15.250Z").getTime() !== d.getTime() ||
      new Date(true).getTime() !== 1 || new Date(2020, 0).getTime() !== Date.UTC(2020, 0) ||
      new Date(99, 0).getFullYear() !== 1999 || !Number.isNaN(new Date(2020, NaN).getTime())) return 14;
  for (const call of [() => Date.prototype.getTime.call({}), () => Date.prototype.toString.call(5),
                      () => d[Symbol.toPrimitive]("other"), () => Date.prototype[Symbol.toPrimitive].call(1, "number")]) {
    try {
      call();
      return 15;
    } catch (error) {
      if (!(error instanceof TypeError)) return 16;
    }
  }
  if (d[Symbol.toPrimitive]("number") !== d.getTime() || d[Symbol.toPrimitive]("default") !== d.toString() ||
      JSON.stringify({ d }) !== '{"d":"2020-02-29T12:30:15.250Z"}') return 17;
  const now = new Date();
  if (typeof now.getTime() !== "number" || typeof Date() !== "string" || Date(0) === "Thu Jan 01 1970 00:00:00 GMT+0000")
    return 18;
  // An object that only inherits Date.prototype has no time value: converting it throws (thisTimeValue).
  const fake = Object.create(Date.prototype);
  for (const call of [() => String(fake), () => +fake, () => `${Date.prototype}`, () => fake + "",
                      () => Date.prototype.toJSON.call(fake), () => JSON.stringify({ fake })]) {
    try {
      call();
      return 19;
    } catch (error) {
      if (!(error instanceof TypeError)) return 20;
    }
  }
  // Only 21.4.1.32 and what toString, toUTCString, toISOString and toDateString write parse
  // (d-date-policy, d-date-parse-own): toDateString's text is local midnight; a time without its zone,
  // a zone's name and a fraction of other than three digits (however many) are NaN.
  if (Date.parse("Sat Feb 29 2020") !== Date.parse("2020-02-29T00:00:00")) return 21;
  for (const text of ["Sat Feb 29 2020 12:30:15", "Sat Feb 29 2020 12:30:15 GMT",
                      "Sat Feb 29 2020 12:30:15 GMT+0000 (Coordinated Universal Time)", "Sat, 29 Feb 2020 12:30 GMT",
                      "Sat Feb 29 2020 12:30:15.250 GMT+0000", "2020-02-29T12:30:15.2Z", "2020-02-29T12:30:15.2500Z",
                      "2020-01-01T00:00:00.123" + "9".repeat(30) + "Z"])
    if (!Number.isNaN(Date.parse(text))) return 21;
  if (Date.parse("Sat Feb 29 2020 13:30:15 GMT+0100") !== 1582979415000 || Date.parse("2020T12:30Z") !== Date.UTC(2020, 0, 1, 12, 30))
    return 22;
  // Arguments whose conversion is guest code: each converted once, in order, the same object as often
  // as it is passed, a throw stopping the rest (d-native-coercion-replay).
  const seen = [];
  let next = 0;
  const counter = { valueOf() { seen.push("c" + next); return ++next; } };
  const later = new Date(2020, 0, 1);
  if (later.setHours(counter, counter, counter) !== Date.UTC(2020, 0, 1, 1, 2, 3) || String(seen) !== "c0,c1,c2") return 23;
  const hinted = { [Symbol.toPrimitive](hint) { seen.push(hint); return hint === "number" ? 7 : "2021-03-04T00:00Z"; } };
  if (new Date(hinted).getTime() !== Date.UTC(2021, 2, 4) || Date.UTC(2020, hinted) !== Date.UTC(2020, 7) ||
      String(seen) !== "c0,c1,c2,default,number") return 24;
  const thrower = { valueOf() { seen.push("throw"); throw new RangeError("stop"); } };
  try { later.setMinutes(counter, thrower, counter); return 25; } catch (e) {
    if (!(e instanceof RangeError) || String(seen) !== "c0,c1,c2,default,number,c3,throw" || later.getMinutes() !== 2) return 26;
  }
  const nested = { valueOf() { return new Date({ valueOf() { return 5; } }).getTime() + 1; } };
  const getter = Object.defineProperty({}, "valueOf", { get() { seen.push("get"); return () => 9; } });
  if (new Date(2020, nested, getter).getTime() !== Date.UTC(2020, 6, 9) || seen[seen.length - 1] !== "get") return 27;
  if (later.setTime({ valueOf() { return 0; } }) || later.getTime() !== 0) return 28;
  return 0;
}
