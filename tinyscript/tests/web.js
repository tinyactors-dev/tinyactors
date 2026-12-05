// The web-platform built-ins: DOMException, atob and btoa. Returns 0, or the number of the first
// check that failed.
export function main() {
  const plain = new DOMException();
  if (plain.name !== "Error" || plain.message !== "" || plain.code !== 0) return 1;
  const abort = new DOMException("stopped", "AbortError");
  if (abort.name !== "AbortError" || abort.message !== "stopped" || abort.code !== 20) return 2;
  if (!(abort instanceof DOMException) || !(abort instanceof Error) || !Error.isError(abort)) return 3;
  if (Object.getPrototypeOf(DOMException.prototype) !== Error.prototype || DOMException.length !== 0) return 4;
  if (Object.keys(abort).length !== 0 || Object.prototype.toString.call(abort) !== "[object DOMException]") return 5;
  if (String(abort) !== "AbortError: stopped" || new DOMException("x", "Custom").code !== 0) return 6;
  if (DOMException.ABORT_ERR !== 20 || abort.INVALID_CHARACTER_ERR !== 5 || DOMException.DATA_CLONE_ERR !== 25) return 7;
  const getter = Object.getOwnPropertyDescriptor(DOMException.prototype, "name");
  if (typeof getter.get !== "function" || !getter.enumerable || !getter.configurable) return 8;
  try { getter.get.call({}); return 9; } catch (error) { if (!(error instanceof TypeError)) return 9; }
  try { DOMException(); return 10; } catch (error) { if (!(error instanceof TypeError)) return 10; }
  class Timeout extends DOMException { constructor() { super("late", "TimeoutError"); } }
  const late = new Timeout();
  if (!(late instanceof Timeout) || late.code !== 23 || late.name !== "TimeoutError") return 11;
  if (atob("aGVsbG8=") !== "hello" || atob(" aGVs bG8 ") !== "hello" || atob("aGVsbG8") !== "hello" || atob("") !== "") return 12;
  if (btoa("hello") !== "aGVsbG8=" || btoa("") !== "" || btoa("\xff\xfe") !== "//4=" || atob(btoa("\x00\x80\xff")) !== "\x00\x80\xff") return 13;
  try { atob("a"); return 14; } catch (error) {
    if (!(error instanceof DOMException) || error.name !== "InvalidCharacterError" || error.code !== 5) return 14;
  }
  try { btoa("Ā"); return 15; } catch (error) { if (error.name !== "InvalidCharacterError") return 15; }
  try { atob("ab=c"); return 16; } catch (error) { if (error.name !== "InvalidCharacterError") return 16; }
  try { atob(); return 17; } catch (error) { if (!(error instanceof TypeError)) return 17; }
  return 0;
}
