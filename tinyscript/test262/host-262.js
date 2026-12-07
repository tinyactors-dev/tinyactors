// The $262 object test262's INTERPRETING.md asks a host to define, as much of it as
// Tinyscript's runner provides. run-one.sh runs host262 before a Script test:
// `tinyscript run --script --global '$host262=host-262.js#host262'`. It makes $262 an
// ordinary global property, as a host's var would be, which a test may replace (the
// host-owned global --global binds is read-only, so it holds the same object under another
// name). A module test gets none: the only ones that name $262 use
// AbstractModuleSource, a stage-3 feature it skips. createRealm is not provided (the
// cross-realm tests skip as planned:p4-realms), and IsHTMLDDA is out of scope.
import { evaluateScript } from "tinyscript:compiler";

export function host262() {
  // Read now, before a test can replace it.
  var transfer = ArrayBuffer.prototype.transfer;
  var detached = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, "detached").get;
  var host = {
    // DetachArrayBuffer (ECMA-262 25.1.3.5): transfer detaches its receiver. Detaching a
    // detached buffer does nothing, where transfer would throw.
    detachArrayBuffer: function (buffer) {
      if (detached.call(buffer)) return null;
      transfer.call(buffer);
      return null;
    },
    // Runs source as a Script in this realm (ScriptEvaluation). Its result is undefined, not
    // the Script's completion value, which only the cross-realm tests read.
    evalScript: function (source) {
      return evaluateScript(source);
    },
    // A host without a collection it can be asked for throws, as INTERPRETING.md says.
    gc: function () {
      throw new TypeError("$262.gc: this host cannot be asked to collect");
    },
    global: globalThis,
  };
  globalThis.$262 = host;
  return host;
}
