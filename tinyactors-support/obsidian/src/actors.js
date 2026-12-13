"use strict";

// What the plugin's actor systems share: the package, and the shape of an
// I/O processor that answers later.

const tinyactors = require("@tinyactors/wasm/init");

/**
 * An I/O processor whose work takes a while (the network, the disk). It
 * takes the send and lets go of it at once; `work(send)` runs afterwards and
 * resolves with [event, data] for the actor, or null for no answer (a
 * notification), or rejects for "nothing answered" (error.communication).
 * Holding the send open instead would keep the host busy for as long as the
 * work takes, which is what the charts' own timeouts are for.
 *
 * `work` gets a copy of what it needs: event, data, sendid, session, and
 * the sending actor, to tell it of progress before the answer.
 */
function deferred(host, work) {
  return {
    receive(send) {
      const actor = send.sender;
      const copy = { event: send.event, data: send.data, sendid: send.sendid, session: send.session, traceparent: send.traceparent, actor };
      Promise.resolve()
        .then(() => work(copy))
        .then(
          (answer) => {
            if (!answer) return;
            try {
              actor.send(answer[0], answer[1], { sendid: copy.sendid });
            } catch (_) {
              // The actor ended in the meantime; nobody is waiting.
            }
          },
          () => {
            try {
              host().fail(actor, copy.sendid);
            } catch (_) {}
          }
        );
    }
  };
}

/** The actor holding `name`, or null: the host throws for a name nobody holds. */
function find(host, name) {
  try {
    return host.actor(name);
  } catch (_) {
    return null;
  }
}

/** A chart's text compiled alone, with warnings as errors. */
function compile(name, text) {
  return tinyactors.compileCharts([{ name, text }], { warningsAsErrors: true });
}

module.exports = { tinyactors, deferred, find, compile };
