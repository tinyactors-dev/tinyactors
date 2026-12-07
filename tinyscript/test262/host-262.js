// The $262 object test262's INTERPRETING.md asks a host to define, as much of it as
// Tinyscript's runner provides. run-one.sh runs host262 before a Script test:
// `tinyscript run --script --global '$host262=host-262.js#host262'`. It makes $262 an
// ordinary global property, as a host's var would be, which a test may replace (the
// host-owned global --global binds is read-only, so it holds the same object under another
// name). A module test gets none: the only ones that name $262 use
// AbstractModuleSource, a stage-3 feature it skips. createRealm makes a guest realm in the
// same session (p4-realms), whose global gets a $262 of its own; IsHTMLDDA is out of scope.
import { evaluateScript, createRealm } from "tinyscript:compiler";

// The $262 of a realm: evalScript runs source as a Script in it (ScriptEvaluation), global is
// its global object.
function host(realm) {
  // Read now, before a test can replace it.
  var transfer = ArrayBuffer.prototype.transfer;
  var detached = Object.getOwnPropertyDescriptor(ArrayBuffer.prototype, "detached").get;
  var made = {
    // DetachArrayBuffer (ECMA-262 25.1.3.5): transfer detaches its receiver. Detaching a
    // detached buffer does nothing, where transfer would throw.
    detachArrayBuffer: function (buffer) {
      if (detached.call(buffer)) return null;
      transfer.call(buffer);
      return null;
    },
    evalScript: realm.evalScript,
    // A host without a collection it can be asked for throws, as INTERPRETING.md says.
    gc: function () {
      throw new TypeError("$262.gc: this host cannot be asked to collect");
    },
    global: realm.global,
    createRealm: function () {
      return host(createRealm());
    },
  };
  realm.global.$262 = made;
  return made;
}

export function host262() {
  return host({ global: globalThis, evalScript: function (source) { return evaluateScript(source); } });
}
