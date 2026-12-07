// The $262 object test262's INTERPRETING.md asks a host to define, as much of it as
// Tinyscript's runner provides. run-one.sh runs host262 before a Script test:
// `tinyscript run --script --global '$host262=host-262.js#host262'`. It makes $262 an
// ordinary global property, as a host's var would be, which a test may replace (the
// host-owned global --global binds is read-only, so it holds the same object under another
// name). A module test gets none: the only ones that name $262 use
// AbstractModuleSource, a stage-3 feature it skips. createRealm makes a guest realm in the
// same session (p4-realms), whose global gets a $262 of its own; IsHTMLDDA is out of scope.
// agent is the multi-agent API of SharedArrayBuffer's and Atomics' tests, over the CLI's host
// requests (agent.*, tools/agents.c): start runs a Script on a thread of its own, whose $262 is
// agent262's; broadcast hands each agent a SharedArrayBuffer and a value, and returns once each
// took them.
import { evaluateScript, createRealm } from "tinyscript:compiler";
import { request, requestAsync } from "tinyscript:host";

// What every agent's $262.agent has: sleep and monotonicNow.
function clock(agent) {
  agent.sleep = function (milliseconds) {
    request("agent.sleep", [Number(milliseconds)]);
  };
  agent.monotonicNow = function () {
    return request("agent.monotonicNow", []);
  };
  return agent;
}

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
    agent: clock({
      start: function (source) {
        request("agent.start", [String(source)]);
      },
      broadcast: function (buffer, value) {
        request("agent.broadcast", [buffer, value === undefined ? 0 : value]);
      },
      getReport: function () {
        return request("agent.getReport", []);
      },
    }),
  };
  realm.global.$262 = made;
  return made;
}

export function host262() {
  return host({ global: globalThis, evalScript: function (source) { return evaluateScript(source); } });
}

// An agent's $262: receiveBroadcast's callback runs in a later job, once the main agent
// broadcasts; report queues a string for the main agent's getReport.
export function agent262() {
  var made = host262();
  made.agent = clock({
    receiveBroadcast: function (callback) {
      requestAsync("agent.receiveBroadcast", []).then(function (message) {
        callback(message[0], message[1]);
      });
    },
    report: function (value) {
      request("agent.report", [String(value)]);
    },
    leaving: function () {
      request("agent.leaving", []);
    },
  });
  return made;
}
